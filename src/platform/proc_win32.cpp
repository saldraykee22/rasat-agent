// Rasat Agent — Win32 surec calistirma (XP SP3 / Win2000 uyumlu).
//
// Tasarim notlari:
//  - cmd.exe /s /c "<komut>" bicimi kullanilir (dis cift tirnak kalibi).
//  - stdin NUL'a baglanir; stdout+stderr ayni pipe'a yazilir (inheritable yazma
//    ucu, okuma ucu inheritable degil). Ayri CreateThread okuyucu pipe'i bosaltir
//    ki cocuk surec pipe dolup kilitlenmesin.
//  - Her komut mumkunse KENDI Job Object'inde kosar (Win2000+): CreateProcessW
//    CREATE_SUSPENDED ile acilir ve job'a atanir. KILL_ON_JOB_CLOSE yalniz
//    best-effort'tur (bayrak XP+; Win2000'de atama yine yapilir), sonra ResumeThread.
//    Timeout/iptal/bitiste TerminateJobObject butun torun agacini oldurur; boylece
//    pipe yazma uclari kapanir ve okuyucu thread dogal EOF ile biter. taskkill
//    kullanilmaz (K-09: Win2000'de yok + CWD hijacking).
//    Job kurulamazsa (ornegin ust is surec kisitli bir job icindeyse) once
//    CREATE_BREAKAWAY_FROM_JOB denenir; yine olmazsa Toolhelp32 agac yurume +
//    TerminateProcess yedegi kullanilir ve ProcResult::warning doldurulur.
//  - Okuyucu durumu heap'te, referans sayacli ve CRITICAL_SECTION korumali; pipe
//    okuma ucunu YALNIZ okuyucu thread kapatir (K-08 UAF/yaris kapandi). Ana
//    thread okuyucuyu bekler; job olduruldugu halde bitmezse thread birakilir
//    (detach) ama heap durumu referans sayaci korur.
//  - Cikti OEM kod sayfasinda gelir (GetOEMCP) -> UTF-16 -> UTF-8; kesme UTF-8
//    bayt sinirinda yapilir ve nihai uzunluk max_output_bytes + isaret sinirini
//    asmaz (O-01). Gecersiz kod sayfasi baytlari '?' ile degistirilir.
//  - std::thread/mutex yok; Win32 CreateThread/WaitForSingleObject kullanilir.
//  - Fonksiyonlar istisna firlatmaz (K-11).
#include "proc_win32.h"

#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <new>
#include <string>

namespace rasat {
namespace {

#ifdef RASAT_PROC_TEST
struct ProcTestState {
    bool fail_create;
    bool mutate_command;
    bool fail_set_limit;
    int fail_assign;
    bool fail_resume;
    bool throw_on_warning;
    unsigned create_calls;
    unsigned terminate_job_calls;
    unsigned snapshot_calls;
    DWORD last_pid;
    std::wstring last_line;
};
ProcTestState g_proc_test = ProcTestState();

BOOL create_process_test(LPWSTR line, LPCWSTR cwd, DWORD flags, LPSTARTUPINFOW si,
                         LPPROCESS_INFORMATION pi) {
    ++g_proc_test.create_calls;
    g_proc_test.last_line = line != NULL ? std::wstring(line) : std::wstring();
    if (g_proc_test.fail_create) {
        if (line != NULL && line[0] != L'\0')
            line[0] = L'X';
        SetLastError(ERROR_DIRECTORY);
        return FALSE;
    }
    BOOL ok = CreateProcessW(NULL, line, NULL, NULL, TRUE, flags, NULL, cwd, si, pi);
    if (ok) {
        g_proc_test.last_pid = pi->dwProcessId;
        // CreateProcessW sozlesmesindeki gibi, cagiranin mutable tamponunu boz.
        if (g_proc_test.mutate_command && line != NULL && line[0] != L'\0')
            line[0] = L'X';
    }
    return ok;
}

BOOL set_job_limit_test(HANDLE job, const JOBOBJECT_EXTENDED_LIMIT_INFORMATION *jl) {
    if (g_proc_test.fail_set_limit) {
        SetLastError(ERROR_INVALID_PARAMETER);  // Win2000'de KILL_ON_JOB_CLOSE yok.
        return FALSE;
    }
    return SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                   (LPVOID)jl, sizeof *jl);
}

BOOL assign_job_test(HANDLE job, HANDLE process) {
    if (g_proc_test.fail_assign < 0 || g_proc_test.fail_assign > 0) {
        if (g_proc_test.fail_assign > 0)
            --g_proc_test.fail_assign;
        SetLastError(ERROR_ACCESS_DENIED);  // Win8 oncesi ic ice job yasak.
        return FALSE;
    }
    return AssignProcessToJobObject(job, process);
}

BOOL terminate_job_test(HANDLE job) {
    ++g_proc_test.terminate_job_calls;
    return TerminateJobObject(job, 1);
}

HANDLE snapshot_test() {
    ++g_proc_test.snapshot_calls;
    return CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
}

DWORD resume_thread_test(HANDLE thread) {
    if (g_proc_test.fail_resume) {
        SetLastError(ERROR_ACCESS_DENIED);
        return (DWORD)-1;
    }
    return ResumeThread(thread);
}

#define RASAT_CREATE_PROCESS create_process_test
#define RASAT_SET_JOB_LIMIT set_job_limit_test
#define RASAT_ASSIGN_JOB assign_job_test
#define RASAT_TERMINATE_JOB terminate_job_test
#define RASAT_PROCESS_SNAPSHOT snapshot_test
#define RASAT_RESUME_THREAD resume_thread_test
#else
#define RASAT_CREATE_PROCESS(line, cwd, flags, si, pi) \
    CreateProcessW(NULL, (line), NULL, NULL, TRUE, (flags), NULL, (cwd), (si), (pi))
#define RASAT_SET_JOB_LIMIT(job, jl) \
    SetInformationJobObject((job), JobObjectExtendedLimitInformation, (LPVOID)(jl), sizeof *(jl))
#define RASAT_ASSIGN_JOB AssignProcessToJobObject
#define RASAT_TERMINATE_JOB(job) TerminateJobObject((job), 1)
#define RASAT_PROCESS_SNAPSHOT() CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
#define RASAT_RESUME_THREAD ResumeThread
#endif

// ---------------------------------------------------------------- UTF yardimci

bool is_utf8_cont(unsigned char c) { return (c & 0xC0) == 0x80; }

size_t utf8_seq_len(unsigned char lead) {
    if (lead < 0x80)
        return 1;
    if ((lead >> 5) == 0x6)
        return 2;
    if ((lead >> 4) == 0xE)
        return 3;
    if ((lead >> 3) == 0x1E)
        return 4;
    return 1;  // gecersiz lead bayt: tek bayt say
}

// Windows surumune gore CP_UTF8/flags=0 bozuk baytlari U+FFFD ile kabul
// edebilir. cwd gibi guvenlik siniri olan girdilerde sessiz degisimi engelle.
bool valid_utf8_input(const std::string &s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        size_t need;
        if (c >= 0xC2 && c <= 0xDF)
            need = 2;
        else if (c >= 0xE0 && c <= 0xEF)
            need = 3;
        else if (c >= 0xF0 && c <= 0xF4)
            need = 4;
        else
            return false;  // continuation, overlong lead, > U+10FFFF
        if (i + need > s.size())
            return false;
        for (size_t k = 1; k < need; ++k)
            if (!is_utf8_cont((unsigned char)s[i + k]))
                return false;
        unsigned char second = (unsigned char)s[i + 1];
        if ((c == 0xE0 && second < 0xA0) || (c == 0xED && second > 0x9F) ||
            (c == 0xF0 && second < 0x90) || (c == 0xF4 && second > 0x8F))
            return false;  // overlong, surrogate, aralik disi
        i += need;
    }
    return true;
}

