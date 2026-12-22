// Rasat Agent — terminal araci birim testleri (harici test kutuphanesi yok).
// Derleme/calistirma komutlari rapor-fix-c.md icinde. Basarisizlikta exit 1,
// sonunda "N/N PASS".
//
// Not: bu test dosyasinin bir kopyasi uygulama dizinine `taskkill.exe` adiyla
// kopyalanir (K-09/NO-06). Kopya "/T" ile cagrilirsa build/ altina isaret yazar;
// boylece eski kodun taskkill'i calistirdigi System32 aramasindan bagimsiz kanitlanir.
#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "cJSON.h"
#include "platform/proc_win32.h"
#include "tools/terminal_tool.h"

static int g_checks = 0;
static int g_fail = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(cond)) {                                                   \
            ++g_fail;                                                    \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);   \
        }                                                                \
    } while (0)

#define CHECKM(cond, ...)                                                \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(cond)) {                                                   \
            ++g_fail;                                                    \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);   \
            std::printf("     ");                                        \
            std::printf(__VA_ARGS__);                                    \
            std::printf("\n");                                           \
        }                                                                \
    } while (0)

namespace {

struct Res {
    bool parsed = false;
    bool ok = false;
    int exit_code = -1;
    std::string output;
    bool truncated = false;
    bool timed_out = false;
    bool cancelled = false;
    double duration_ms = 0.0;
    std::string error;
    std::string warning;
    bool has_warning = false;
    std::string new_cwd;
    bool has_new_cwd = false;
};

Res parse_res(const std::string &raw) {
    Res r;
    cJSON *o = cJSON_Parse(raw.c_str());
    if (o == NULL) {
        std::printf("     (JSON ayristirilamadi: %s)\n", raw.c_str());
        return r;
    }
    r.parsed = true;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, "ok");
    r.ok = (v != NULL) && cJSON_IsTrue(v);
    v = cJSON_GetObjectItemCaseSensitive(o, "exit_code");
    if (v != NULL && cJSON_IsNumber(v))
        r.exit_code = (int)v->valuedouble;
    v = cJSON_GetObjectItemCaseSensitive(o, "output");
    if (v != NULL && cJSON_IsString(v) && v->valuestring != NULL)
        r.output = v->valuestring;
    v = cJSON_GetObjectItemCaseSensitive(o, "truncated");
    r.truncated = (v != NULL) && cJSON_IsTrue(v);
    v = cJSON_GetObjectItemCaseSensitive(o, "timed_out");
    r.timed_out = (v != NULL) && cJSON_IsTrue(v);
    v = cJSON_GetObjectItemCaseSensitive(o, "cancelled");
    r.cancelled = (v != NULL) && cJSON_IsTrue(v);
    v = cJSON_GetObjectItemCaseSensitive(o, "duration_ms");
    if (v != NULL && cJSON_IsNumber(v))
        r.duration_ms = v->valuedouble;
    v = cJSON_GetObjectItemCaseSensitive(o, "error");
    if (v != NULL && cJSON_IsString(v) && v->valuestring != NULL)
        r.error = v->valuestring;
    v = cJSON_GetObjectItemCaseSensitive(o, "warning");
    if (v != NULL && cJSON_IsString(v) && v->valuestring != NULL) {
        r.warning = v->valuestring;
        r.has_warning = true;
    }
    v = cJSON_GetObjectItemCaseSensitive(o, "new_cwd");
    if (v != NULL && cJSON_IsString(v) && v->valuestring != NULL) {
        r.new_cwd = v->valuestring;
        r.has_new_cwd = true;
    }
    cJSON_Delete(o);
    return r;
}

Res run_raw(const rasat::ToolContext &ctx, const std::string &args_json) {
    return parse_res(rasat::tool_terminal(args_json, ctx));
}

Res run_cmd(const rasat::ToolContext &ctx, const std::string &command, long timeout_ms = -1) {
    cJSON *args = cJSON_CreateObject();
    cJSON_AddStringToObject(args, "command", command.c_str());
    if (timeout_ms > 0)
        cJSON_AddNumberToObject(args, "timeout_ms", (double)timeout_ms);
    char *args_txt = cJSON_PrintUnformatted(args);
    std::string args_json = args_txt != NULL ? std::string(args_txt) : std::string();
    if (args_txt != NULL)
        cJSON_free(args_txt);
    cJSON_Delete(args);
    return run_raw(ctx, args_json);
}

std::string absolute_dir(const std::string &relative) {
    std::wstring w = rasat::proc_wide_from_utf8(relative);
    wchar_t buf[2048];
    DWORD n = GetFullPathNameW(w.c_str(), (DWORD)(sizeof buf / sizeof buf[0]), buf, NULL);
    if (n == 0 || n >= (DWORD)(sizeof buf / sizeof buf[0]))
        return relative;
    return rasat::proc_utf8_from_wide(std::wstring(buf, (size_t)n));
}

void make_dirs(const std::string &path) {
    std::wstring w = rasat::proc_wide_from_utf8(path);
    std::wstring cur;
    for (size_t i = 0; i < w.size(); ++i) {
        cur.push_back(w[i]);
        bool boundary = (w[i] == L'\\' || w[i] == L'/') || i + 1 == w.size();
        if (!boundary)
            continue;
        if (cur.size() >= 2 && cur[1] == L':')
            if (cur.size() == 2 || (cur.size() == 3 && (cur[2] == L'\\' || cur[2] == L'/')))
                continue;  // "C:" ve "C:\" icin CreateDirectory cagirma
        CreateDirectoryW(cur.c_str(), NULL);
    }
}

std::string lower_copy(const std::string &s) {
    std::string o = s;
    for (size_t i = 0; i < o.size(); ++i)
        if (o[i] >= 'A' && o[i] <= 'Z')
            o[i] = (char)(o[i] - 'A' + 'a');
    return o;
}

bool same_path(const std::string &a, const std::string &b) {
    std::string x = lower_copy(a), y = lower_copy(b);
    while (x.size() > 3 && (x[x.size() - 1] == '\\' || x[x.size() - 1] == '/'))
        x.erase(x.size() - 1);
    while (y.size() > 3 && (y[y.size() - 1] == '\\' || y[y.size() - 1] == '/'))
        y.erase(y.size() - 1);
    return x == y;
}

bool contains(const std::string &hay, const std::string &needle) {
    return hay.find(needle) != std::string::npos;
}

void delete_file(const std::string &utf8_path) {
    std::wstring w = rasat::proc_wide_from_utf8(utf8_path);
    DeleteFileW(w.c_str());
}

// Buyuk cikti testleri icin satirlari OEM kod sayfasinda (cmd echo'nun urettigi
// baytlarla ayni) dosyaya yazar. `type <dosya>` kabuk for dongusunden cok daha
// hizli ve yuk altinda timeout'a takilmaz; kesme/UTF-8 donusumu ayni yoldan gecer.
bool write_oem_lines(const std::string &utf8_path, const std::vector<std::string> &lines) {
    std::string data;
    for (size_t i = 0; i < lines.size(); ++i) {
        std::wstring w = rasat::proc_wide_from_utf8(lines[i]);
        if (w.empty() && !lines[i].empty())
            return false;
        int n = WideCharToMultiByte(GetOEMCP(), 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
        if (n < 0)
            return false;
        std::string oem((size_t)n, '\0');
        if (n > 0)
            WideCharToMultiByte(GetOEMCP(), 0, w.c_str(), (int)w.size(), &oem[0], n, NULL, NULL);
        data += oem;
        data += "\r\n";
    }
    std::wstring path_w = rasat::proc_wide_from_utf8(utf8_path);
    HANDLE h = CreateFileW(path_w.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD wrote = 0;
    BOOL ok = WriteFile(h, data.data(), (DWORD)data.size(), &wrote, NULL);
    CloseHandle(h);
    return ok != FALSE && (size_t)wrote == data.size();
}

// Gecerli UTF-8 mi? (kesme siniri ve hata JSON'u icin kati dogrulama)
bool valid_utf8(const std::string &s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        size_t need;
        if (c < 0x80) {
            ++i;
            continue;
        } else if (c >= 0xC2 && c <= 0xDF) {
            need = 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            need = 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            need = 4;
        } else {
            return false;
        }
        if (i + need > s.size())
            return false;
        for (size_t k = 1; k < need; ++k)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80)
                return false;
        unsigned char second = (unsigned char)s[i + 1];
        if ((c == 0xE0 && second < 0xA0) || (c == 0xED && second > 0x9F) ||
            (c == 0xF0 && second < 0x90) || (c == 0xF4 && second > 0x8F))
            return false;
        i += need;
    }
    return true;
}

bool output_cut_count(const std::string &s, unsigned long long *value) {
    const std::string begin_mark = "\n...[";
    const std::string end_mark = " bayt kesildi]";
    size_t a = s.find(begin_mark);
    if (a == std::string::npos)
        return false;
    a += begin_mark.size();
    size_t b = s.find(end_mark, a);
    if (b == std::string::npos || b == a)
        return false;
    unsigned long long n = 0;
    for (size_t i = a; i < b; ++i) {
        if (s[i] < '0' || s[i] > '9')
            return false;
        n = n * 10 + (unsigned)(s[i] - '0');
    }
    *value = n;
    return true;
}

// Bu kosuya ozel ping kopyasinin adi (ör. rp_1234.exe). Paralel test kopyalari
// ayni system ping.exe'ini kalabaliklastirmasin diye work dizinine kopyalanir;
// boylece count_proc yalniz kendi sureclerimizi gorur.
std::string g_ping_exe = "ping.exe";
std::string g_ping_cmd = "ping";  // komut satirlarinda acik goreli yol (.\rp_<pid>.exe)