// Ilk <= limit bayti asmayan, karakter sinirinda biten uzunluk.
size_t utf8_head_len(const std::string &s, size_t limit) {
    if (limit >= s.size())
        return s.size();
    size_t i = 0;
    while (i < s.size()) {
        size_t need = utf8_seq_len((unsigned char)s[i]);
        if (i + need > limit)
            break;
        i += need;
    }
    return i;
}

// Sondan <= limit bayt alirken baslangic indisi (tam karakter basinda).
size_t utf8_tail_start(const std::string &s, size_t limit) {
    if (limit >= s.size())
        return 0;
    size_t start = s.size() - limit;
    while (start < s.size() && is_utf8_cont((unsigned char)s[start]))
        ++start;
    return start;
}

// 64-bit degeri isaretli metne cevirir (%llu'dan bagimsiz; msvcrt uyumu).
std::string u64_text(unsigned long long v) {
    char b[24];
    int i = 0;
    if (v == 0)
        b[i++] = '0';
    while (v > 0) {
        b[i++] = (char)('0' + (char)(v % 10));
        v /= 10;
    }
    std::string s;
    s.reserve((size_t)i);
    while (i > 0)
        s.push_back(b[--i]);
    return s;
}

std::string win_error_text(DWORD code) {
    wchar_t *buf = NULL;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, code, 0, (LPWSTR)&buf, 0, NULL);
    std::string text;
    if (n > 0 && buf != NULL) {
        while (n > 0 && (buf[n - 1] == L'\r' || buf[n - 1] == L'\n'))
            --n;
        text = proc_utf8_from_wide(std::wstring(buf, (size_t)n));
        LocalFree(buf);
    }
    if (text.empty()) {
        char tmp[32];
        std::snprintf(tmp, sizeof tmp, "Win32 hata %lu", (unsigned long)code);
        text = tmp;
    }
    return text;
}

// Kod sayfasi cevrimi tamamen basarisiz olursa: ASCII disi baytlari '?' yap,
// boylece JSON'a gecersiz UTF-8 sizmaz (O-01).
std::string sanitize_bytes(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        unsigned char c = (unsigned char)in[i];
        if (c == '\0')
            out.push_back(' ');
        else if (c < 0x80)
            out.push_back((char)c);
        else
            out.push_back('?');
    }
    return out;
}

// Kaynak kod sayfasindan (cmd cikti = OEM) UTF-8'e. Gomulu NUL -> bosluk.
std::string codepage_to_utf8(const std::string &bytes, unsigned codepage) {
    if (bytes.empty())
        return std::string();
    if (codepage == 0)
        codepage = (unsigned)GetACP();
    int n = MultiByteToWideChar(codepage, 0, bytes.data(), (int)bytes.size(), NULL, 0);
    if (n <= 0)
        return sanitize_bytes(bytes);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(codepage, 0, bytes.data(), (int)bytes.size(), &w[0], n);
    std::string u = proc_utf8_from_wide(w);
    if (u.empty())
        return sanitize_bytes(bytes);
    for (size_t i = 0; i < u.size(); ++i)
        if (u[i] == '\0')
            u[i] = ' ';
    return u;
}

// ------------------------------------------------------------- pipe bosaltma