int count_proc(const rasat::ToolContext &ctx, const char *image) {
    (void)ctx;
    // tasklist.exe Win2000'de ve XP Home'da yok; Toolhelp uc hedefte de var.
    std::wstring wanted = rasat::proc_wide_from_utf8(image);
    if (wanted.empty())
        return -1;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return -1;
    PROCESSENTRY32W pe;
    ZeroMemory(&pe, sizeof pe);
    pe.dwSize = sizeof pe;
    int n = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (lstrcmpiW(pe.szExeFile, wanted.c_str()) == 0)
                ++n;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return n;
}

// Surec agacinin olmesini yukten bagimsiz olarak bekle (taban cizgisi/poll).
bool wait_no_ping(const rasat::ToolContext &ctx, unsigned timeout_ms = 6000) {
    DWORD t0 = GetTickCount();
    for (;;) {
        if (count_proc(ctx, g_ping_exe.c_str()) <= 0)
            return true;
        if (GetTickCount() - t0 >= timeout_ms)
            return false;
        Sleep(25);
    }
}

struct CancelArg {
    volatile long *flag;
    DWORD delay_ms;
};

DWORD WINAPI cancel_thread(LPVOID p) {
    CancelArg *a = (CancelArg *)p;
    Sleep(a->delay_ms);
    InterlockedExchange(a->flag, 1);
    return 0;
}

struct ConcArg {
    std::string cwd;
    std::string tag;
    std::string other;
    int runs = 0;
    int bad = 0;
};

// Eszamanli proc_run cagrilarinin birbirine karismadigini kanitlar (U-03).
DWORD WINAPI conc_thread(LPVOID p) {
    ConcArg *a = (ConcArg *)p;
    for (int i = 0; i < 5; ++i) {
        rasat::ProcResult r = rasat::proc_run("echo " + a->tag, a->cwd, 20000, NULL, 4096);
        ++a->runs;
        if (!r.started || !contains(r.output, a->tag) || contains(r.output, a->other) ||
            r.output.size() > 4096)
            ++a->bad;
    }
    return 0;
}

// Kosu surerken ping sayisini ornekler: `start /b` gercekten torun dogurdu mu?
// Komut yardimci thread'de kosar, ana thread gorulene kadar poll eder; boylece
// zamanlama (Sleep) yarisina degil gercek senkronizasyona dayanir.
struct ProbeRunArg {
    const rasat::ToolContext *ctx;
    std::string command;
    long timeout_ms;
    Res res;
    volatile LONG done;
};

DWORD WINAPI probe_run_thread(LPVOID p) {
    ProbeRunArg *a = (ProbeRunArg *)p;
    a->res = run_cmd(*a->ctx, a->command, a->timeout_ms);
    InterlockedExchange(&a->done, 1);
    return 0;
}

#ifdef RASAT_PROC_TEST
struct LockProbeArg {
    bool free = false;
};

DWORD WINAPI lock_probe_thread(LPVOID p) {
    LockProbeArg *a = (LockProbeArg *)p;
    // Baska thread'den denemek gerekir: CRITICAL_SECTION ayni thread'de recursive'dir.
    a->free = rasat::proc_test_spawn_lock_free();
    return 0;
}

void kill_injected_pid(unsigned long pid) {
    if (pid == 0)
        return;
    // Olasi torun surecleri de (orn. mutantta cmd'nin baslattigi ping) temizle.
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        DWORD pids[64];
        size_t np = 0;
        pids[np++] = (DWORD)pid;
        for (size_t scan = 0; scan < np && np < 64; ++scan) {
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
                    if (!dup && np < 64)
                        pids[np++] = pe.th32ProcessID;
                } while (Process32NextW(snap, &pe));
            }
        }
        CloseHandle(snap);
        for (size_t i = np; i > 0; --i) {
            if (pids[i - 1] == (DWORD)pid)
                continue;
            HANDLE ch = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pids[i - 1]);
            if (ch != NULL) {
                TerminateProcess(ch, 1);
                WaitForSingleObject(ch, 3000);
                CloseHandle(ch);
            }
        }
    }
    HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, (DWORD)pid);
    if (h == NULL)
        return;
    TerminateProcess(h, 1);
    WaitForSingleObject(h, 3000);
    CloseHandle(h);
}
#endif

#ifdef RASAT_TERMINAL_TEST
volatile LONG g_cjson_test_live = 0;

void *cjson_test_malloc(size_t n) {
    void *p = std::malloc(n);
    if (p != NULL)
        InterlockedIncrement(&g_cjson_test_live);
    return p;
}

void cjson_test_free(void *p) {
    if (p != NULL) {
        InterlockedDecrement(&g_cjson_test_live);
        std::free(p);
    }
}
#endif

} // namespace

int main(int argc, char **argv) {
    // K-09 regresyon yardimcisi: bu exe `taskkill.exe` olarak kopyalanip eski
    // kodun `taskkill.exe /T /F /PID n` cagrisiyla calistirilirsa isaret yazar.
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "/T") == 0 || std::strcmp(argv[i], "/t") == 0) {
            HANDLE h = CreateFileW(L"fake_taskkill_ran.txt", GENERIC_WRITE, 0, NULL,
                                   CREATE_ALWAYS, 0, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD wrote = 0;
                WriteFile(h, "x", 1, &wrote, NULL);
                CloseHandle(h);
            }
            return 0;
        }
    }

    // --- calisma klasorleri -------------------------------------------------
    // Her test kopyasi kendi work_<pid> ve kendi ping kopyasini kullanir; paralel
    // kopyalar isaret dosyalarini/surec sayimini paylasmaz.
    g_ping_exe = "rp_" + std::to_string((unsigned long)GetCurrentProcessId()) + ".exe";
    std::string work = absolute_dir("build/tests/terminal/work_" +
                                    std::to_string((unsigned long)GetCurrentProcessId()));
    std::string sub = work + "\\sub";
    make_dirs(work);
    make_dirs(sub);
    CHECKM(GetFileAttributesW(rasat::proc_wide_from_utf8(work).c_str()) != INVALID_FILE_ATTRIBUTES,
           "calisma klasoru olusturulamadi: %s", work.c_str());
    CHECKM(GetFileAttributesW(rasat::proc_wide_from_utf8(sub).c_str()) != INVALID_FILE_ATTRIBUTES,
           "alt klasor olusturulamadi: %s", sub.c_str());
    {
        wchar_t sysdir[MAX_PATH + 1];
        UINT sn = GetSystemDirectoryW(sysdir, (UINT)(sizeof sysdir / sizeof sysdir[0]));
        std::wstring ping_src = sn > 0 ? std::wstring(sysdir, (size_t)sn) + L"\\ping.exe"
                                       : std::wstring(L"C:\\Windows\\System32\\ping.exe");
        std::wstring ping_dst =
            rasat::proc_wide_from_utf8(work + "\\" + g_ping_exe);
        delete_file(work + "\\" + g_ping_exe);
        if (CopyFileW(ping_src.c_str(), ping_dst.c_str(), FALSE) != FALSE) {
            g_ping_cmd = ".\\" + g_ping_exe;
        } else {
            g_ping_exe = "ping.exe";
            g_ping_cmd = "ping";
            CHECKM(false, "test ping kopyasi olusturulamadi: %s",
                   rasat::proc_utf8_from_wide(ping_src).c_str());
        }
    }

    rasat::ToolContext ctx;
    ctx.cwd_utf8 = work;
    volatile long cancel_flag = 0;
    ctx.cancel_flag = &cancel_flag;

    // --- 1) basit echo ------------------------------------------------------
    {
        Res r = run_cmd(ctx, "echo merhaba");
        CHECKM(r.parsed && r.ok, "echo merhaba basarisiz: ok=%d err=%s", (int)r.ok, r.error.c_str());
        CHECKM(contains(r.output, "merhaba"), "cikti 'merhaba' icermiyor: [%s]", r.output.c_str());
        CHECKM(r.exit_code == 0, "exit_code=%d (0 bekleniyordu)", r.exit_code);
        CHECK(!r.timed_out);
        CHECK(!r.cancelled);
        CHECK(!r.truncated);
        CHECK(!r.has_new_cwd);
        CHECKM(!r.has_warning, "normal kosuda warning olmamali: %s", r.warning.c_str());
        CHECKM(r.duration_ms < 5000.0, "echo cok uzun surdu: %.0f ms", r.duration_ms);
    }

    // --- 2) exit code -------------------------------------------------------
    {
        Res r = run_cmd(ctx, "exit /b 3");
        CHECKM(r.parsed && r.ok, "exit /b 3 basarisiz: err=%s", r.error.c_str());
        CHECKM(r.exit_code == 3, "exit_code=%d (3 bekleniyordu)", r.exit_code);
        CHECK(!r.timed_out);
    }

    // --- 3) stderr stdout ile birlesiyor -----------------------------------
    {
        Res r = run_cmd(ctx, "echo hata 1>&2");
        CHECKM(r.parsed && r.ok, "stderr komutu basarisiz: err=%s", r.error.c_str());
        CHECKM(contains(r.output, "hata"), "stderr ciktiya karismadi: [%s]", r.output.c_str());
    }

    // --- 4) Turkce karakterler (OEM -> UTF-8) ------------------------------
    {
        const std::string tr = "çğıöşü ÇĞİÖŞÜ";
        Res r = run_cmd(ctx, "echo " + tr);
        CHECKM(r.parsed && r.ok, "turkce komut basarisiz: err=%s", r.error.c_str());
        CHECKM(contains(r.output, tr), "turkce cikti bozuk: [%s]", r.output.c_str());
        CHECK(valid_utf8(r.output));
    }

    // --- 5) buyuk cikti: kesme + cocuk kilitlenmemesi -----------------------
    // 20000 satir ~190 KB: 64 KB boru tamponunu ve 32768 bayt sinirini asar; cocuk
    // dolan boruda kilitlenmemeli (okuyucu surekli bosaltir), kesme ve bas/son korunur.
    // Dosya `type` ile beslenir: kabuk `for /l` dongusu yuk altinda 60 sn
    // timeout'unu asiyordu; ayni bayt akisi kesme/UTF-8 yolundan gecer.
    {
        std::vector<std::string> lines;
        lines.reserve(20000);
        for (int i = 1; i <= 20000; ++i)
            lines.push_back("satir" + std::to_string(i));
        std::string f = work + "\\big_out.txt";
        CHECKM(write_oem_lines(f, lines), "buyuk cikti dosyasi olusturulamadi");
        Res r = run_cmd(ctx, "type \"" + f + "\"", 60000);
        CHECKM(r.parsed && r.ok, "buyuk cikti komutu basarisiz: err=%s", r.error.c_str());
        CHECKM(r.truncated, "truncated=true bekleniyordu (cikti %lu bayt)",
               (unsigned long)r.output.size());
        CHECKM(r.output.size() <= (size_t)32768 + 64, "kesilmis cikti cok buyuk: %lu bayt",
               (unsigned long)r.output.size());
        CHECKM(contains(r.output, "satir1\r\n"), "bas tarafinda satir1 yok");
        CHECKM(contains(r.output, "satir20000"), "son tarafta satir20000 yok");
        CHECKM(contains(r.output, "kesildi"), "kesme isareti yok");
        CHECKM(r.duration_ms < 60000.0, "cocuk kilitlendi gibi: %.0f ms", r.duration_ms);
        CHECK(valid_utf8(r.output));
        delete_file(f);
    }

    // --- 6) timeout ---------------------------------------------------------
    {
        Res r = run_cmd(ctx, g_ping_cmd + " -n 30 127.0.0.1", 1500);
        CHECKM(r.parsed && r.ok, "timeout komutu basarisiz: err=%s", r.error.c_str());
        CHECKM(r.timed_out, "timed_out=true bekleniyordu");
        CHECKM(r.duration_ms < 5000.0, "timeout cok uzun surdu: %.0f ms", r.duration_ms);
    }

    CHECKM(wait_no_ping(ctx), "timeout sonrasi ping sureci kaldi");

    // --- 6b) timeout'ta TORUN surec gercekten oldu mu? (O-07 duzeltmesi) ----
    // Isaret dosyasini alt `cmd /c` yazar; yalniz ust surec oldurulse dosya olusur.
    {
        std::string marker = work + "\\kill_marker.txt";
        std::wstring marker_w = rasat::proc_wide_from_utf8(marker);
        // Kontrol kosusu: ayni komut oldurulmezse alt surec isareti YAZAR.
        // Bu olmadan asil test "komut yanlis kuruldu" diye de yesil yanabilirdi.
        delete_file(marker);
        Res c = run_cmd(ctx,
                        "cmd /c \"" + g_ping_cmd + " -n 2 127.0.0.1 >nul & echo bitti>" +
                            marker + "\"",
                        60000);
        CHECKM(c.parsed && c.ok, "kontrol komutu basarisiz: err=%s", c.error.c_str());
        CHECKM(!c.timed_out, "kontrol komutu zaman asimina ugramamali");
        CHECKM(GetFileAttributesW(marker_w.c_str()) != INVALID_FILE_ATTRIBUTES,
               "kontrol: alt cmd isaret dosyasini yazmadi (komut kurulumu bozuk)");
        delete_file(marker);

        Res r = run_cmd(ctx,
                        "cmd /c \"" + g_ping_cmd + " -n 5 127.0.0.1 >nul & echo bitti>" +
                            marker + "\"",
                        1200);
        CHECKM(r.parsed && r.ok, "kill testi komutu basarisiz: err=%s", r.error.c_str());
        CHECKM(r.timed_out, "kill testi timeout uretmedi");
        CHECKM(wait_no_ping(ctx), "torun ping sureci oldurulmedi");
        Sleep(300);  // ping -n 5 ~4 sn: oldurulmediyse isaret dosyasi bu arada olusurdu
        CHECKM(GetFileAttributesW(marker_w.c_str()) == INVALID_FILE_ATTRIBUTES,
               "torun surec olmemis: isaret dosyasi olustu (%s)", marker.c_str());
        delete_file(marker);
    }

    // --- 6b2) torun isaret dosyasi: `start /b cmd /c ...` (2 seviye torun) --
    {
        std::string marker = work + "\\kill_marker2.txt";
        std::wstring marker_w = rasat::proc_wide_from_utf8(marker);
        // Kontrol: ust cmd, torun isareti yazana kadar bekler; boylece yuk altinda
        // iki ayri ping hizinin yarisina kalmaz. Ayni tirnak kalibi asil testtedir.
        delete_file(marker);
        Res c = run_cmd(ctx,
                        "start /b cmd /c \"" + g_ping_cmd +
                            " -n 2 127.0.0.1 >nul & echo bitti>" + marker +
                            "\" & for /l %i in (1,1,20) do @if not exist \"" + marker + "\" " +
                            g_ping_cmd + " -n 2 127.0.0.1 >nul",
                        90000);
        CHECKM(c.parsed && c.ok, "start /b kontrol komutu basarisiz: err=%s", c.error.c_str());
        CHECKM(!c.timed_out, "start /b kontrol komutu zaman asimina ugramamali");
        CHECKM(GetFileAttributesW(marker_w.c_str()) != INVALID_FILE_ATTRIBUTES,
               "start /b kontrolu isareti gormedi (komut kurulumu bozuk)");
        delete_file(marker);

        Res r = run_cmd(ctx,
                        "start /b cmd /c \"" + g_ping_cmd +
                            " -n 4 127.0.0.1 >nul & echo bitti>" + marker + "\"",
                        20000);
        CHECKM(r.parsed && r.ok, "start /b cmd komutu basarisiz: err=%s", r.error.c_str());
        CHECKM(!r.timed_out, "start /b cmd zaman asimina ugramamali");
        CHECKM(r.duration_ms < 3000.0, "start /b cmd hemen donmedi: %.0f ms", r.duration_ms);
        CHECKM(wait_no_ping(ctx, 3000), "start /b torun ping sureci oldurulmedi");
        Sleep(300);
        CHECKM(GetFileAttributesW(marker_w.c_str()) == INVALID_FILE_ATTRIBUTES,
               "start /b torun agaci olmemis: isaret dosyasi olustu (%s)", marker.c_str());
        delete_file(marker);
    }

    // --- 6c) K-08: `start /b ping` hemen doner ve ping OLUR -----------------
    // Eski kod: cmd hemen cikar, ping pipe'i tutar, fonksiyon 7 sn bekleyip
    // serbest kalmis yigina yazar (UAF). Yeni kod: job kapaninca ping olur.
    {
        CHECKM(wait_no_ping(ctx), "taban cizgisi temizlenemedi");
        int before = count_proc(ctx, g_ping_exe.c_str());
        CHECKM(before == 0, "taban cizgisi: hala ping calisiyor (%d)", before);

        // Kontrol: kosu surerken gercekten bir ping yasiyor mu? (bosa dusmesin)
        // Komut worker thread'de kosar; ana thread ping gorulene kadar poll eder.
        ProbeRunArg pr;
        pr.ctx = &ctx;
        pr.command = "start /b " + g_ping_cmd + " -n 8 127.0.0.1 & " + g_ping_cmd +
                     " -n 4 127.0.0.1 >nul";
        pr.timeout_ms = 30000;
        pr.done = 0;
        HANDLE ph = CreateThread(NULL, 0, probe_run_thread, &pr, 0, NULL);
        CHECK(ph != NULL);
        int seen = 0;
        if (ph != NULL) {
            DWORD poll0 = GetTickCount();
            while (InterlockedCompareExchange(&pr.done, 0, 0) == 0) {
                if (count_proc(ctx, g_ping_exe.c_str()) >= 1) {
                    seen = 1;
                    break;
                }
                if (GetTickCount() - poll0 > 30000)
                    break;
                Sleep(20);
            }
            WaitForSingleObject(ph, 40000);
            CloseHandle(ph);
        }
        Res p = pr.res;
        CHECKM(p.parsed && p.ok, "esnek kosu basarisiz: err=%s", p.error.c_str());
        CHECKM(!p.timed_out, "esnek kosu zaman asimina ugramamali");
        CHECKM(seen >= 1, "kontrol: kosu surerken ping gorulmedi (start calismadi?)");
        CHECKM(wait_no_ping(ctx, 3000), "kontrol kosusundan sonra ping yasiyor");

        Res r = run_cmd(ctx, "start /b " + g_ping_cmd + " -n 15 127.0.0.1", 8000);
        CHECKM(r.parsed && r.ok, "start /b komutu basarisiz: err=%s", r.error.c_str());
        CHECKM(!r.timed_out, "start /b zaman asimina ugramamali (cmd hemen cikar)");
        CHECKM(r.duration_ms < 3000.0, "fonksiyon 3 sn'den gec dondu: %.0f ms", r.duration_ms);
        CHECKM(wait_no_ping(ctx, 3000), "torun ping sureci oldurulmedi");
        int after = count_proc(ctx, g_ping_exe.c_str());
        CHECKM(after == 0, "torun ping sureci yasiyor: before=%d after=%d", before, after);
    }

    // --- 6d) ic ice cmd /c cmd /c: tum agac olur ---------------------------
    {
        CHECKM(wait_no_ping(ctx), "taban cizgisi temizlenemedi");
        CHECK(count_proc(ctx, g_ping_exe.c_str()) == 0);
        Res r = run_cmd(ctx, "cmd /c cmd /c " + g_ping_cmd + " -n 20 127.0.0.1", 1000);
        CHECKM(r.parsed && r.ok, "ic ice cmd komutu basarisiz: err=%s", r.error.c_str());
        CHECKM(r.timed_out, "ic ice cmd timeout uretmedi");
        CHECKM(r.duration_ms < 4000.0, "ic ice cmd timeout cok uzun: %.0f ms", r.duration_ms);
        CHECKM(wait_no_ping(ctx, 3000), "ic ice cmd: ping hala yasiyor");
    }

    // --- 7) cancel_flag ile iptal ------------------------------------------
    {
        CancelArg arg;
        arg.flag = &cancel_flag;
        arg.delay_ms = 400;
        cancel_flag = 0;
        HANDLE th = CreateThread(NULL, 0, cancel_thread, &arg, 0, NULL);
        CHECK(th != NULL);
        Res r = run_cmd(ctx, g_ping_cmd + " -n 30 127.0.0.1", 60000);
        if (th != NULL) {
            WaitForSingleObject(th, 15000);
            CloseHandle(th);
        }
        cancel_flag = 0;
        CHECKM(r.parsed && r.ok, "cancel komutu basarisiz: err=%s", r.error.c_str());
        CHECKM(r.cancelled, "cancelled=true bekleniyordu");
        CHECKM(!r.timed_out, "cancel sirasinda timed_out olmamali");
        CHECKM(r.duration_ms < 5000.0, "iptal cok uzun surdu: %.0f ms", r.duration_ms);
    }

    // --- 7b) O-04: iptal surec BASLAMADAN once gorulur ---------------------
    {
        std::string marker = work + "\\pre_cancel_marker.txt";
        delete_file(marker);
        cancel_flag = 1;
        Res r = run_cmd(ctx, "echo evet>\"" + marker + "\"");
        cancel_flag = 0;
        CHECKM(r.parsed && r.ok, "erken iptal JSON'u bozuk: err=%s", r.error.c_str());
        CHECKM(r.cancelled, "erken iptalde cancelled=true bekleniyordu");
        CHECK(!r.timed_out);
        CHECKM(r.output.empty(), "erken iptalde cikti olmamali: [%s]", r.output.c_str());
        CHECKM(GetFileAttributesW(rasat::proc_wide_from_utf8(marker).c_str()) ==
                   INVALID_FILE_ATTRIBUTES,
               "erken iptalde komut yine de calismis (isaret dosyasi var)");
    }

    // --- 8) sanal CWD: cd .. ------------------------------------------------
    {
        rasat::ToolContext c2 = ctx;
        c2.cwd_utf8 = sub;
        Res r = run_cmd(c2, "cd ..");
        CHECKM(r.parsed && r.ok, "cd .. basarisiz: err=%s", r.error.c_str());
        CHECKM(r.has_new_cwd, "new_cwd alani yok");
        CHECKM(same_path(r.new_cwd, work), "new_cwd=%s, beklenen=%s", r.new_cwd.c_str(),
               work.c_str());
        CHECK(r.output.empty());
        CHECK(r.exit_code == 0);
    }

    // --- 8b) sanal CWD: chdir / cd /d --------------------------------------
    {
        rasat::ToolContext c2 = ctx;
        c2.cwd_utf8 = sub;
        Res r = run_cmd(c2, "chdir ..");
        CHECKM(r.parsed && r.ok && r.has_new_cwd, "chdir .. cozulmedi");
        CHECKM(same_path(r.new_cwd, work), "chdir new_cwd=%s", r.new_cwd.c_str());

        Res r2 = run_cmd(ctx, "cd /d \"" + sub + "\"");
        CHECKM(r2.parsed && r2.ok && r2.has_new_cwd, "cd /d <alt> cozulmedi");
        CHECKM(same_path(r2.new_cwd, sub), "cd /d new_cwd=%s", r2.new_cwd.c_str());
    }

    // --- 8c) U-05: bitisik `cd..` ve `cd\` ---------------------------------
    {
        rasat::ToolContext c2 = ctx;
        c2.cwd_utf8 = sub;
        Res r = run_cmd(c2, "cd..");
        CHECKM(r.parsed && r.ok && r.has_new_cwd, "cd.. taninmadi: err=%s", r.error.c_str());
        CHECKM(same_path(r.new_cwd, work), "cd.. new_cwd=%s", r.new_cwd.c_str());

        Res r2 = run_cmd(c2, "cd\\");
        CHECKM(r2.parsed && r2.ok && r2.has_new_cwd, "cd\\ taninmadi: err=%s", r2.error.c_str());
        CHECKM(r2.new_cwd.size() == 3 && r2.new_cwd[1] == ':' && r2.new_cwd[0] >= 'A' &&
                   r2.new_cwd[0] <= 'Z',
               "cd\\ kok cozulmedi: new_cwd=%s", r2.new_cwd.c_str());
    }

    // --- 8d) O-03/NU-04: tek basli `\yol`, var olan gercek klasorle -----
    {
        wchar_t win[1024];
        UINT wn = GetWindowsDirectoryW(win, (UINT)(sizeof win / sizeof win[0]));
        CHECKM(wn > 0 && wn < (UINT)(sizeof win / sizeof win[0]),
               "GetWindowsDirectoryW basarisiz");
        std::string win_abs = rasat::proc_utf8_from_wide(std::wstring(win, (size_t)wn));
        CHECKM(win_abs.size() >= 3 && win_abs[1] == ':', "Windows dizini beklenmedik: %s",
               win_abs.c_str());
        std::string root_rel = win_abs.size() >= 2 ? win_abs.substr(2) : std::string();
        rasat::ToolContext c2 = ctx;
        c2.cwd_utf8 = win_abs;  // surucu kokunden bagimsiz ve klasor kesin var
        Res r = run_cmd(c2, "cd " + root_rel);
        CHECKM(r.parsed && r.ok && r.has_new_cwd, "cd %s cozulmedi: err=%s",
               root_rel.c_str(), r.error.c_str());
        CHECKM(same_path(r.new_cwd, win_abs),
               "kok-goreli cd new_cwd=%s, beklenen=%s", r.new_cwd.c_str(), win_abs.c_str());
    }

    // --- 8e) K-10: bilesik komutlar sanal CWD'yi degistirmez ---------------
    {
        Res r = run_cmd(ctx, "cd " + sub + " && echo bitti");
        CHECKM(r.parsed && r.ok, "cd && echo basarisiz: err=%s", r.error.c_str());
        CHECKM(!r.has_new_cwd, "cd && echo sanal CWD degistirmemeli");
        CHECKM(contains(r.output, "bitti"), "cd && echo ciktisi yok: [%s]", r.output.c_str());

        Res r2 = run_cmd(ctx, "cd " + sub + " >nul");
        CHECKM(r2.parsed && r2.ok, "cd >nul basarisiz: err=%s", r2.error.c_str());
        CHECKM(!r2.has_new_cwd, "cd >nul sanal CWD degistirmemeli");

        Res r3 = run_cmd(ctx, "cd " + sub + " | more");
        CHECKM(r3.parsed && r3.ok, "cd | more basarisiz: err=%s", r3.error.c_str());
        CHECKM(!r3.has_new_cwd, "cd | more sanal CWD degistirmemeli");

        Res r4 = run_cmd(ctx, "cd \"Z:\\rasat_yok_klasor\" && echo gitmedi");
        CHECKM(r4.parsed && r4.ok, "bozuk cd && echo JSON'u bozuk: err=%s", r4.error.c_str());
        CHECKM(!r4.has_new_cwd, "bozuk cd && echo sanal CWD degistirmemeli");
        CHECKM(r4.exit_code != 0, "bozuk cd && echo exit_code=0 olmamali");
    }

    // --- 8f) KC-01: bitisik cd/d"yol" ve cd"yol" icinde ardisik bosluklar ---
    {
        wchar_t tmp_buf[MAX_PATH + 1];
        DWORD tn = GetTempPathW(MAX_PATH, tmp_buf);
        CHECKM(tn > 0 && tn < MAX_PATH, "GetTempPathW basarisiz");
        std::string tmp_base = rasat::proc_utf8_from_wide(std::wstring(tmp_buf, (size_t)tn));
        while (!tmp_base.empty() && (tmp_base[tmp_base.size() - 1] == '\\' ||
                                     tmp_base[tmp_base.size() - 1] == '/'))
            tmp_base.erase(tmp_base.size() - 1);
        DWORD kc_tick = GetTickCount();
        std::string kc_root = tmp_base + "\\rasat_kc01_" +
                              std::to_string((unsigned long)GetCurrentProcessId()) + "_" +
                              std::to_string((unsigned long)kc_tick);
        std::string kc_sub = kc_root + "\\a  b";
        CHECKM(CreateDirectoryW(rasat::proc_wide_from_utf8(kc_root).c_str(), NULL) != FALSE,
               "KC-01 gecici kok olusmadi");
        CHECKM(CreateDirectoryW(rasat::proc_wide_from_utf8(kc_sub).c_str(), NULL) != FALSE,
               "KC-01 'a  b' klasoru olusmadi");

        rasat::ToolContext c2 = ctx;
        c2.cwd_utf8 = kc_root;
        Res r1 = run_cmd(c2, "cd/d\"" + kc_sub + "\"");
        CHECKM(r1.parsed && r1.ok && r1.has_new_cwd,
               "KC-01 cd/d\"...a  b\" cozulmedi: err=%s", r1.error.c_str());
        CHECKM(same_path(r1.new_cwd, kc_sub), "KC-01 cd/d new_cwd=%s beklenen=%s",
               r1.new_cwd.c_str(), kc_sub.c_str());

        Res r2 = run_cmd(c2, "cd\"" + kc_sub + "\"");
        CHECKM(r2.parsed && r2.ok && r2.has_new_cwd,
               "KC-01 cd\"...a  b\" cozulmedi: err=%s", r2.error.c_str());
        CHECKM(same_path(r2.new_cwd, kc_sub), "KC-01 cd\" new_cwd=%s beklenen=%s",
               r2.new_cwd.c_str(), kc_sub.c_str());

        RemoveDirectoryW(rasat::proc_wide_from_utf8(kc_sub).c_str());
        RemoveDirectoryW(rasat::proc_wide_from_utf8(kc_root).c_str());
        CHECKM(GetFileAttributesW(rasat::proc_wide_from_utf8(kc_root).c_str()) ==
                   INVALID_FILE_ATTRIBUTES,
               "KC-01 gecici klasor silinmedi");
    }

    // --- 9) olmayan klasore cd -> hata -------------------------------------
    {
        Res r = run_cmd(ctx, "cd \"Z:\\rasat_boyle_bir_klasor_yok\"");
        CHECKM(r.parsed, "cd hata sonucu JSON degil");
        CHECKM(!r.ok, "olmayan klasore cd ok:true dondu");
        CHECKM(!r.error.empty(), "hata mesaji bos");
        CHECK(!r.has_new_cwd);
    }

    // --- 9b) dosyaya cd -> "klasor degil" + UNC reddi ----------------------
    {
        std::string file = work + "\\dosya.txt";
        HANDLE h = CreateFileW(rasat::proc_wide_from_utf8(file).c_str(), GENERIC_WRITE, 0, NULL,
                               CREATE_ALWAYS, 0, NULL);
        CHECKM(h != INVALID_HANDLE_VALUE, "test dosyasi olusturulamadi");
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
        Res r = run_cmd(ctx, "cd \"" + file + "\"");
        CHECKM(r.parsed && !r.ok, "dosyaya cd hata dondurmedi: ok=%d", (int)r.ok);
        CHECKM(contains(lower_copy(r.error), "klasor degil"), "beklenen hata yok: %s",
               r.error.c_str());

        Res u = run_cmd(ctx, "cd \\\\localhost\\c$");
        CHECKM(u.parsed && !u.ok, "UNC cd reddedilmedi: ok=%d", (int)u.ok);
        CHECKM(contains(lower_copy(u.error), "unc"), "UNC hata metni yok: %s", u.error.c_str());
    }

    // --- 10) cwd parametresi uygulaniyor mu --------------------------------
    {
        Res r = run_cmd(ctx, "cd");
        CHECKM(r.parsed && r.ok, "duz cd basarisiz: err=%s", r.error.c_str());
        CHECKM(!r.has_new_cwd, "duz cd sanal cozulmemeli");
        CHECKM(contains(lower_copy(r.output), lower_copy(work)),
               "surec cwd'si uygulanmamis: cikti=[%s] beklenen=%s", r.output.c_str(),
               work.c_str());
    }

    // --- 11) gecersiz JSON / bos komut / commandsiz ------------------------
    {
        std::string a = rasat::tool_terminal("{bu json degil", ctx);
        CHECKM(a.find("\"ok\":false") != std::string::npos, "bozuk JSON ok:false donmedi: %s",
               a.c_str());
        std::string b = rasat::tool_terminal("{\"command\":\"   \"}", ctx);
        CHECKM(b.find("\"ok\":false") != std::string::npos, "bos komut ok:false donmedi: %s",
               b.c_str());
        std::string c = rasat::tool_terminal("{}", ctx);
        CHECKM(c.find("\"ok\":false") != std::string::npos, "command'siz arg ok:false donmedi: %s",
               c.c_str());
        std::string d = rasat::tool_terminal(std::string(5000, 'x'), ctx);
        CHECKM(d.find("\"ok\":false") != std::string::npos,
               "cok uzun bozuk JSON ok:false donmedi (K-11)");
        // R7-K02: NUL / gecersiz u-kacisi komutu kirpmadan once reddedilir.
        std::string e = rasat::tool_terminal("{\"command\":\"echo ok\\u0000 && evil\"}", ctx);
        CHECKM(e.find("\"ok\":false") != std::string::npos && e.find("NUL") != std::string::npos,
               "u0000 iceren komut reddedilmedi: %s", e.c_str());
        std::string f = rasat::tool_terminal("{\"command\":\"echo ok\\u000g && evil\"}", ctx);
        CHECKM(f.find("\"ok\":false") != std::string::npos && f.find("NUL") != std::string::npos,
               "u000g iceren komut reddedilmedi: %s", f.c_str());
        std::string g = rasat::tool_terminal(
            std::string("{\"command\":\"echo ok\"}") + std::string(1, '\0') + "GARBAGE", ctx);
        CHECKM(g.find("\"ok\":false") != std::string::npos,
               "ham NUL sonrasi cop kabul edildi: %s", g.c_str());
        std::string h = rasat::tool_terminal("{\"command\":\"echo ok\"} artik", ctx);
        CHECKM(h.find("\"ok\":false") != std::string::npos,
               "JSON sonrasi artik metin kabul edildi: %s", h.c_str());
    }

    // --- 12) U-02: gecersiz cwd sessizce dusmez ----------------------------
    {
        rasat::ToolContext c2 = ctx;
        c2.cwd_utf8 = work + "\\yok_boyle_klasor_xyz";
        Res r = run_cmd(c2, "echo olmamali");
        CHECKM(r.parsed, "gecersiz cwd sonucu JSON degil");
        CHECKM(!r.ok, "gecersiz cwd ok:true dondu");
        CHECKM(!r.error.empty(), "gecersiz cwd hatasi bos");

        rasat::ToolContext c3 = ctx;
        c3.cwd_utf8 = std::string("\xff\xfe\xfd", 3);
        Res r3 = run_cmd(c3, "echo olmamali");
        CHECKM(r3.parsed && !r3.ok, "gecersiz UTF-8 cwd ok:true dondu");
        CHECKM(rasat::proc_wide_from_utf8(c3.cwd_utf8).empty(),
               "U-02: gecersiz UTF-8, replacement karakterle kabul edildi");

        // NU-01: sanal cd de ayni hatayi vermeli; surec CWD'sine dusmemeli.
        Res r4 = run_cmd(c3, "cd .");
        CHECKM(r4.parsed && !r4.ok,
               "NU-01: gecersiz UTF-8 cwd ile sanal cd surec CWD'sine dustu");
        CHECKM(!r4.has_new_cwd, "NU-01: bozuk cwd icin new_cwd uretildi: %s",
               r4.new_cwd.c_str());
        CHECKM(contains(lower_copy(r4.error), "utf-8"),
               "NU-01: bozuk UTF-8 acikca reddedilmedi, yol hatasina donustu: %s",
               r4.error.c_str());
    }

    // --- 13) O-02: timeout_ms 0.5 zaman asimini KAPATMAZ -------------------
    {
        Res r = run_raw(ctx, "{\"command\":\"" + g_ping_cmd +
                                 " -n 30 127.0.0.1\",\"timeout_ms\":0.5}");
        CHECKM(r.parsed && r.ok, "0.5 ms timeout JSON'u bozuk: err=%s", r.error.c_str());
        CHECKM(r.timed_out, "timeout_ms=0.5 zaman asimi uretmedi");
        CHECKM(r.duration_ms < 5000.0, "0.5 ms timeout cok uzun: %.0f ms", r.duration_ms);
    }

    // --- 14) negatif timeout_ms gecersiz sayilir (varsayilan kullanilir) ---
    {
        Res r = run_raw(ctx, "{\"command\":\"echo negatif\",\"timeout_ms\":-5}");
        CHECKM(r.parsed && r.ok, "negatif timeout JSON'u bozuk: err=%s", r.error.c_str());
        CHECKM(!r.timed_out, "negatif timeout zaman asimi uretmemeli");
        CHECKM(contains(r.output, "negatif"), "negatif timeout cikti yok: [%s]",
               r.output.c_str());
    }

    // --- 15) dev timeout_ms 1 saat sinirina kirpilir -----------------------
    {
        Res r = run_raw(ctx, "{\"command\":\"echo dev\",\"timeout_ms\":1e18}");
        CHECKM(r.parsed && r.ok, "dev timeout JSON'u bozuk: err=%s", r.error.c_str());
        CHECKM(!r.timed_out, "dev timeout echo'yu zaman asimina ugratmamali");
        CHECKM(contains(r.output, "dev"), "dev timeout cikti yok: [%s]", r.output.c_str());
        CHECKM(r.duration_ms < 5000.0, "dev timeout cok uzun: %.0f ms", r.duration_ms);
    }

    // --- 16) O-01: cok baytli Turkce cikti kesmede UTF-8 gecerli -----------
    {
        rasat::ToolContext c2 = ctx;
        c2.max_output_bytes = 8000;
        std::vector<std::string> lines(6000, "çğışöüçğışöü");
        std::string f = work + "\\tr_big_out.txt";
        CHECKM(write_oem_lines(f, lines), "turkce cikti dosyasi olusturulamadi");
        Res r = run_cmd(c2, "type \"" + f + "\"", 60000);
        CHECKM(r.parsed && r.ok, "turkce buyuk cikti basarisiz: err=%s", r.error.c_str());
        CHECKM(r.truncated, "turkce buyuk ciktida truncated=true bekleniyordu");
        CHECKM(r.output.size() <= (size_t)8000 + 64,
               "UTF-8 kesme siniri asildi: %lu bayt (max 8000)",
               (unsigned long)r.output.size());
        CHECK(valid_utf8(r.output));
        CHECKM(contains(r.output, "kesildi"), "kesme isareti yok");
        CHECKM(contains(r.output, "çğışöü"), "bas tarafta turkce karakterler bozuk");
        delete_file(f);
    }

    // --- 17) O-01b: OEM <= max ama UTF-8 > max -> kesilir ------------------
    // 4000 satir * "ğğğğ" = 24000 OEM bayt (<= 32768) ama 40000 UTF-8 bayt.
    {
        std::vector<std::string> lines(4000, "ğğğğ");
        std::string f = work + "\\utf8_sisme.txt";
        CHECKM(write_oem_lines(f, lines), "UTF-8 sisme dosyasi olusturulamadi");
        Res r = run_cmd(ctx, "type \"" + f + "\"", 60000);
        CHECKM(r.parsed && r.ok, "UTF-8 sisme testi basarisiz: err=%s", r.error.c_str());
        CHECKM(r.truncated, "UTF-8 sismesinde truncated=true bekleniyordu (%lu bayt)",
               (unsigned long)r.output.size());
        CHECKM(r.output.size() <= (size_t)32768 + 64,
               "UTF-8 cikti max_output_bytes'i asti: %lu bayt",
               (unsigned long)r.output.size());
        CHECK(valid_utf8(r.output));
        CHECKM(contains(r.output, "kesildi"), "kesme isareti yok (UTF-8 sisme)");
        delete_file(f);
    }

    // --- 17c) NU-02: isaret OEM ve UTF-8 baytlarini karistirmamali ---------
    // CP437/857'de kutu cizgisi 1 OEM bayt, UTF-8'de 3 bayttir. 1001 satirin
    // ham toplami 3003 bayt; max=1000'de 80 bas + 120 son satir (600 ham bayt)
    // tutulur, dolayisiyla tam 2403 ham bayt kesilir.
    {
        rasat::ToolContext c2 = ctx;
        c2.max_output_bytes = 1000;
        std::vector<std::string> lines(1001, "─");
        std::string f = work + "\\nu02_box.txt";
        CHECKM(write_oem_lines(f, lines), "NU-02 dosyasi olusturulamadi");
        Res r = run_cmd(c2, "type \"" + f + "\"", 30000);
        CHECKM(r.parsed && r.ok, "NU-02 komutu basarisiz: err=%s", r.error.c_str());
        CHECKM(r.truncated, "NU-02 ciktisi kesilmedi");
        CHECK(valid_utf8(r.output));
        unsigned long long cut = 0;
        CHECKM(output_cut_count(r.output, &cut), "NU-02 kesme sayisi okunamadi: [%s]",
               r.output.c_str());
        CHECKM(cut == 2403ULL, "NU-02 OEM/UTF-8 karma birimi: cut=%lu, beklenen=2403",
               (unsigned long)cut);
        delete_file(f);
    }

    // --- 18) U-05/O-05: cok kucuk max_output_bytes siniri ------------------
    {
        rasat::ToolContext c2 = ctx;
        c2.max_output_bytes = 3;
        Res r = run_cmd(c2, "echo abcdef");
        CHECKM(r.parsed && r.ok, "max=3 komutu basarisiz: err=%s", r.error.c_str());
        CHECKM(r.truncated, "max=3 icin truncated=true bekleniyordu");
        CHECKM(r.output.size() <= (size_t)3 + 64, "max=3 siniri asildi: %lu bayt",
               (unsigned long)r.output.size());
        CHECKM(contains(r.output, "kesildi"), "max=3 kesme isareti yok");
        CHECK(valid_utf8(r.output));
    }

    // --- 19) O-05: dev max_output_bytes 32-bit tasma yapmaz ----------------
    {
        rasat::ToolContext c2 = ctx;
        c2.max_output_bytes = 100000000;  // 100 MB: eski kodda 60% carpimi tasardi
        Res r = run_cmd(c2, "echo buyuk");
        CHECKM(r.parsed && r.ok, "dev max komutu basarisiz: err=%s", r.error.c_str());
        CHECK(!r.truncated);
        CHECKM(contains(r.output, "buyuk"), "dev max cikti yok: [%s]", r.output.c_str());
    }

    // --- 20) K-11: max_output_bytes=0 (sinirsiz) buyuk cikti ----------------
    {
        rasat::ToolContext c2 = ctx;
        c2.max_output_bytes = 0;
        std::vector<std::string> lines;
        lines.reserve(2000);
        for (int i = 1; i <= 2000; ++i)
            lines.push_back("x" + std::to_string(i));
        std::string f = work + "\\unlim_out.txt";
        CHECKM(write_oem_lines(f, lines), "sinirsiz cikti dosyasi olusturulamadi");
        Res r = run_cmd(c2, "type \"" + f + "\"", 60000);
        CHECKM(r.parsed && r.ok, "sinirsiz cikti komutu basarisiz: err=%s", r.error.c_str());
        CHECK(!r.truncated);
        CHECKM(r.output.size() > 8000, "sinirsiz cikti beklenenden kucuk: %lu bayt",
               (unsigned long)r.output.size());
        CHECKM(contains(r.output, "x1\r\n"), "sinirsiz ciktida x1 yok");
        CHECKM(contains(r.output, "x2000"), "sinirsiz ciktida x2000 yok");
        delete_file(f);
    }

    // --- 21) U-03: eszamanli proc_run cagrilari birbirine karismaz ---------
    {
        ConcArg a;
        a.cwd = work;
        a.tag = "esZamanliA";
        a.other = "esZamanliB";
        ConcArg b;
        b.cwd = work;
        b.tag = "esZamanliB";
        b.other = "esZamanliA";
        HANDLE t1 = CreateThread(NULL, 0, conc_thread, &a, 0, NULL);
        HANDLE t2 = CreateThread(NULL, 0, conc_thread, &b, 0, NULL);
        CHECKM(t1 != NULL && t2 != NULL, "eszamanli thread olusturulamadi");
        if (t1 != NULL) {
            WaitForSingleObject(t1, 60000);
            CloseHandle(t1);
        }
        if (t2 != NULL) {
            WaitForSingleObject(t2, 60000);
            CloseHandle(t2);
        }
        CHECKM(a.runs == 5 && b.runs == 5, "eszamanli kosu sayisi: a=%d b=%d", a.runs, b.runs);
        CHECKM(a.bad == 0, "eszamanli A kosularinda %d hata", a.bad);
        CHECKM(b.bad == 0, "eszamanli B kosularinda %d hata", b.bad);
    }

    // --- 22) K-09/NO-06: taskkill yolu ve uygulama-dizini hijacking'i ------
    // CreateProcessW yol verilmediginde once uygulama dizinini arar. Sahte exe'yi
    // oraya koymak System32/PATH arama sirasindan bagimsiz, eski kodu gercekten
    // yakalayan bir testtir. Isaretin disari tasmasin diye surec CWD'si work'e alinir.
    // Ayni uygulama dizinini paylasan paralel test kopyalari bu bolumu adli
    // mutex ile sirayla kosar (taskkill.exe tek ad).
    HANDLE ttk_mutex = CreateMutexW(NULL, FALSE, L"rasat_t_term_fake_taskkill_mutex");
    DWORD ttk_waited = ttk_mutex != NULL ? WaitForSingleObject(ttk_mutex, 120000) : WAIT_FAILED;
    {
        wchar_t self[2048];
        DWORD sn = GetModuleFileNameW(NULL, self, (DWORD)(sizeof self / sizeof self[0]));
        CHECKM(sn > 0 && sn < (DWORD)(sizeof self / sizeof self[0]),
               "kendi exe yolu alinamadi");
        std::wstring self_path = sn > 0 ? std::wstring(self, (size_t)sn) : std::wstring();
        size_t slash = self_path.find_last_of(L"\\/");
        std::wstring app_dir = slash == std::wstring::npos ? std::wstring()
                                                          : self_path.substr(0, slash);
        std::string fake = rasat::proc_utf8_from_wide(app_dir) + "\\taskkill.exe";
        std::wstring fake_w = rasat::proc_wide_from_utf8(fake);
        delete_file(fake);  // onceki testin build/ altindaki sahte kopyasi
        BOOL copied = sn > 0 && !app_dir.empty() && CopyFileW(self, fake_w.c_str(), FALSE);
        CHECKM(copied, "sahte taskkill uygulama dizinine kopyalanamadi (hata %lu)",
               (unsigned long)GetLastError());
        CHECKM(ttk_waited == WAIT_OBJECT_0 || ttk_waited == WAIT_ABANDONED,
               "taskkill bolumu mutex'i alinamadi");

        std::string mark_work = work + "\\fake_taskkill_ran.txt";
        std::string mark_cwd = absolute_dir("fake_taskkill_ran.txt");
        delete_file(mark_work);
        delete_file(mark_cwd);

        wchar_t old_cwd[2048];
        DWORD on = GetCurrentDirectoryW((DWORD)(sizeof old_cwd / sizeof old_cwd[0]), old_cwd);
        bool cwd_saved = on > 0 && on < (DWORD)(sizeof old_cwd / sizeof old_cwd[0]);
        bool cwd_changed = cwd_saved &&
            SetCurrentDirectoryW(rasat::proc_wide_from_utf8(work).c_str()) != 0;
        CHECKM(cwd_changed, "isaret icin surec CWD'si work'e alinamadi");

        Res r;
        if (copied && cwd_changed)
            r = run_cmd(ctx, g_ping_cmd + " -n 30 127.0.0.1", 900);
        CHECKM(r.parsed && r.ok && r.timed_out, "taskkill testi timeout uretmedi");
        CHECKM(wait_no_ping(ctx, 3000), "taskkill testi sonrasi ping yasiyor");
        Sleep(200);

        if (cwd_changed)
            SetCurrentDirectoryW(old_cwd);

        CHECKM(GetFileAttributesW(rasat::proc_wide_from_utf8(mark_work).c_str()) ==
                   INVALID_FILE_ATTRIBUTES,
               "uygulama dizinindeki taskkill.exe calistirildi (isaret: %s)", mark_work.c_str());
        CHECKM(GetFileAttributesW(rasat::proc_wide_from_utf8(mark_cwd).c_str()) ==
                   INVALID_FILE_ATTRIBUTES,
               "onceki surec CWD'sinde taskkill isareti olustu: %s", mark_cwd.c_str());
        delete_file(fake);
    }
    if (ttk_mutex != NULL) {
        if (ttk_waited == WAIT_OBJECT_0 || ttk_waited == WAIT_ABANDONED)
            ReleaseMutex(ttk_mutex);
        CloseHandle(ttk_mutex);
    }