// Okuyucu thread + ana thread arasinda paylasilan durum. Heap'te yasar; omru
// Interlocked referans sayaci ile korunur; alanlar CRITICAL_SECTION ile korunur.
struct DrainState {
    volatile LONG refs;
    volatile LONG spin;  // yalniz cs kurulamazsa kullanilir
    LONG cs_ready;
    CRITICAL_SECTION cs;
    HANDLE pipe;  // bu handle'i yalniz okuyucu thread kapatir
    size_t head_cap;
    size_t tail_cap;
    std::string head;
    std::string tail;
    unsigned long long total;
    bool alloc_failed;
    bool closed;
};

void drain_lock(DrainState *d) {
    if (d->cs_ready != 0) {
        EnterCriticalSection(&d->cs);
        return;
    }
    while (InterlockedCompareExchange(&d->spin, 1, 0) != 0)
        Sleep(0);
}

void drain_unlock(DrainState *d) {
    if (d->cs_ready != 0) {
        LeaveCriticalSection(&d->cs);
        return;
    }
    InterlockedExchange(&d->spin, 0);
}

DrainState *drain_new(HANDLE pipe, size_t head_cap, size_t tail_cap) {
    DrainState *d = new (std::nothrow) DrainState();
    if (d == NULL)
        return NULL;
    d->refs = 1;
    d->spin = 0;
    d->cs_ready = InitializeCriticalSectionAndSpinCount(&d->cs, 0) ? 1 : 0;
    d->pipe = pipe;
    d->head_cap = head_cap;
    d->tail_cap = tail_cap;
    d->total = 0;
    d->alloc_failed = false;
    d->closed = false;
    return d;
}

void drain_addref(DrainState *d) {
    if (d != NULL)
        InterlockedIncrement(&d->refs);
}

void drain_release(DrainState *d) {
    if (d == NULL)
        return;
    if (InterlockedDecrement(&d->refs) == 0) {
        if (d->cs_ready != 0)
            DeleteCriticalSection(&d->cs);
        delete d;
    }
}

// Pipe okuma ucunu kapatir (yalnizca okuyucu thread yoksa cagrilir).
void drain_close_pipe(DrainState *d) {
    if (d == NULL)
        return;
    bool do_close = false;
    drain_lock(d);
    if (!d->closed && d->pipe != NULL) {
        d->closed = true;
        do_close = true;
    }
    drain_unlock(d);
    if (do_close) {
        CloseHandle(d->pipe);
        d->pipe = NULL;
    }
}

DWORD WINAPI drain_thread(LPVOID param) {
    DrainState *d = (DrainState *)param;
    char buf[8192];
    for (;;) {
        DWORD n = 0;
        if (!ReadFile(d->pipe, buf, (DWORD)sizeof buf, &n, NULL) || n == 0)
            break;
        drain_lock(d);
        if (!d->alloc_failed) {
            try {
                d->total += n;
                if (d->head_cap == 0) {
                    d->head.append(buf, (size_t)n);
                } else {
                    if (d->head.size() < d->head_cap) {
                        size_t take = d->head_cap - d->head.size();
                        if (take > (size_t)n)
                            take = (size_t)n;
                        d->head.append(buf, take);
                    }
                    d->tail.append(buf, (size_t)n);
                    if (d->tail.size() > d->tail_cap + 8192)
                        d->tail.erase(0, d->tail.size() - d->tail_cap);
                }
            } catch (...) {
                // bad_alloc: thread sinirinda std::terminate() olmasin (K-11).
                d->alloc_failed = true;
                d->head.clear();
                d->tail.clear();
            }
        } else {
            d->total += n;
        }
        drain_unlock(d);
    }
    bool do_close = false;
    drain_lock(d);
    if (!d->closed) {
        d->closed = true;
        do_close = true;
    }
    drain_unlock(d);
    if (do_close && d->pipe != NULL)
        CloseHandle(d->pipe);
    d->pipe = NULL;
    drain_release(d);
    return 0;
}

// ------------------------------------------------------------- oldurme yedegi

// Job nesnesi kurulamazsa: Toolhelp32 ile PID agacini yuru, sondan basa oldur.
void kill_tree_toolhelp(DWORD root_pid, HANDLE h_proc) {
    DWORD pids[128];
    size_t np = 0;
    pids[np++] = root_pid;
    HANDLE snap = RASAT_PROCESS_SNAPSHOT();
    if (snap != INVALID_HANDLE_VALUE) {
        // Tek tutarli snapshot. Her BFS seviyesinde ayni snapshot'i bastan tara;
        // boylece cocuk ebeveynden once listelense bile agac atlanmaz (NU-04).
        for (size_t scan = 0; scan < np && np < 128; ++scan) {
            PROCESSENTRY32W pe;
            ZeroMemory(&pe, sizeof pe);
            pe.dwSize = sizeof pe;
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (pe.th32ParentProcessID != pids[scan])
                        continue;
                    bool dup = false;
                    for (size_t k = 0; k < np; ++k)
                        if (pids[k] == pe.th32ProcessID)
                            dup = true;
                    if (!dup && np < 128)
                        pids[np++] = pe.th32ProcessID;
                } while (Process32NextW(snap, &pe));
            }
        }
        CloseHandle(snap);
    }
    for (size_t i = np; i > 0; --i) {
        if (pids[i - 1] == root_pid)
            continue;
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pids[i - 1]);
        if (h != NULL) {
            TerminateProcess(h, 1);
            CloseHandle(h);
        }
    }
    if (h_proc != NULL)
        TerminateProcess(h_proc, 1);
}

// ------------------------------------------------------------- metin yardimci

std::string trim_ws(const std::string &s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' ||
                     s[b - 1] == '\n'))
        --b;
    return s.substr(a, b - a);
}

char lower_ascii(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

bool istarts_with(const std::string &s, const char *lit) {
    size_t i = 0;
    for (; lit[i] != '\0'; ++i) {
        if (i >= s.size() || lower_ascii(s[i]) != lit[i])
            return false;
    }
    return true;
}

std::string unquote(const std::string &s) {
    if (s.size() >= 2 && s[0] == '"' && s[s.size() - 1] == '"')
        return s.substr(1, s.size() - 2);
    return s;
}

bool is_drive_letter(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

bool is_sep(wchar_t c) { return c == L'\\' || c == L'/'; }

// Sonda ters bolu birakma ("C:\" korunur, "C:\foo\" -> "C:\foo").
std::wstring strip_trailing_sep(const std::wstring &w) {
    if (w.size() <= 3)
        return w;
    std::wstring out = w;
    while (out.size() > 3 && is_sep(out[out.size() - 1]))
        out.erase(out.size() - 1);
    return out;
}

// Tırnak bağlamını izleyerek cmd ayraçlarını arar (K-10).
bool has_unquoted_shell_operator(const std::string &s) {
    bool inq = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '"') {
            inq = !inq;
            continue;
        }
        if (inq)
            continue;
        if (c == '&' || c == '|' || c == ';' || c == '>' || c == '<' || c == '\n' ||
            c == '\r')
            return true;
    }
    return false;
}

std::wstring drive_of(const std::wstring &p) {
    if (p.size() >= 2 && p[1] == L':' && is_drive_letter(p[0]))
        return p.substr(0, 2);
    return std::wstring();
}

// Surec CWD'sini alir; tampon asiminda bos doner (O-03: yigin disi okuma yok).
std::wstring process_cwd() {
    wchar_t cb[1024];
    DWORD n = GetCurrentDirectoryW((DWORD)(sizeof cb / sizeof cb[0]), cb);
    if (n > 0 && n < (DWORD)(sizeof cb / sizeof cb[0]))
        return std::wstring(cb, (size_t)n);
    return std::wstring();
}

// CreatePipe..CreateProcess..CloseHandle(pipe_write) araligini serilestirir:
// eszamanli cagrida baska thread'in miras penceresine handle sizmaz (U-03).
struct SpawnLock {
    volatile LONG spin;
    LONG ready;
    CRITICAL_SECTION cs;
    SpawnLock() {
        spin = 0;
        ready = InitializeCriticalSectionAndSpinCount(&cs, 0) ? 1 : 0;
    }
    ~SpawnLock() {
        if (ready != 0)
            DeleteCriticalSection(&cs);
    }
    void enter() {
        if (ready != 0) {
            EnterCriticalSection(&cs);
            return;
        }
        while (InterlockedCompareExchange(&spin, 1, 0) != 0)
            Sleep(0);
    }
    void leave() {
        if (ready != 0) {
            LeaveCriticalSection(&cs);
            return;
        }
        InterlockedExchange(&spin, 0);
    }
};

SpawnLock g_spawn_lock;  // CRT baslangicinda, tek threadde kurulur

struct SpawnLockGuard {
    SpawnLock &lock;
    explicit SpawnLockGuard(SpawnLock &v) : lock(v) { lock.enter(); }
    ~SpawnLockGuard() { lock.leave(); }
    SpawnLockGuard(const SpawnLockGuard &) = delete;
    SpawnLockGuard &operator=(const SpawnLockGuard &) = delete;
};

// bad_alloc dahil her cikista askidaki cmd'yi, job'u ve pipe handle'larini kapat.
// Basarili yolda sahiplik okuyucuya aktarilir ya da handle'lar elle NULL yapilir.
struct SpawnCleanup {
    HANDLE &pipe_read;
    HANDLE &pipe_write;
    HANDLE &nul;
    PROCESS_INFORMATION &pi;
    HANDLE &job;

    SpawnCleanup(HANDLE &pr, HANDLE &pw, HANDLE &n, PROCESS_INFORMATION &p, HANDLE &j)
        : pipe_read(pr), pipe_write(pw), nul(n), pi(p), job(j) {}
    ~SpawnCleanup() {
        if (job != NULL) {
            RASAT_TERMINATE_JOB(job);
            CloseHandle(job);
            job = NULL;
        }
        if (pi.hProcess != NULL) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 3000);
        }
        if (pi.hThread != NULL) {
            CloseHandle(pi.hThread);
            pi.hThread = NULL;
        }
        if (pi.hProcess != NULL) {
            CloseHandle(pi.hProcess);
            pi.hProcess = NULL;
        }
        if (pipe_write != NULL) {
            CloseHandle(pipe_write);
            pipe_write = NULL;
        }
        if (pipe_read != NULL) {
            CloseHandle(pipe_read);
            pipe_read = NULL;
        }
        if (nul != NULL) {
            CloseHandle(nul);
            nul = NULL;
        }
    }
};

struct HandleCloseGuard {
    HANDLE &h;
    explicit HandleCloseGuard(HANDLE &v) : h(v) {}
    ~HandleCloseGuard() {
        if (h != NULL) {
            CloseHandle(h);
            h = NULL;
        }
    }
};

struct DrainCreatorGuard {
    DrainState *&d;
    explicit DrainCreatorGuard(DrainState *&v) : d(v) {}
    ~DrainCreatorGuard() {
        if (d != NULL) {
            drain_release(d);
            d = NULL;
        }
    }
};

bool cancel_requested(volatile long *flag) {
    if (flag == NULL)
        return false;
    return InterlockedCompareExchange((LONG volatile *)flag, 0, 0) != 0;
}