#ifdef RASAT_PROC_TEST
    // --- 23) NK-05: Win2000'de limit bayragi yok; job yine kullanilmali ----
    {
        wait_no_ping(ctx);
        rasat::proc_test_reset();
        rasat::proc_test_fail_set_limit(true);
        rasat::ProcResult a = rasat::proc_run("echo win2000-job", ctx.cwd_utf8, 10000, NULL,
                                              4096);
        CHECKM(a.started && contains(a.output, "win2000-job"),
               "NK-05: SetInformationJobObject hatasinda komut calismadi: %s",
               a.error.c_str());
        CHECKM(a.warning.empty(), "NK-05: Win2000 job'u terk edildi: %s", a.warning.c_str());
        CHECKM(rasat::proc_test_create_calls() == 1,
               "NK-05: basit komut %u kez CreateProcessW denedi (1 bekleniyor)",
               rasat::proc_test_create_calls());
        CHECKM(rasat::proc_test_terminate_job_calls() >= 1,
               "NK-05: flag'siz job icin TerminateJobObject cagrilmadi");

        rasat::ProcResult b = rasat::proc_run(
            "cmd /c cmd /c " + g_ping_cmd + " -n 20 127.0.0.1", ctx.cwd_utf8, 1000, NULL, 4096);
        CHECKM(b.started && b.timed_out, "NK-05: flag'siz job timeout uretmedi");
        CHECKM(rasat::proc_test_terminate_job_calls() >= 2,
               "NK-05: timeout'ta job agaci sonlandirilmadi");
        rasat::proc_test_reset();
        CHECKM(wait_no_ping(ctx, 3000), "NK-05: timeout sonrasi ping yasiyor");
    }

    // --- 24) NO-05: ilk CreateProcessW hatasi uc kez denenmemeli -----------
    {
        rasat::proc_test_reset();
        rasat::proc_test_fail_create(true);
        rasat::ProcResult r = rasat::proc_run("echo denenmemeli", ctx.cwd_utf8, 5000, NULL,
                                              4096);
        CHECK(!r.started);
        CHECKM(rasat::proc_test_create_calls() == 1,
               "NO-05: kalici CreateProcessW hatasi %u kez denendi (1 bekleniyor)",
               rasat::proc_test_create_calls());
        rasat::proc_test_reset();
    }

    // --- 25) NO-05: her denemeye taze mutable komut tamponu verilmeli ------
    {
        rasat::proc_test_reset();
        rasat::proc_test_mutate_command_line(true);
        rasat::proc_test_fail_assign(1);  // ilk basarili sureci breakaway'e zorla
        rasat::ProcResult r = rasat::proc_run("echo taze-tampon", ctx.cwd_utf8, 10000, NULL,
                                              4096);
        CHECKM(r.started && contains(r.output, "taze-tampon"),
               "NO-05: CreateProcessW'nin bozdugu tampon yeniden kullanildi: %s",
               r.error.c_str());
        CHECKM(rasat::proc_test_create_calls() >= 2,
               "NO-05: test breakaway denemesine ulasmadi");
        rasat::proc_test_reset();
    }

    // --- 26) NK-05/NU-04: ic ice job reddi + tek snapshot Toolhelp BFS -----
    {
        wait_no_ping(ctx);
        rasat::proc_test_reset();
        rasat::proc_test_fail_assign(-1);  // Win8 oncesi ust job davranisi
        rasat::ProcResult r = rasat::proc_run(
            "cmd /c cmd /c " + g_ping_cmd + " -n 20 127.0.0.1", ctx.cwd_utf8, 1000, NULL, 4096);
        unsigned snapshots = rasat::proc_test_snapshot_calls();
        CHECKM(r.started && r.timed_out, "NK-05: AssignProcessToJobObject yedegi calismadi");
        CHECKM(!r.warning.empty(), "NK-05: jobsuz Toolhelp yedegi uyari vermedi");
        CHECKM(snapshots == 1, "NU-04: agac oldurme %u snapshot aldi (1 bekleniyor)",
               snapshots);
        rasat::proc_test_reset();
        CHECKM(wait_no_ping(ctx, 3000), "NK-05: Toolhelp yedegi ping'i birakti");
    }