// Cikti kesme isareti (ASCII; UTF-8 uzunlugunu sismez).
std::string cut_marker(unsigned long long cut) {
    std::string m = "\n...[";
    m += u64_text(cut);
    m += " bayt kesildi]...\n";
    return m;
}

// Secilen UTF-8 parcanin kaynak kod sayfasindaki ham bayt karsiligi.
// Donusum yapilamazsa 0 doner; kesme sayisi eksik degil ihtiyatli/yuksek hesaplanir.
unsigned long long utf8_codepage_size(const std::string &u, unsigned cp) {
    if (u.empty())
        return 0;
    std::wstring w = proc_wide_from_utf8(u);
    if (w.empty())
        return 0;
    int n = WideCharToMultiByte(cp, 0, w.data(), (int)w.size(), NULL, 0, NULL, NULL);
    return n > 0 ? (unsigned long long)n : 0ULL;
}

// Nihai UTF-8 ciktiyi kurar. top <= head_raw.size() ise butun bayt elimizde.
std::string assemble_output(const std::string &head_raw, const std::string &tail_raw,
                            unsigned long long total, unsigned max_output_bytes, unsigned cp,
                            bool alloc_failed, bool *truncated) {
    *truncated = false;
    if (alloc_failed) {
        *truncated = true;
        return std::string("\n...[cikti okunamadi]...\n");
    }
    std::string head_u = codepage_to_utf8(head_raw, cp);
    if (max_output_bytes == 0)
        return head_u;  // sinirsiz: head butun ciktiyi tasir

    unsigned long long maxb = (unsigned long long)max_output_bytes;
    bool all_in_memory = total <= (unsigned long long)head_raw.size();
    if (all_in_memory && (unsigned long long)head_u.size() <= maxb)
        return head_u;

    *truncated = true;
    size_t head_lim = (size_t)(maxb * 40 / 100);
    size_t tail_lim = (size_t)maxb - head_lim;
    std::string tail_u = all_in_memory ? head_u : codepage_to_utf8(tail_raw, cp);

    size_t hlen = utf8_head_len(head_u, head_lim);
    size_t tstart = utf8_tail_start(tail_u, tail_lim);
    std::string head_part = head_u.substr(0, hlen);
    std::string tail_part = tail_u.substr(tstart);

    // total kaynak (OEM) bayt; all_in_memory true ve false dallarinda ayni birimde
    // (kaynak kod sayfasi bayti) hesaplanir ki esik gecisinde sayac sicramasin (YU-03).
    unsigned long long kept_raw = utf8_codepage_size(head_part, cp) +
                                  utf8_codepage_size(tail_part, cp);
    unsigned long long cut = total > kept_raw ? total - kept_raw : 0;
    return head_part + cut_marker(cut) + tail_part;
}

ProcResult proc_run_impl(const std::string &command, const std::string &cwd_utf8,
                         unsigned timeout_ms, volatile long *cancel_flag,
                         unsigned max_output_bytes) {
    ProcResult r;
    DWORD t0 = GetTickCount();

    // O-04: iptal, surec acilmadan once gorulur; komut hic calismaz.
    if (cancel_requested(cancel_flag)) {
        r.started = true;
        r.cancelled = true;
        r.duration_ms = 0;
        return r;
    }

    if (command.empty()) {
        r.error = "komut bos";
        return r;
    }
    std::wstring cmd_w = proc_wide_from_utf8(command);
    if (cmd_w.empty()) {
        r.error = "komut gecerli UTF-8 degil";
        return r;
    }

    // U-02: cwd cevrilemezse sessizce surec CWD'sine dusme.
    std::wstring cwd_w;
    if (!cwd_utf8.empty()) {
        cwd_w = proc_wide_from_utf8(cwd_utf8);
        if (cwd_w.empty()) {
            r.error = "calisma klasoru UTF-8'den cevrilemedi";
            return r;
        }
    }

    // cmd.exe yolu: COMSPEC varsa onu kullan, yoksa "cmd.exe" (PATH'ten).
    std::wstring exe = L"cmd.exe";
    {
        wchar_t comspec[1024];
        DWORD n = GetEnvironmentVariableW(L"COMSPEC", comspec,
                                          (DWORD)(sizeof comspec / sizeof comspec[0]));
        if (n > 0 && n < (DWORD)(sizeof comspec / sizeof comspec[0]))
            exe.assign(comspec, (size_t)n);
    }

    // Dis cift tirnak kalibi: "cmd.exe" /d /v:off /s /c "<komut>"
    // /v:off: kayit defterindeki DelayedExpansion=1 ayarina ragmen !VAR! genisletmesi
    // kapali (onay katmani tirnak ici ! icin Ask verir; bu ikinci savunma, R6-O1).
    // /d: HKCU/HKLM "Command Processor\AutoRun" komutlari ajan kabugunda calismaz.
    // Ikisi de Win2000 cmd.exe'de vardir.
    std::wstring line;
    line.reserve(exe.size() + cmd_w.size() + 32);
    line.push_back(L'"');
    line += exe;
    line += L"\" /d /v:off /s /c \"";
    line += cmd_w;
    line.push_back(L'"');

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof sa;
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE pipe_read = NULL;
    HANDLE pipe_write = NULL;
    HANDLE nul = NULL;
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof pi);
    HANDLE job = NULL;
    bool job_ready = false;
    BOOL ok = FALSE;
    DWORD create_err = 0;
    SpawnCleanup spawn_cleanup(pipe_read, pipe_write, nul, pi, job);
    bool warn_no_job = false;

    {
        SpawnLockGuard spawn_guard(g_spawn_lock);
        if (!CreatePipe(&pipe_read, &pipe_write, &sa, 65536)) {
            r.error = "pipe olusturulamadi: " + win_error_text(GetLastError());
            return r;
        }
        // Okuma ucu cocuga gecmesin.
        SetHandleInformation(pipe_read, HANDLE_FLAG_INHERIT, 0);
        nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                          OPEN_EXISTING, 0, NULL);
        if (nul == INVALID_HANDLE_VALUE)
            nul = NULL;

        // 0: normal + job, 1: breakaway + job, 2: normal + jobsuz yedek.
        for (int attempt = 0; attempt < 3; ++attempt) {
            STARTUPINFOW si;
            ZeroMemory(&si, sizeof si);
            si.cb = sizeof si;
            si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            si.hStdInput = nul;  // NULL ise cocuk kendi stdin'ini devralir
            si.hStdOutput = pipe_write;
            si.hStdError = pipe_write;

            DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED;
            if (attempt == 1)
                flags |= CREATE_BREAKAWAY_FROM_JOB;

            ZeroMemory(&pi, sizeof pi);
            // CreateProcessW tamponu degistirebilir; her deneme bagimsiz kopya tasir.
            std::wstring line_buf = line;
            ok = RASAT_CREATE_PROCESS(line_buf.data(), cwd_w.empty() ? NULL : cwd_w.c_str(),
                                      flags, &si, &pi);
            if (!ok) {
                create_err = GetLastError();
                // Breakaway yalniz job atamasi basarisiz oldugunda anlamli; kalici
                // komut/cwd hatasini uc kez calistirmayi deneme.
                if (attempt == 0)
                    break;
                continue;
            }
            if (attempt == 2)
                break;  // job yok: yedek yol

            job = CreateJobObjectW(NULL, NULL);
            if (job != NULL) {
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION jl;
                ZeroMemory(&jl, sizeof jl);
                jl.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                // Win2000'de 0x2000 bayragi yok. Bu yalniz cokus temizligi icin
                // best-effort; atama basariliysa timeout/iptalde TerminateJobObject
                // yine tum agaci oldurur ve job terk edilmez.
                RASAT_SET_JOB_LIMIT(job, &jl);
                if (RASAT_ASSIGN_JOB(job, pi.hProcess)) {
                    job_ready = true;
                    break;
                }
                CloseHandle(job);
                job = NULL;
            }
            // Bu deneme ise yaramadi; askida sureci oldurup sonraki denemeye gec.
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 3000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            ZeroMemory(&pi, sizeof pi);
        }

        if (ok) {
            CloseHandle(pipe_write);
            pipe_write = NULL;
            if (nul != NULL) {
                CloseHandle(nul);
                nul = NULL;
            }
            if (RASAT_RESUME_THREAD(pi.hThread) == (DWORD)-1) {
                create_err = GetLastError();
                ok = FALSE;
            } else {
                warn_no_job = !job_ready;
            }
        }
    }  // RAII: bad_alloc dahil g_spawn_lock burada birakilir.

    if (ok && warn_no_job) {
#ifdef RASAT_PROC_TEST
        if (g_proc_test.throw_on_warning) {
            g_proc_test.throw_on_warning = false;
            throw std::bad_alloc();
        }
#endif
        // Heap ayirma kilit disinda; hata olursa SpawnCleanup sureci de kapatir.
        r.warning = "job nesnesi kurulamadi: agac oldurme yedegi zayif";
    }

    if (!ok) {
        r.error = "cmd baslatilamadi: " + win_error_text(create_err);
        return r;  // SpawnCleanup tum handle/surec kalintilarini temizler.
    }

    // Okuyucu penceresi: kesme UTF-8'de yapildigi icin OEM tarafinda en az
    // max_output_bytes kadar (head) + son ~%60 (tail) tutulur; hesaplar 64-bit.
    size_t head_cap = 0;
    size_t tail_cap = 0;
    if (max_output_bytes != 0) {
        unsigned long long maxb = (unsigned long long)max_output_bytes;
        unsigned long long t = maxb - (maxb * 40 / 100);
        if (t < 1)
            t = 1;
        head_cap = (size_t)maxb;
        tail_cap = (size_t)t;
    }

    DrainState *d = drain_new(pipe_read, head_cap, tail_cap);
    if (d == NULL) {
        r.error = "okuyucu durumu ayrilamadi (bellek yetersiz)";
        return r;  // SpawnCleanup kapatir.
    }
    // Okuma ucunun sahibi bundan sonra DrainState/okuyucu; cleanup cift kapatmaz.
    pipe_read = NULL;
    DrainCreatorGuard drain_creator(d);

    drain_addref(d);  // thread referansi
    HANDLE reader = CreateThread(NULL, 0, drain_thread, d, 0, NULL);
    HandleCloseGuard reader_guard(reader);
    if (reader == NULL) {
        DWORD thread_err = GetLastError();
        drain_release(d);  // thread referansi geri al
        drain_close_pipe(d);
        drain_release(d);  // creator referansi -> serbest
        d = NULL;          // DrainCreatorGuard cift birakmaz
        r.error = "okuyucu thread olusturulamadi: " + win_error_text(thread_err);
        return r;  // SpawnCleanup kapatir.
    }

    for (;;) {
        unsigned elapsed = (unsigned)(GetTickCount() - t0);
        if (timeout_ms != 0 && elapsed >= timeout_ms) {
            r.timed_out = true;
            break;
        }
        if (cancel_requested(cancel_flag)) {
            r.cancelled = true;
            break;
        }
        DWORD wait = 50;
        if (timeout_ms != 0) {
            unsigned remaining = timeout_ms - elapsed;
            if (remaining < wait)
                wait = remaining;
        }
        if (WaitForSingleObject(pi.hProcess, wait) == WAIT_OBJECT_0)
            break;
    }

    // Agaci kesin sonlandir: job varsa tek cagri butun torunlari oldurur ve
    // pipe yazma uclari kapanir -> okuyucu dogal EOF ile biter (K-08/K-09).
    if (job != NULL) {
        RASAT_TERMINATE_JOB(job);
        CloseHandle(job);
        job = NULL;
    } else {
        // Job yok: kok zaten cikmis olsa da torunlar pipe'i tutabilir; PID agaci
        // (th32ParentProcessID olen ebeveyni de gosterir) ile temizle.
        kill_tree_toolhelp(pi.dwProcessId, pi.hProcess);
    }
    WaitForSingleObject(pi.hProcess, 3000);

    DWORD code = 0;
    if (GetExitCodeProcess(pi.hProcess, &code) && code != STILL_ACTIVE)
        r.exit_code = (int)code;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    pi.hThread = NULL;
    pi.hProcess = NULL;

    // Okuyucuyu bekle. Job sayesinde garanti biter; yine de emniyet kemeri:
    // 10 sn icinde bitmezse thread'i birak (heap durumunu refcount korur).
    bool abandoned = false;
    if (WaitForSingleObject(reader, 10000) != WAIT_OBJECT_0)
        abandoned = true;
    CloseHandle(reader);
    reader = NULL;  // reader_guard sahipligi birakti

    std::string head_raw;
    std::string tail_raw;
    unsigned long long total = 0;
    bool alloc_failed = abandoned;
    if (!abandoned) {
        drain_lock(d);
        bool copied = true;
        try {
            head_raw = d->head;
            tail_raw = d->tail;
        } catch (...) {
            copied = false;
        }
        total = d->total;
        alloc_failed = alloc_failed || d->alloc_failed || !copied;
        drain_unlock(d);
    }
    drain_release(d);  // ana referans
    d = NULL;          // DrainCreatorGuard cift birakmaz

    if (abandoned) {
        if (!r.warning.empty())
            r.warning += "; ";
        r.warning += "okuyucu thread 10 sn icinde bitmedi (birakildi)";
    }

    bool truncated = false;
    r.output = assemble_output(head_raw, tail_raw, total, max_output_bytes,
                               (unsigned)GetOEMCP(), alloc_failed, &truncated);
    r.truncated = truncated;

    r.started = true;
    r.duration_ms = (unsigned)(GetTickCount() - t0);
    return r;
}

} // namespace