#endif

#ifdef RASAT_TERMINAL_TEST
    // --- 27) NO-04: print sonrasi bad_alloc sizinti/ikinci ayirma yapmamali -
    {
        cJSON_Hooks hooks;
        hooks.malloc_fn = cjson_test_malloc;
        hooks.free_fn = cjson_test_free;
        cJSON_InitHooks(&hooks);
        LONG before = g_cjson_test_live;
        rasat::terminal_test_throw_after_print_once();
        std::string raw = rasat::tool_terminal("{\"command\":\" \"}", ctx);
        LONG after = g_cjson_test_live;
        cJSON_InitHooks(NULL);
        CHECKM(raw == "{\"ok\":false}",
               "NO-04: catch icinde heap ayiran uzun JSON dondu: %s", raw.c_str());
        CHECKM(after == before, "NO-04: bad_alloc sirasinda cJSON sizintisi: before=%ld after=%ld",
               (long)before, (long)after);
    }
#endif

#ifdef RASAT_PROC_TEST
    // --- 28) NK-06 / YO-02: warning ayrirken bad_alloc kilidi/sureci birakmamali
    // Kontrol oldurmeden ONCE yapilir; uzun suren zararsiz ping komutu kendi
    // kendine bitmedigi icin SpawnCleanup::TerminateProcess gercekten sinanir.
    {
        wait_no_ping(ctx);
        rasat::proc_test_reset();
        rasat::proc_test_fail_assign(-1);
        rasat::proc_test_throw_on_warning(true);
        rasat::ProcResult r = rasat::proc_run(g_ping_cmd + " -n 10 127.0.0.1", ctx.cwd_utf8, 5000,
                                              NULL, 4096);
        unsigned long leaked_pid = rasat::proc_test_last_pid();
        CHECKM(!r.started, "NK-06: enjekte bad_alloc disari sonuc yerine surec baslatti");
        CHECKM(leaked_pid != 0, "NK-06: enjekte surec PID'i kaydedilmedi");
        LockProbeArg probe;
        HANDLE th = CreateThread(NULL, 0, lock_probe_thread, &probe, 0, NULL);
        CHECKM(th != NULL, "NK-06: kilit probe thread'i acilamadi");
        DWORD wr = th != NULL ? WaitForSingleObject(th, 2000) : WAIT_FAILED;
        if (th != NULL)
            CloseHandle(th);
        CHECKM(wr == WAIT_OBJECT_0 && probe.free,
               "NK-06: bad_alloc sonrasi g_spawn_lock kilitli kaldi");
        // Kontrol temizlik oldurmesinden ONCE (YO-02: totoloji yok).
        HANDLE survived = leaked_pid != 0
                              ? OpenProcess(SYNCHRONIZE, FALSE, (DWORD)leaked_pid)
                              : NULL;
        bool alive = survived != NULL && WaitForSingleObject(survived, 0) == WAIT_TIMEOUT;
        if (survived != NULL)
            CloseHandle(survived);
        if (alive)
            kill_injected_pid(leaked_pid);  // mutant/eski kodun yetim agacini temizle
        CHECKM(!alive, "NK-06: bad_alloc sonrasi cmd yetim kaldi (pid=%lu)", leaked_pid);
        rasat::proc_test_reset();
    }
#endif

    // --- 29) YO-01: gecersiz UTF-8 cd/komut ham bayt sizdirmaz, acik hata ---
    {
        std::string raw_cd =
            rasat::tool_terminal(std::string("{\"command\":\"cd \xff\xfe\"}"), ctx);
        CHECKM(valid_utf8(raw_cd), "YO-01: cd gecersiz UTF-8 ham bayt JSON'a sizdi");
        Res r_cd = parse_res(raw_cd);
        CHECKM(r_cd.parsed && !r_cd.ok, "YO-01: bozuk UTF-8 cd ok:true dondu");
        CHECK(!r_cd.has_new_cwd);
        CHECKM(valid_utf8(r_cd.error) && contains(lower_copy(r_cd.error), "utf-8"),
               "YO-01: cd hatasi UTF-8 gecersiz veya acik degil: %s", r_cd.error.c_str());

        std::string raw_cdq =
            rasat::tool_terminal(std::string("{\"command\":\"cd \\\"\xff\xfe\\\"\"}"), ctx);
        CHECKM(valid_utf8(raw_cdq), "YO-01: tirnakli cd gecersiz UTF-8 ham bayt sizdi");
        Res r_cdq = parse_res(raw_cdq);
        CHECKM(r_cdq.parsed && !r_cdq.ok, "YO-01: tirnakli bozuk UTF-8 cd ok:true dondu");

        std::string raw_cmd =
            rasat::tool_terminal(std::string("{\"command\":\"echo \xff\xfe\"}"), ctx);
        CHECKM(valid_utf8(raw_cmd), "YO-01: komut gecersiz UTF-8 JSON'a sizdi");
        Res r_cmd = parse_res(raw_cmd);
        CHECKM(r_cmd.parsed && !r_cmd.ok, "YO-01: bozuk UTF-8 komut ok:true dondu");
        CHECKM(r_cmd.error == "komut gecerli UTF-8 degil",
               "YO-01: gecersiz UTF-8 komut hatasi yaniltici: [%s]", r_cmd.error.c_str());

        std::string raw_comp = rasat::tool_terminal(
            std::string("{\"command\":\"cd \xff\xfe && echo x\"}"), ctx);
        CHECKM(valid_utf8(raw_comp), "YO-01: bilesik bozuk UTF-8 komut JSON'a sizdi");
        Res r_comp = parse_res(raw_comp);
        CHECKM(r_comp.parsed && !r_comp.ok && r_comp.error == "komut gecerli UTF-8 degil",
               "YO-01: bilesik bozuk UTF-8 komut hatasi yanlis: [%s]", r_comp.error.c_str());

        // Gercek bos komut (dogrudan proc_run) hala "komut bos" donmeli.
        rasat::ProcResult r_empty = rasat::proc_run("", ctx.cwd_utf8, 5000, NULL, 4096);
        CHECKM(!r_empty.started && r_empty.error == "komut bos",
               "YO-01: gercek bos komut hatasi degisti: [%s]", r_empty.error.c_str());
    }

    // --- 30) YU-03 / NU-03: cd /d"yol" bosluksuz tirnakli hedef -------------
    {
        wchar_t win[1024];
        UINT wn = GetWindowsDirectoryW(win, (UINT)(sizeof win / sizeof win[0]));
        CHECKM(wn > 0 && wn < (UINT)(sizeof win / sizeof win[0]),
               "YU-03: GetWindowsDirectoryW basarisiz");
        std::string win_abs = rasat::proc_utf8_from_wide(std::wstring(win, (size_t)wn));

        Res r1 = run_cmd(ctx, "cd /d\"" + win_abs + "\"");
        CHECKM(r1.parsed && r1.ok && r1.has_new_cwd,
               "YU-03: cd /d\"<win>\" cozulmedi: err=%s", r1.error.c_str());
        CHECKM(same_path(r1.new_cwd, win_abs), "YU-03: cd /d\"<win>\" new_cwd=%s beklenen=%s",
               r1.new_cwd.c_str(), win_abs.c_str());

        std::string sub_sp = work + "\\bosluklu alt";
        make_dirs(sub_sp);
        Res r2 = run_cmd(ctx, "cd /D\"" + sub_sp + "\"");
        CHECKM(r2.parsed && r2.ok && r2.has_new_cwd,
               "YU-03: cd /D\"<bosluklu>\" cozulmedi: err=%s", r2.error.c_str());
        CHECKM(same_path(r2.new_cwd, sub_sp), "YU-03: cd /D\"<bosluklu>\" new_cwd=%s",
               r2.new_cwd.c_str());

        Res r3 = run_cmd(ctx, "cd/d\"" + sub_sp + "\"");
        CHECKM(r3.parsed && r3.ok && r3.has_new_cwd,
               "YU-03: cd/d\"<bosluklu>\" cozulmedi: err=%s", r3.error.c_str());
        CHECKM(same_path(r3.new_cwd, sub_sp), "YU-03: cd/d\"<bosluklu>\" new_cwd=%s",
               r3.new_cwd.c_str());

        // Yanlis pozitif kontrolu: "/dir_yok_rasat" /d oneki gibi kirpilmamali.
        Res r4 = run_cmd(ctx, "cd /dir_yok_rasat");
        CHECKM(r4.parsed && !r4.ok, "YU-03: olmayan /dir_yok_rasat ok:true dondu");
        CHECKM(contains(lower_copy(r4.error), "dir_yok_rasat"),
               "YU-03: /dir_yok_rasat yanlislikla /d gibi kirpildi: %s", r4.error.c_str());
    }

    // --- 31) YU-03(a): all_in_memory sinirinda kesme birimi tutarli/monoton -
    // max=1000: 333 satir (999 OEM bayt <= 1000, all_in_memory=true) vs
    // 334 satir (1002 OEM bayt > 1000, all_in_memory=false). Her ikisinde de
    // 80+120=200 satir (600 OEM bayt) tutulur -> cut 399 ve 402 (+3) olmali.
    {
        rasat::ToolContext c2 = ctx;
        c2.max_output_bytes = 1000;
        Res r333 = run_cmd(c2, "for /l %i in (1,1,333) do @echo ─", 30000);
        Res r334 = run_cmd(c2, "for /l %i in (1,1,334) do @echo ─", 30000);
        CHECKM(r333.parsed && r333.ok && r333.truncated, "YU-03(a): 333 satir kesilmedi");
        CHECKM(r334.parsed && r334.ok && r334.truncated, "YU-03(a): 334 satir kesilmedi");
        unsigned long long cut333 = 0, cut334 = 0;
        CHECKM(output_cut_count(r333.output, &cut333), "YU-03(a): 333 cut okunamadi");
        CHECKM(output_cut_count(r334.output, &cut334), "YU-03(a): 334 cut okunamadi");
        CHECKM(cut333 == 399ULL && cut334 == 402ULL && cut334 > cut333,
               "YU-03(a): all_in_memory sinirinda birim sicramasi: cut333=%lu cut334=%lu "
               "(beklenen 399 ve 402)",
               (unsigned long)cut333, (unsigned long)cut334);
    }