#ifdef RASAT_PROC_TEST
void proc_test_reset() { g_proc_test = ProcTestState(); }
void proc_test_fail_create(bool enabled) { g_proc_test.fail_create = enabled; }
void proc_test_mutate_command_line(bool enabled) { g_proc_test.mutate_command = enabled; }
void proc_test_fail_set_limit(bool enabled) { g_proc_test.fail_set_limit = enabled; }
void proc_test_fail_assign(int count) { g_proc_test.fail_assign = count; }
void proc_test_fail_resume(bool enabled) { g_proc_test.fail_resume = enabled; }
void proc_test_throw_on_warning(bool enabled) { g_proc_test.throw_on_warning = enabled; }
unsigned proc_test_create_calls() { return g_proc_test.create_calls; }
unsigned proc_test_terminate_job_calls() { return g_proc_test.terminate_job_calls; }
unsigned proc_test_snapshot_calls() { return g_proc_test.snapshot_calls; }
unsigned long proc_test_last_pid() { return (unsigned long)g_proc_test.last_pid; }
std::wstring proc_test_last_command_line() { return g_proc_test.last_line; }

bool proc_test_spawn_lock_free() {
    if (g_spawn_lock.ready != 0) {
        if (!TryEnterCriticalSection(&g_spawn_lock.cs))
            return false;
        LeaveCriticalSection(&g_spawn_lock.cs);
        return true;
    }
    return InterlockedCompareExchange(&g_spawn_lock.spin, 0, 0) == 0;
}
#endif

// ---------------------------------------------------------------- UTF donusum

std::string proc_utf8_from_wide(const std::wstring &w) {
    if (w.empty())
        return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
    if (n <= 0)
        return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], n, NULL, NULL);
    return out;
}

std::wstring proc_wide_from_utf8(const std::string &u) {
    if (u.empty())
        return std::wstring();
    if (!valid_utf8_input(u))
        return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), NULL, 0);
    if (n <= 0)
        return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), &out[0], n);
    return out;
}

// ---------------------------------------------------------------- calistirma

ProcResult proc_run(const std::string &command, const std::string &cwd_utf8,
                    unsigned timeout_ms, volatile long *cancel_flag,
                    unsigned max_output_bytes) {
    try {
        return proc_run_impl(command, cwd_utf8, timeout_ms, cancel_flag, max_output_bytes);
    } catch (...) {
        ProcResult f;
        try {
            f.error = "surec hatasi";  // kisa: SSO, yeniden ayirma yok
        } catch (...) {
        }
        return f;
    }
}

// ---------------------------------------------------------------- sanal CWD