#ifdef RASAT_PROC_TEST
    // --- 32) YU-03(b): ResumeThread basarisizken warning dolmamali ----------
    {
        rasat::proc_test_reset();
        rasat::proc_test_fail_assign(-1);
        rasat::proc_test_fail_resume(true);
        rasat::ProcResult r = rasat::proc_run("echo resume-fail", ctx.cwd_utf8, 5000, NULL,
                                              4096);
        unsigned long pid = rasat::proc_test_last_pid();
        CHECKM(!r.started, "YU-03(b): ResumeThread hatasinda started=true dondu");
        CHECKM(!r.error.empty(), "YU-03(b): ResumeThread hatasinda error bos");
        CHECKM(r.warning.empty(),
               "YU-03(b): ResumeThread basarisizken warning dolmamali: [%s]",
               r.warning.c_str());
        HANDLE h = pid != 0 ? OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid) : NULL;
        bool alive = h != NULL && WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
        if (h != NULL)
            CloseHandle(h);
        if (alive)
            kill_injected_pid(pid);
        CHECKM(!alive, "YU-03(b): ResumeThread hatasinda askida surec temizlenmedi");
        rasat::proc_test_reset();
    }

    // --- 33) R6-O1 savunmasi: cmd.exe /d /v:off ile baslar -------------------
    // Kayit defterindeki DelayedExpansion/AutoRun ayarina ragmen !VAR! genislemez
    // ve AutoRun calismaz. Davranis kayit defteri degistirilmeden sinanamadigi icin
    // CreateProcessW'e giden satir + literal cikti dogrulanir.
    {
        rasat::proc_test_reset();
        rasat::ProcResult r = rasat::proc_run("echo [!OS!]", ctx.cwd_utf8, 10000, NULL, 4096);
        const std::wstring line = rasat::proc_test_last_command_line();
        CHECKM(line.find(L"\" /d /v:off /s /c \"") != std::wstring::npos,
               "R6-O1: cmd satirinda /d /v:off yok");
        CHECKM(r.started && contains(r.output, "[!OS!]"),
               "R6-O1: !OS! literal kalmadi: %s", r.output.c_str());
        rasat::proc_test_reset();
    }
#endif

    // Son kanit: testlerden kalan ping yok. count_proc artik proc_run/tasklist
    // kullanmadigi icin NK-06'nin eski kilit hatasindan da etkilenmez.
    CHECKM(wait_no_ping(ctx, 3000), "test sonrasi yetim ping sureci kaldi");
    int final_ping = count_proc(ctx, g_ping_exe.c_str());
    CHECKM(final_ping == 0, "test sonrasi yetim ping sureci kaldi");
    std::printf("Toolhelp son kontrol: %s=%d\n", g_ping_exe.c_str(), final_ping);

    std::printf("\n%d/%d PASS\n", g_checks - g_fail, g_checks);
    return g_fail == 0 ? 0 : 1;
}