CdResolve proc_resolve_cwd_command(const std::string &command, const std::string &cwd_utf8,
                                   std::string &out_cwd_utf8, std::string &out_error) {
    out_cwd_utf8.clear();
    out_error.clear();

    std::string t = trim_ws(command);
    if (t.empty())
        return CD_NOT_COMMAND;

    size_t sp = 0;
    while (sp < t.size() && t[sp] != ' ' && t[sp] != '\t')
        ++sp;
    std::string kw = t.substr(0, sp);
    std::string rest = trim_ws(t.substr(sp));

    std::string arg;
    bool drive_only = false;

    // cd / chdir, bitisik bicimler dahil (cd.., cd\, cd/yol, cd"yol").
    size_t koff = 0;
    if (istarts_with(kw, "chdir"))
        koff = 5;
    else if (istarts_with(kw, "cd"))
        koff = 2;

    if (koff != 0) {
        if (kw.size() > koff) {
            char c = kw[koff];
            if (c == '.' || c == '\\' || c == '/' || c == '"') {
                // Bitisik bicim (cd/d"a  b", cd"a  b"): ilk bosluk tirnak icindedir.
                // Argumanin tamami ham haliyle alinir; ic ardisik bosluklar korunur
                // (KC-01). kw+rest birlestirmesi bosluklari tek bosluga indirirdi.
                arg = t.substr(koff);
                rest.clear();
            } else {
                return CD_NOT_COMMAND;  // "cdx" gibi baska komut adi
            }
        }
        if (!rest.empty()) {
            if (!arg.empty())
                arg += " ";
            arg += rest;
        }
        arg = trim_ws(arg);
        // /d onegi (surucu degistiren cd; bosluksuz /d"yol" dahil, NU-03/YU-03)
        if (istarts_with(arg, "/d") &&
            (arg.size() == 2 || arg[2] == ' ' || arg[2] == '\t' || arg[2] == '"')) {
            arg = trim_ws(arg.substr(2));
        }
        if (arg.empty())
            return CD_NOT_COMMAND;  // duz `cd`: gercek surec calissin, dizini yazsin
    } else if (t.size() == 2 && t[1] == ':' && is_drive_letter((wchar_t)t[0])) {
        drive_only = true;
    } else {
        return CD_NOT_COMMAND;
    }

    if (!drive_only) {
        // K-10: bilesik komut sanal CWD'yi degistirmez; normal surec olarak kosar.
        if (has_unquoted_shell_operator(arg))
            return CD_NOT_COMMAND;
        std::string p = unquote(arg);
        if (p.empty())
            return CD_NOT_COMMAND;
        arg = p;
    }

    std::wstring wpath;
    if (drive_only) {
        wpath.assign(1, (wchar_t)t[0]);
        wpath += L":\\";  // TAHMIN: `X:` -> `X:\` (cmd surucu-bazli CWD'yi korur)
    } else {
        wpath = proc_wide_from_utf8(arg);
        if (wpath.empty()) {
            out_error = "yol UTF-8'den cevrilemedi: " + sanitize_bytes(arg);
            return CD_INVALID;
        }
    }

    std::wstring base_cwd = proc_wide_from_utf8(cwd_utf8);
    if (!cwd_utf8.empty() && base_cwd.empty()) {
        out_error = "calisma klasoru UTF-8'den cevrilemedi";
        return CD_INVALID;  // NU-01: sessizce process_cwd()'ye dusme.
    }

    // Mutlak mi? (\foo, /foo, C:\foo, C:foo -> TAHMIN: C:\foo, \\sunucu\pay)
    std::wstring full_src;
    if (is_sep(wpath[0])) {
        if (wpath.size() >= 2 && is_sep(wpath[1])) {
            out_error = "UNC yolu sanal cd icin desteklenmiyor: " + proc_utf8_from_wide(wpath);
            return CD_INVALID;
        }
        // K-10/O-03: "\logs" -> cwd surucusunun koku ("D:\logs"), surec CWD'si degil.
        std::wstring drive = drive_of(base_cwd);
        if (drive.empty())
            drive = drive_of(process_cwd());
        if (drive.empty()) {
            out_error = "calisma surucusu belirlenemedi";
            return CD_INVALID;
        }
        full_src = drive + wpath;
    } else if (wpath.size() >= 2 && wpath[1] == L':' && is_drive_letter(wpath[0])) {
        if (wpath.size() >= 3 && is_sep(wpath[2])) {
            full_src = wpath;  // tam mutlak
        } else {
            full_src = wpath;
            full_src.insert(2, L"\\");  // "C:foo" -> "C:\foo" (TAHMIN: kok goreli)
        }
    } else {
        std::wstring base = base_cwd;
        if (base.empty())
            base = process_cwd();
        if (base.empty()) {
            out_error = "calisma klasoru belirlenemedi";
            return CD_INVALID;
        }
        if (!is_sep(base[base.size() - 1]))
            base.push_back(L'\\');
        full_src = base + wpath;
    }

    // GetFullPathNameW: ".", ".." ve karisik ayiricilari normalize eder.
    std::wstring buf(full_src.size() + 64, L'\0');
    bool resolved = false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        DWORD n = GetFullPathNameW(full_src.c_str(), (DWORD)buf.size(), &buf[0], NULL);
        if (n == 0) {
            out_error = "yol cozulemedi: " + win_error_text(GetLastError());
            return CD_INVALID;
        }
        if ((size_t)n < buf.size()) {
            buf.resize((size_t)n);
            resolved = true;
            break;
        }
        buf.resize((size_t)n + 1);
    }
    if (!resolved) {
        out_error = "yol cok uzun";
        return CD_INVALID;
    }
    buf = strip_trailing_sep(buf);

    std::string shown = proc_utf8_from_wide(buf);
    DWORD attrs = GetFileAttributesW(buf.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        out_error = "klasor bulunamadi: " + shown + " (" + win_error_text(GetLastError()) + ")";
        return CD_INVALID;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        out_error = "yol klasor degil: " + shown;
        return CD_INVALID;
    }

    out_cwd_utf8 = shown;
    return CD_OK;
}

} // namespace rasat
