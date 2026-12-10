#include "fs_win32.h"
#include "core/i18n.h"

#include <windows.h>

#include "winenv.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <map>
#include <new>
#include <vector>

namespace rasat {

namespace {

const unsigned long long kMaxReadBytes = 64ull * 1024ull * 1024ull; // 64 MB ust sinir
const size_t kBinarySniffBytes = 8 * 1024;
const size_t kMaxRegistryKeys = 512;
const long long kMaxLineLimit = 100000000LL; // 100M satir; dongu/taşma siniri
LONG g_temp_seq = 0;                         // InterlockedIncrement sayaci

bool is_sep(wchar_t c) { return c == L'\\' || c == L'/'; }

bool is_ascii_alpha(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

// Mutlak surucu yolu (X:\...). fs_check_reparse / fs_check_reparse_between kapisi.
bool is_drive_path(const std::wstring &p) {
    return p.size() >= 3 && is_ascii_alpha(p[0]) && p[1] == L':' && is_sep(p[2]);
}

bool is_cancelled(volatile long *flag) {
    return flag != 0 && *flag != 0;
}

std::string error_text(const char *what, DWORD code); // tanim asagida

// R16-K01/O04: denetim cagrilari artik long_path_w ile AYNI normalizasyondan
// gecer (>= 248 karakterde \\?\ oneki, '/' -> '\', ardisik '\' daraltma).
// Boylece MAX_PATH ustundeki yollarda GetFileAttributesW "yol yok" deyip
// junction denetimini sessizce atlayamaz. 248+ yolda onek uretilemezse
// (goreli/cozulemeyen yol) normalizasyon basarisizdir: fail-closed.
bool probe_path_w(const std::wstring &path, std::wstring &probe, std::string &error) {
    if (path.empty()) {
        error = L("path is empty", "yol bos");
        return false;
    }
    if (path.find(L'\0') != std::wstring::npos) {
        error = L("path contains an embedded NUL", "yol gomulu NUL iceriyor");
        return false;
    }
    probe = long_path_w(path);
    if (probe.empty()) {
        error = L("path normalization failed", "yol normalizasyonu basarisiz");
        return false;
    }
    // long_path_w, 248+ girdiyi bilesen daraltmasiyla MAX_PATH altina indirdiyse
    // onek gerekmez (bu basarisizlik degildir). Onek yok ve normalize yol hala
    // 248+ ise normalizasyon yolu ele almamis demektir: fail-closed.
    if (probe.size() >= 248 && probe.compare(0, 4, L"\\\\?\\") != 0) {
        error = L("long-path normalization failed (\\\\?\\ prefix could not be produced)", "uzun yol normalizasyonu basarisiz (\\\\?\\ oneki uretilemedi)");
        return false;
    }
    return true;
}

// R16-K01: bir yol bileseninin ozniteligi. Donus false -> denetlenemedi
// (fail-closed). present=false yalnizca iki bagimsiz yoklama da "bulunamadi"
// dediginde doner; ERROR_INVALID_NAME / ERROR_FILENAME_EXCED_RANGE ve diger
// erisim hatalari hatadir (yok sayilmaz).
bool query_component_w(const std::wstring &path, DWORD &attr, bool &present, std::string &error) {
    attr = INVALID_FILE_ATTRIBUTES;
    present = false;
    std::wstring probe;
    if (!probe_path_w(path, probe, error))
        return false;
    attr = GetFileAttributesW(probe.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) {
        present = true;
        return true;
    }
    const DWORD e = GetLastError();
    if (e == ERROR_INVALID_NAME || e == ERROR_FILENAME_EXCED_RANGE) {
        error = error_text(L("invalid path name", "yol adi gecersiz"), e);
        return false;
    }
    if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) {
        error = error_text(L("path could not be checked", "yol denetlenemedi"), e);
        return false;
    }
    // "Yok" hukmu tek API'nin sozune dayanmaz: ayni normalize yol bir de
    // handle uzerinden yoklanir (FILE_FLAG_OPEN_REPARSE_POINT ile baglanti
    // nesnesinin kendisi acilir, hedefe gidilmez). Iki yoklama da bulunamadi
    // derse bilesen gercekten yoktur; baska hata fail-closed'dur.
    HANDLE h = CreateFileW(probe.c_str(), 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                           NULL);
    if (h != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(h, &info)) {
            error = error_text(L("path could not be checked", "yol denetlenemedi"), GetLastError());
            CloseHandle(h);
            return false;
        }
        CloseHandle(h);
        attr = info.dwFileAttributes;
        present = true;
        return true;
    }
    const DWORD e2 = GetLastError();
    if (e2 == ERROR_FILE_NOT_FOUND || e2 == ERROR_PATH_NOT_FOUND)
        return true; // iki bagimsiz yoklama: bilesen yok
    error = error_text(L("path could not be checked", "yol denetlenemedi"), e2);
    return false;
}

// Unicode buyuk harf (Türkçe i/İ, ı/I dahil). Win2000'de de bulunan kernel32
// LCMapStringW kullanilir; export listesi: tools/os_exports/{xp,w2k}/kernel32.txt.
// Proje karari CharUpperBuffW idi; o sembol user32'de oldugu ve tools/build.sh
// (izinsiz dosya) LIBS'e -luser32 eklemeyi gerektirdigi icin ayni davranisi
// veren kernel32 LCMapStringW secildi.
// Bazi yerel ayarlarda (örn. en-US) LCMapStringW 'ı' (U+0131) / 'İ' (U+0130)
// eslemesini yapmaz; kanonik anahtarin yerel ayardan bagimsiz olmasi icin
// dort i-varyanti 'I'ya katlanir. Ayni anahtara dusen farkli dosyalar dosya
// kimligi (volume serial + file index) karsilastirmasiyla ayrilir.
std::wstring wstr_upper(const std::wstring &s) {
    if (s.empty())
        return s;
    int n = LCMapStringW(LOCALE_SYSTEM_DEFAULT, LCMAP_UPPERCASE, s.c_str(), (int)s.size(), NULL, 0);
    if (n <= 0)
        return s;
    std::wstring out((size_t)n, L'\0');
    int m = LCMapStringW(LOCALE_SYSTEM_DEFAULT, LCMAP_UPPERCASE, s.c_str(), (int)s.size(), &out[0], n);
    if (m <= 0)
        return s;
    out.resize((size_t)m);
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == 0x0131 || out[i] == 0x0130 || out[i] == 0x0069) // ı, İ, i
            out[i] = L'I';
    }
    return out;
}

// Y-O9: cihaz adi karsilastirmasi yerel ayara bagli ve hata verebilen
// LCMapStringW'ye dayanmamali (hata -> kucuk harf -> fail-open). Cihaz adlari
// ASCII oldugu icin saf ASCII buyutme yeterli ve yerel ayardan bagimsizdir.
std::wstring ascii_upper(const std::wstring &s) {
    std::wstring out(s);
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] >= L'a' && out[i] <= L'z')
            out[i] = (wchar_t)(out[i] - L'a' + L'A');
    }
    return out;
}

std::string error_text(const char *what, DWORD code) {
    std::string s(what);
    s += " (Windows hata kodu ";
    char num[16];
    int n = 0;
    if (code == 0) {
        num[n++] = '0';
    } else {
        char rev[16];
        int r = 0;
        while (code > 0 && r < 15) {
            rev[r++] = (char)('0' + (code % 10));
            code /= 10;
        }
        while (r > 0)
            num[n++] = rev[--r];
    }
    num[n] = '\0';
    s += num;
    s += ")";
    return s;
}

void trim_spaces_and_dots(std::wstring &s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == L' ' || s[b] == L'.'))
        ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'.'))
        --e;
    s = s.substr(b, e - b);
}

// Windows cihaz adlari (uzantili ve bosluklu varyantlar dahil, buyuk/kucuk harf).
bool is_device_component(const std::wstring &comp) {
    static const wchar_t *names[] = {
        L"CON",    L"PRN",    L"AUX",   L"NUL",    L"CLOCK$", L"CONIN$", L"CONOUT$",
        L"COM0",   L"COM1",   L"COM2",  L"COM3",   L"COM4",   L"COM5",   L"COM6",
        L"COM7",   L"COM8",   L"COM9",  L"LPT0",   L"LPT1",   L"LPT2",   L"LPT3",
        L"LPT4",   L"LPT5",   L"LPT6",  L"LPT7",   L"LPT8",   L"LPT9"};
    std::wstring base = comp;
    trim_spaces_and_dots(base);
    size_t dot = base.find(L'.');
    if (dot != std::wstring::npos)
        base = base.substr(0, dot);
    trim_spaces_and_dots(base);
    base = ascii_upper(base);
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (base == names[i])
            return true;
    }
    // R6-U4: Win32 RtlIsDosDeviceName_U ust indisli COM/LPT (U+00B9/U+00B2/U+00B3)
    // adlarini da aygit sayar.
    if (base.size() == 4) {
        wchar_t d = base[3];
        if ((d == 0x00B9 || d == 0x00B2 || d == 0x00B3) &&
            (base.compare(0, 3, L"COM") == 0 || base.compare(0, 3, L"LPT") == 0))
            return true;
    }
    return false;
}

bool utf8_valid(const std::string &s) {
    size_t i = 0;
    const unsigned char *p = (const unsigned char *)s.data();
    size_t n = s.size();
    while (i < n) {
        unsigned char c = p[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        size_t extra;
        unsigned long cp;
        if ((c & 0xE0) == 0xC0) {
            extra = 1;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            extra = 2;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            extra = 3;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + extra >= n)
            return false;
        for (size_t k = 1; k <= extra; ++k) {
            unsigned char cc = p[i + k];
            if ((cc & 0xC0) != 0x80)
                return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        // Asiri uzun / aralik disi kod noktalari.
        if (extra == 1 && cp < 0x80)
            return false;
        if (extra == 2 && cp < 0x800)
            return false;
        if (extra == 3 && cp < 0x10000)
            return false;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += extra + 1;
    }
    return true;
}

bool has_nul(const std::string &s) {
    return s.find('\0') != std::string::npos;
}

std::string ansi_to_utf8(const std::string &s) {
    if (s.empty())
        return std::string();
    UINT cp = GetACP();
    int wn = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), NULL, 0);
    if (wn <= 0)
        return std::string();
    std::wstring w((size_t)wn, L'\0');
    MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), &w[0], wn);
    return fs_utf8_from_wide(w);
}

// Tek bir bilesenin guvenlik denetimi. ':' (ADS), bilesen sonunda nokta/bosluk
// ve cihaz adlari reddedilir.
bool check_component(const std::wstring &comp, std::string &error) {
    if (comp.empty() || comp == L"." || comp == L"..")
        return true;
    if (comp.find(L':') != std::wstring::npos) {
        error = L("':' is not allowed in the path (alternate data stream)", "yolda ':' karakteri kabul edilmez (alternatif veri akisi)");
        return false;
    }
    wchar_t last = comp[comp.size() - 1];
    if (last == L'.' || last == L' ') {
        error = "\"" + fs_utf8_from_wide(comp) + L("\" component cannot end with a dot/space", "\" bileseni nokta/bosluk ile bitemez");
        return false;
    }
    if (is_device_component(comp)) {
        error = "\"" + fs_utf8_from_wide(comp) + L("\" is a device name; it cannot be used as a file path", "\" bir cihaz adi; dosya yolu olarak kullanilamaz");
        return false;
    }
    return true;
}

// p[start..] bilesenlerini ve tum karakterleri denetler.
bool validate_components(const std::wstring &p, size_t start, std::string &error) {
    size_t i = start;
    while (i <= p.size()) {
        size_t j = i;
        while (j < p.size() && !is_sep(p[j]))
            ++j;
        if (!check_component(p.substr(i, j - i), error))
            return false;
        if (j >= p.size())
            break;
        i = j + 1;
    }
    for (size_t k = start; k < p.size(); ++k) {
        wchar_t c = p[k];
        if (c < 0x20 || c == L'<' || c == L'>' || c == L'"' || c == L'|' || c == L'?' ||
            c == L'*') {
            error = L("invalid character in path (control character or < > \" | ? *)", "yolda gecersiz karakter (kontrol karakteri ya da < > \" | ? *)");
            return false;
        }
    }
    return true;
}

// GetFullPathNameW sonucunun son denetimi ("C:\..." bicimi zorunlu).
bool validate_absolute(const std::wstring &p, std::string &error) {
    if (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\') {
        error = L("UNC and device-namespace paths (\\\\server, \\\\?\\, \\\\.\\) are not supported", "UNC ve aygit ad alani yollari (\\\\server, \\\\?\\, \\\\.\\) desteklenmiyor");
        return false;
    }
    if (p.size() < 3 || !is_ascii_alpha(p[0]) || p[1] != L':' || p[2] != L'\\') {
        error = L("path is not an absolute path starting with a drive letter", "yol surucu harfi ile baslayan mutlak yol degil");
        return false;
    }
    if (p.size() > MAX_PATH - 1) {
        error = L("path too long (MAX_PATH limit)", "yol cok uzun (MAX_PATH siniri)");
        return false;
    }
    return validate_components(p, 3, error);
}

bool current_dir(std::wstring &out, std::string &error) {
    DWORD need = GetCurrentDirectoryW(0, NULL);
    if (need == 0) {
        error = error_text(L("working folder could not be read", "calisma klasoru okunamadi"), GetLastError());
        return false;
    }
    std::wstring cwd((size_t)need, L'\0');
    DWORD got = GetCurrentDirectoryW(need, &cwd[0]);
    if (got == 0 || got >= need) {
        error = error_text(L("working folder could not be read", "calisma klasoru okunamadi"), GetLastError());
        return false;
    }
    cwd.resize(got);
    out.swap(cwd);
    return true;
}

bool full_path(const std::wstring &in, std::wstring &out, std::string &error) {
    DWORD need = GetFullPathNameW(in.c_str(), 0, NULL, NULL);
    if (need == 0) {
        error = error_text(L("path could not be resolved", "yol cozulemedi"), GetLastError());
        return false;
    }
    std::wstring norm((size_t)need, L'\0');
    DWORD got = GetFullPathNameW(in.c_str(), need, &norm[0], NULL);
    if (got == 0 || got >= need) {
        error = error_text(L("path could not be resolved", "yol cozulemedi"), GetLastError());
        return false;
    }
    norm.resize(got);
    out.swap(norm);
    return true;
}

// K5: ham baytlari okurken kimlik (boyut/mtime/hash/volume+index) cikarir.
// 64 MB siniri okuma dongusunde de gecerlidir (buyuyen dosya).
bool read_bytes_with_stamp(const std::wstring &path, std::string &out, FsFileStamp &stamp,
                           std::string &error, volatile long *cancel) {
    out.clear();
    stamp = FsFileStamp();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        error = error_text(L("file could not be opened", "dosya acilamadi"), GetLastError());
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(h, &info)) {
        error = error_text(L("file information could not be read", "dosya bilgisi okunamadi"), GetLastError());
        CloseHandle(h);
        return false;
    }
    unsigned long long size = ((unsigned long long)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    if (size > kMaxReadBytes) {
        error = L("file too large (over 64 MB)", "dosya cok buyuk (64 MB ustu)");
        CloseHandle(h);
        return false;
    }
    if (size > 0)
        out.reserve((size_t)size);
    unsigned long h32 = 2166136261u;
    unsigned long long total = 0;
    char buf[8192];
    for (;;) {
        if (is_cancelled(cancel)) {
            error = L("operation cancelled", "islem iptal edildi");
            CloseHandle(h);
            out.clear();
            return false;
        }
        DWORD got = 0;
        if (!ReadFile(h, buf, (DWORD)sizeof buf, &got, NULL)) {
            error = error_text(L("file could not be read", "dosya okunamadi"), GetLastError());
            CloseHandle(h);
            out.clear();
            return false;
        }
        if (got == 0)
            break;
        total += got;
        if (total > kMaxReadBytes) {
            error = L("file exceeded the 64 MB limit (growing file)", "dosya 64 MB sinirini asti (buyumekte olan dosya)");
            CloseHandle(h);
            out.clear();
            return false;
        }
        out.append(buf, got);
        for (DWORD i = 0; i < got; ++i) {
            h32 ^= (unsigned char)buf[i];
            h32 *= 16777619u;
        }
    }
    CloseHandle(h);
    stamp.size = total;
    stamp.mtime = ((unsigned long long)info.ftLastWriteTime.dwHighDateTime << 32) |
                  info.ftLastWriteTime.dwLowDateTime;
    stamp.hash = (unsigned long long)h32;
    stamp.volume_serial = info.dwVolumeSerialNumber;
    stamp.file_index = ((unsigned long long)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    stamp.valid = true;
    return true;
}

void ensure_dirs(const std::wstring &dir) {
    if (dir.empty())
        return;
    size_t start = 0;
    if (dir.size() >= 2 && dir[1] == L':')
        start = 2; // "C:" sonrasi
    else if (dir.size() >= 2 && is_sep(dir[0]) && is_sep(dir[1])) {
        // \\server\share : paylasimdan sonra basla
        size_t i = 2;
        int slashes = 0;
        while (i < dir.size()) {
            if (is_sep(dir[i])) {
                ++slashes;
                if (slashes == 2)
                    break;
            }
            ++i;
        }
        start = i;
    }
    for (size_t i = start; i <= dir.size(); ++i) {
        if (i == dir.size() || is_sep(dir[i])) {
            if (i > start) {
                std::wstring sub = dir.substr(0, i);
                if (!CreateDirectoryW(sub.c_str(), NULL)) {
                    DWORD e = GetLastError();
                    if (e != ERROR_ALREADY_EXISTS && e != ERROR_FILE_EXISTS) {
                        DWORD attr = GetFileAttributesW(sub.c_str());
                        if (attr == INVALID_FILE_ATTRIBUTES)
                            return; // en iyi caba; yazma hatasi ust katmanda gorunur
                    }
                }
            }
        }
    }
}

// O6/Y-U4: gecici dosya ana klasorde KISA adla; ad + ayrac yolu MAX_PATH
// sinirinda denetlenir. Uzun ondalik ad (".rs_<pid>_<tick>_<seq>.tmp" ~26 bayt)
// uzun klasor yollarini gereksiz daraltiyordu; kisa hex bicimi kullanilir
// (".r<pid^tick>_<seq>.tmp" <= 19 bayt, seq 16 bit ile sinirli).
std::string make_temp_suffix() {
    unsigned long seq = ((unsigned long)InterlockedIncrement(&g_temp_seq)) & 0xFFFFu;
    unsigned long mix = (unsigned long)GetCurrentProcessId() ^ (unsigned long)GetTickCount();
    char buf[32];
    int n = snprintf(buf, sizeof buf, ".r%lx_%04lx.tmp", mix, seq);
    if (n <= 0 || (size_t)n >= sizeof buf)
        return std::string(".rt.tmp");
    return std::string(buf);
}

struct SortEntry {
    FsDirEntry e;
    std::wstring key;
};

bool dir_entry_less(const SortEntry &a, const SortEntry &b) {
    bool ad = (a.e.type == "dir");
    bool bd = (b.e.type == "dir");
    if (ad != bd)
        return ad; // klasorler once
    int cmp = CompareStringW(LOCALE_SYSTEM_DEFAULT, NORM_IGNORECASE | SORT_STRINGSORT,
                             a.key.c_str(), (int)a.key.size(), b.key.c_str(), (int)b.key.size());
    if (cmp == CSTR_LESS_THAN)
        return true;
    if (cmp == CSTR_GREATER_THAN)
        return false;
    return a.e.name < b.e.name; // deterministik esitlik
}

} // namespace

std::string fs_utf8_from_wide(const std::wstring &w) {
    if (w.empty())
        return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
    if (n <= 0)
        return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], n, NULL, NULL);
    return out;
}

std::wstring fs_wide_from_utf8(const std::string &u) {
    if (u.empty())
        return std::wstring();
    // R6-U1: gecersiz UTF-8 sessizce U+FFFD uretmemeli (sozlesme: bos string).
    if (!utf8_valid(u))
        return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), NULL, 0);
    if (n <= 0)
        return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), &out[0], n);
    return out;
}

bool fs_resolve_path(const std::string &cwd_utf8, const std::string &user_path_utf8,
                     std::wstring &abs_out, std::string &error) {
    abs_out.clear();
    if (user_path_utf8.empty()) {
        error = L("path cannot be empty", "yol bos olamaz");
        return false;
    }
    if (user_path_utf8.find('\0') != std::string::npos) {
        error = L("path contains a NUL character", "yolda NUL karakteri var");
        return false;
    }
    // O7: gecersiz UTF-8 sessizce U+FFFD'ye donusmesin.
    if (!utf8_valid(user_path_utf8)) {
        error = L("path is not valid UTF-8", "yol gecerli UTF-8 degil");
        return false;
    }
    std::wstring in = fs_wide_from_utf8(user_path_utf8);
    if (in.empty()) {
        error = L("path is not valid UTF-8", "yol gecerli UTF-8 degil");
        return false;
    }
    // K4: ayraclar once tek bicime getirilir, sonra tek noktadan denetlenir.
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == L'/')
            in[i] = L'\\';
    }

    size_t start = 0;
    bool have_drive = false;
    bool root_relative = false;
    if (in.size() >= 2 && in[1] == L':') {
        if (!is_ascii_alpha(in[0])) {
            error = L("':' is not allowed in the path (alternate data stream)", "yolda ':' karakteri kabul edilmez (alternatif veri akisi)");
            return false;
        }
        if (in.size() < 3 || in[2] != L'\\') {
            error = L("drive-relative paths (C:foo) are not supported", "surucu-goreli yollar (C:foo) desteklenmiyor");
            return false;
        }
        have_drive = true;
        start = 3;
    } else if (in[0] == L'\\') {
        if (in.size() >= 2 && in[1] == L'\\') {
            error = L("UNC and device-namespace paths (\\\\server, \\\\?\\, \\\\.\\) are not supported", "UNC ve aygit ad alani yollari (\\\\server, \\\\?\\, \\\\.\\) desteklenmiyor");
            return false;
        }
        root_relative = true;
        start = 1;
    }
    if (!validate_components(in, start, error))
        return false;
    if (in.size() > MAX_PATH - 1) {
        error = L("path too long (MAX_PATH limit)", "yol cok uzun (MAX_PATH siniri)");
        return false;
    }

    std::wstring full;
    if (have_drive) {
        full = in;
    } else {
        if (has_nul(cwd_utf8)) {
            error = L("working folder contains a NUL character", "calisma klasorunde NUL karakteri var");
            return false;
        }
        std::wstring base = fs_wide_from_utf8(cwd_utf8);
        if (base.empty() && !cwd_utf8.empty()) {
            error = L("working folder is not valid UTF-8", "calisma klasoru gecerli UTF-8 degil");
            return false;
        }
        if (base.empty() && !current_dir(base, error))
            return false;
        if (!base.empty() && !(base.size() >= 2 && is_ascii_alpha(base[0]) && base[1] == L':'))
            if (!full_path(base, base, error))
                return false;
        if (root_relative) {
            // Tek "\" ile baslayan yol cwd'nin surucu kokune cozulur (O5).
            if (base.size() < 2 || base[1] != L':') {
                error = L("no drive letter found for the root-relative path", "kok-goreli yol icin surucu harfi bulunamadi");
                return false;
            }
            full = base.substr(0, 2) + in;
        } else {
            if (!base.empty() && !is_sep(base[base.size() - 1]))
                base += L'\\';
            full = base + in;
        }
    }

    std::wstring norm;
    if (!full_path(full, norm, error))
        return false;
    // K4: GetFullPathNameW ciktisi da (aygit adi, ':', nokta/bosluk) denetlenir.
    if (!validate_absolute(norm, error))
        return false;
    abs_out.swap(norm);
    return true;
}

bool fs_resolve_home(const std::string &explicit_home, std::string &home_out,
                     std::string &error) {
    home_out.clear();
    error.clear();

    // Yalniz bosluk/sekme kirpilir; quotes ve diger karakterler yola aittir ve
    // asagidaki denetimden gecer (yol adinda gecersizse fail-closed reddedilir).
    std::string chosen = explicit_home;
    size_t b = 0;
    size_t e = chosen.size();
    while (b < e && (chosen[b] == ' ' || chosen[b] == '\t'))
        ++b;
    while (e > b && (chosen[e - 1] == ' ' || chosen[e - 1] == '\t'))
        --e;
    chosen = chosen.substr(b, e - b);

    if (chosen.empty()) {
        // RASAT_HOME: bos ya da tanimsiz = ayarlanmamis.
        DWORD need = GetEnvironmentVariableW(L"RASAT_HOME", NULL, 0);
        if (need > 0) {
            std::vector<wchar_t> env((size_t)need, L'\0');
            DWORD got = GetEnvironmentVariableW(L"RASAT_HOME", &env[0], need);
            if (got == 0 || got >= need) {
                error = L("RASAT_HOME could not be read", "RASAT_HOME okunamadi");
                return false;
            }
            const std::string raw = fs_utf8_from_wide(std::wstring(&env[0], (size_t)got));
            if (raw.empty()) {
                error = L("RASAT_HOME could not be converted to valid UTF-8", "RASAT_HOME gecerli UTF-8'e cevrilemedi");
                return false;
            }
            chosen = raw;
            b = 0;
            e = chosen.size();
            while (b < e && (chosen[b] == ' ' || chosen[b] == '\t'))
                ++b;
            while (e > b && (chosen[e - 1] == ' ' || chosen[e - 1] == '\t'))
                --e;
            chosen = chosen.substr(b, e - b);
        }
    }

    if (chosen.empty()) {
        // R27-U9: exe-yani varsayilan da ayni dogrulamadan gecer (UNC exe klasoru
        // sessizce ev sayilmaz).
        chosen = exe_dir();
        if (chosen.empty()) {
            error = L("home folder could not be determined (exe path could not be obtained)", "ev klasoru belirlenemedi (exe yolu alinamadi)");
            return false;
        }
    }
    return fs_validate_home_candidate(chosen, home_out, error);
}

bool fs_validate_home_candidate(const std::string &candidate_utf8, std::string &home_out,
                                std::string &error) {
    home_out.clear();
    error.clear();
    std::string chosen = candidate_utf8;
    size_t b = 0;
    size_t e = chosen.size();
    while (b < e && (chosen[b] == ' ' || chosen[b] == '\t'))
        ++b;
    while (e > b && (chosen[e - 1] == ' ' || chosen[e - 1] == '\t'))
        --e;
    chosen = chosen.substr(b, e - b);
    if (chosen.empty()) {
        error = L("home folder could not be determined", "ev klasoru belirlenemedi");
        return false;
    }
    // R27-U9: belgeli "UNC reddedilir" kurali her kaynak icin gecerli (exe-yani dahil).
    if (chosen.size() >= 2 && (chosen[0] == '\\' || chosen[0] == '/') &&
        (chosen[1] == '\\' || chosen[1] == '/')) {
        error = L("home folder must not be a UNC/network share or device-namespace path (\\\\server\\share, \\\\?\\, \\\\.\\) is rejected; copy Rasat to a local drive or pass --home with a local path",
                  "ev klasoru UNC/ag paylasimi ya da aygit ad alani yolu olamaz (\\\\server\\pay, \\\\?\\, \\\\.\\) reddedilir; Rasat'i yerel surucuye kopyalayin ya da --home ile yerel yol verin");
        return false;
    }
    // Mutlak surucu yolu on kosulu (RASAT_HOME/--home cwd'ye gore cozulmez):
    // aksi halde goreli bir deger calisma klasorune bagli olarak durum dosyalarini
    // baska yere tasirdi.
    if (!(chosen.size() >= 3 && ((chosen[0] >= 'A' && chosen[0] <= 'Z') ||
                                 (chosen[0] >= 'a' && chosen[0] <= 'z')) &&
          chosen[1] == ':' && (chosen[2] == '\\' || chosen[2] == '/'))) {
        error = L("home folder must be an absolute local drive path (example: C:\\rasat-ev)", "ev klasoru mutlak yerel surucu yolu olmali (ornek: C:\\rasat-ev)");
        return false;
    }

    std::wstring abs;
    std::string rerr;
    if (!fs_resolve_path(std::string(), chosen, abs, rerr)) {
        error = L("home folder could not be resolved: ", "ev klasoru cozumlenemedi: ") + rerr;
        return false;
    }
    home_out = fs_utf8_from_wide(abs);
    if (home_out.empty()) {
        error = L("home folder path could not be converted to UTF-8", "ev klasoru yolu UTF-8'e cevrilemedi");
        return false;
    }
    while (home_out.size() > 3 &&
           (home_out[home_out.size() - 1] == '\\' || home_out[home_out.size() - 1] == '/'))
        home_out.erase(home_out.size() - 1);
    return true;
}

// Var olan yolun 8.3 bilesenlerini uzun ada acar; yol yoksa ya da cagri
// basarisizsa false.
static bool long_path_of(const std::wstring &path, std::wstring &out) {
    DWORD need = GetLongPathNameW(path.c_str(), NULL, 0);
    if (need == 0)
        return false;
    std::wstring lng((size_t)need, L'\0');
    DWORD got = GetLongPathNameW(path.c_str(), &lng[0], need);
    // Y-O9: got == need basarisiz cagridir (1 karakter yetersiz); doldurulmamis
    // tampon gecerli yol sanilmamali.
    if (got == 0 || got >= need)
        return false;
    lng.resize(got);
    out.swap(lng);
    return true;
}

bool fs_canonical_path(const std::wstring &abs_path, std::wstring &canonical, std::string &error) {
    canonical.clear();
    if (abs_path.empty()) {
        error = L("path cannot be empty", "yol bos olamaz");
        return false;
    }
    std::wstring full;
    if (!full_path(abs_path, full, error))
        return false;
    // 8.3 adlari uzun ada ac. Yol henuz yoksa (yeni dosya) GetLongPathNameW basarisiz
    // olur; o zaman var olan en uzun ust klasor acilir ve kalan kisim eklenir. Aksi
    // halde XP/2000'de %TEMP% (C:\DOCUME~1\...) gibi kisa adli ust klasorde dosya
    // olusmadan once ve sonra farkli anahtar uretilir (once-oku kaydi eslesmez).
    std::wstring lng;
    if (long_path_of(full, lng)) {
        full.swap(lng);
    } else {
        size_t cut = full.size();
        while (cut > 3) {
            const size_t sep = full.find_last_of(L'\\', cut - 1);
            if (sep == std::wstring::npos || sep < 2)
                break;
            const std::wstring prefix = full.substr(0, sep == 2 ? 3 : sep);
            if (long_path_of(prefix, lng)) {
                if (!lng.empty() && lng[lng.size() - 1] == L'\\')
                    lng.resize(lng.size() - 1);
                full = lng + full.substr(sep);
                break;
            }
            cut = sep;
        }
    }
    canonical = wstr_upper(full);
    if (canonical.empty()) {
        error = L("path could not be canonicalized", "yol kanoniklestirilemedi");
        return false;
    }
    return true;
}

bool fs_path_exists(const std::wstring &abs_path, bool &exists, bool &is_dir, std::string &error) {
    exists = false;
    is_dir = false;
    // R16-O01: 260+ karakterlik mesru ev klasorunde GetFileAttributesW ham yol
    // ile ERROR_PATH_NOT_FOUND donuyordu; uzun yol normalizasyonu (long_path_w)
    // ve iki adimli yoklama burada da gecerlidir.
    DWORD attr = INVALID_FILE_ATTRIBUTES;
    bool present = false;
    if (!query_component_w(abs_path, attr, present, error))
        return false;
    exists = present;
    if (present)
        is_dir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    return true;
}

bool fs_query_component(const std::wstring &abs_path, unsigned long &attr, bool &present,
                        std::string &error) {
    // R17-U01: session_file gibi ikinci bir cagiran da ayni politikayi kullansin:
    // uzun yol normalizasyonu + ERROR_INVALID_NAME/ERROR_FILENAME_EXCED_RANGE
    // fail-closed + "yok" hukmu iki bagimsiz yoklamayla.
    DWORD a = INVALID_FILE_ATTRIBUTES;
    present = false;
    attr = 0;
    if (!query_component_w(abs_path, a, present, error))
        return false;
    attr = present ? (unsigned long)a : 0;
    return true;
}

bool fs_check_reparse(const std::wstring &abs_path, FsPathFlags &flags, std::string &error) {
    flags = FsPathFlags();
    // R6-O5: X:\ biciminde olmayan yollarda (\\?\, UNC, goreli, C:foo) fail-closed.
    if (abs_path.size() < 3 || !is_ascii_alpha(abs_path[0]) || abs_path[1] != L':' ||
        !is_sep(abs_path[2])) {
        error = L("reparse check requires an absolute drive path (X:\\...)", "reparse denetimi icin mutlak surucu yolu (X:\\...) gerekli");
        return false;
    }
    size_t i = 2;
    while (i < abs_path.size()) {
        if (is_sep(abs_path[i])) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < abs_path.size() && !is_sep(abs_path[j]))
            ++j;
        bool last = (j >= abs_path.size());
        std::wstring prefix = abs_path.substr(0, j);
        DWORD attr = INVALID_FILE_ATTRIBUTES;
        bool present = false;
        if (!query_component_w(prefix, attr, present, error))
            return false; // R16-K01: denetlenemeyen bilesen fail-closed
        if (!present)
            return true; // bilesen (henuz) yok
        if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
            if (last)
                flags.target_reparse = true;
            else
                flags.ancestor_reparse = true;
        }
        i = j;
    }
    return true;
}

namespace {

// R17-O03: '.' / '..' bileseni tasiyan yol sozcuksel olarak gecirilmez (fail-closed).
// Win32 bilesen sonundaki nokta/boslugu kirptigi icin ".. " ve "..." gibi bicimler de
// yakalanir; surucu oneki ("C:") bilesen sayilmaz.
bool dot_component_w(const std::wstring &path, std::wstring &bad) {
    size_t i = 2;
    while (i <= path.size()) {
        size_t j = path.find_first_of(L"\\/", i);
        if (j == std::wstring::npos)
            j = path.size();
        const std::wstring comp = path.substr(i, j - i);
        std::wstring trimmed = comp;
        while (!trimmed.empty() && (trimmed[trimmed.size() - 1] == L' ' ||
                                    trimmed[trimmed.size() - 1] == L'.'))
            trimmed.erase(trimmed.size() - 1);
        if (trimmed == L"." || trimmed == L".." || (trimmed.empty() && !comp.empty())) {
            bad = comp;
            return true;
        }
        if (j == path.size())
            break;
        i = j + 1;
    }
    return false;
}

} // namespace

bool fs_check_reparse_between(const std::wstring &base_dir, const std::wstring &target,
                              bool &reparse, std::string &error) {
    reparse = false;
    // R6-O5 ile ayni kapi: iki yol da mutlak surucu yolu olmali (fail-closed).
    if (!is_drive_path(base_dir) || !is_drive_path(target)) {
        error = L("reparse check requires an absolute drive path (X:\\...)", "reparse denetimi icin mutlak surucu yolu (X:\\...) gerekli");
        return false;
    }
    // R17-O03: '.'/'..' bilesenli yol sozcuksel onek kontrolunden gecirilmez;
    // taban/hedef sinirini ".." ile asmak fail-closed reddedilir.
    std::wstring bad;
    if (dot_component_w(base_dir, bad) || dot_component_w(target, bad)) {
        error = L("path contains a '.'/'..' component (", "yol '.'/'..' bileseni iceriyor (") + fs_utf8_from_wide(bad) +
                "): fail-closed reddedildi";
        return false;
    }
    // Sondaki ayiricilar atilir; karsilastirma bilesen sinirinda yapilir.
    std::wstring base = base_dir;
    while (base.size() > 3 && is_sep(base[base.size() - 1]))
        base.resize(base.size() - 1);
    std::wstring tgt = target;
    while (tgt.size() > 3 && is_sep(tgt[tgt.size() - 1]))
        tgt.resize(tgt.size() - 1);

    const std::wstring b = wstr_upper(base);
    const std::wstring t = wstr_upper(tgt);
    // R17-O03: taban surucu koku ("C:\", ayirici ile biter) ise altindaki her hedef
    // kabul edilir; ayirici ile bitmeyen tabanda bilesen siniri zorunludur.
    if (t.size() < b.size() || t.compare(0, b.size(), b) != 0 ||
        (t.size() > b.size() && !is_sep(b[b.size() - 1]) && !is_sep(t[b.size()]))) {
        error = L("target path is not under the base folder", "hedef yol taban klasorun altinda degil");
        return false;
    }

    // Yalniz base_dir ve altindaki bilesenler denetlenir: ust klasorlerdeki
    // mesru reparse noktalari (profil junction'i, mount point) yanlis pozitif
    // uretmez. base_dir'in KENDISI de araliga dahildir.
    size_t i = 2;
    while (i < tgt.size()) {
        if (is_sep(tgt[i])) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < tgt.size() && !is_sep(tgt[j]))
            ++j;
        if (j >= base.size()) {
            const std::wstring prefix = tgt.substr(0, j);
            DWORD attr = INVALID_FILE_ATTRIBUTES;
            bool present = false;
            if (!query_component_w(prefix, attr, present, error))
                return false; // R16-K01: denetlenemeyen bilesen fail-closed
            if (!present)
                return true; // bilesen (henuz) yok: altinda baska bir sey olamaz
            if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
                reparse = true;
                return true;
            }
        }
        i = j;
    }
    return true;
}

bool fs_decode_text(const std::string &raw, std::string &utf8, FsEncoding &enc, std::string &error) {
    utf8.clear();
    const unsigned char *p = (const unsigned char *)raw.data();
    size_t n = raw.size();

    // K5: UTF-32 BOM'lari UTF-16 LE'den once reddedilir.
    if (n >= 4 && p[0] == 0xFF && p[1] == 0xFE && p[2] == 0x00 && p[3] == 0x00) {
        error = L("UTF-32 LE files are not supported", "UTF-32 LE dosyalar desteklenmiyor");
        return false;
    }
    if (n >= 4 && p[0] == 0x00 && p[1] == 0x00 && p[2] == 0xFE && p[3] == 0xFF) {
        error = L("UTF-32 BE files are not supported", "UTF-32 BE dosyalar desteklenmiyor");
        return false;
    }

    std::string text;
    FsEncoding e = FS_ENC_UTF8;
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) {
        // BOM dali da ikili denetimden gecer (K5).
        std::string body = raw.substr(3);
        if (has_nul(body)) {
            error = L("binary file (NUL byte after UTF-8 BOM)", "ikili dosya (UTF-8 BOM sonrasi NUL bayti)");
            return false;
        }
        if (utf8_valid(body)) {
            text.swap(body);
            e = FS_ENC_UTF8;
        } else {
            // Y-U3: gecersiz UTF-8 -> ANSI yedek yolu TUM ham baytlari cozer;
            // aksi halde BOM'un 3 bayti (CP1254'te "ï»¿") sessizce kaybolurdu.
            text = ansi_to_utf8(raw);
            if (text.empty() && !raw.empty()) {
                error = L("text could not be converted (ACP)", "metin donusturulemedi (ACP)");
                return false;
            }
            e = FS_ENC_ANSI;
        }
    } else if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) {
        if (((n - 2) % 2) != 0) {
            error = L("corrupt UTF-16 LE file (odd trailing byte)", "UTF-16 LE dosya bozuk (tek bayt kaldi)");
            return false;
        }
        std::wstring w;
        w.reserve((n - 2) / 2);
        for (size_t i = 2; i + 1 < n; i += 2) {
            wchar_t c = (wchar_t)((unsigned)p[i] | ((unsigned)p[i + 1] << 8));
            w.push_back(c);
        }
        // UTF-16'da ikili denetim kod birimi duzeyinde: NUL kod birimi (U+0000).
        for (size_t i = 0; i < w.size(); ++i) {
            if (w[i] == L'\0') {
                error = L("binary file (UTF-16 NUL code unit)", "ikili dosya (UTF-16 NUL kod birimi)");
                return false;
            }
        }
        text = fs_utf8_from_wide(w);
        if (text.empty() && !w.empty()) {
            error = L("UTF-16 text could not be converted", "UTF-16 metin donusturulemedi");
            return false;
        }
        e = FS_ENC_UTF16LE;
    } else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
        error = L("UTF-16 BE files are not supported", "UTF-16 BE dosyalar desteklenmiyor");
        return false;
    } else {
        size_t sniff = n < kBinarySniffBytes ? n : kBinarySniffBytes;
        for (size_t i = 0; i < sniff; ++i) {
            if (p[i] == 0x00) {
                error = L("binary file (NUL byte in the first 8 KB)", "ikili dosya (ilk 8 KB'ta NUL bayti)");
                return false;
            }
        }
        if (utf8_valid(raw)) {
            text = raw;
            e = FS_ENC_UTF8;
        } else {
            text = ansi_to_utf8(raw);
            if (text.empty() && !raw.empty()) {
                error = L("text could not be converted (ACP)", "metin donusturulemedi (ACP)");
                return false;
            }
            e = FS_ENC_ANSI;
        }
    }
    // K5: cozulmus metnin herhangi bir yerinde NUL varsa ikili dosyadir;
    // cJSON C-string sinirinda sessiz veri kaybi olmaz.
    if (has_nul(text)) {
        error = L("binary file (NUL byte in text)", "ikili dosya (metinde NUL bayti)");
        return false;
    }
    utf8.swap(text);
    enc = e;
    return true;
}

void fs_format_slice(const std::string &text, long long offset, long long limit, size_t max_bytes,
                     FsReadText &out) {
    out = FsReadText();
    if (offset < 1)
        offset = 1;
    if (limit <= 0)
        limit = 2000;
    if (limit > kMaxLineLimit)
        limit = kMaxLineLimit;

    long long total = 0;
    size_t pos = 0;
    long long idx = 0;
    bool budget_stop = false;
    std::string content;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        size_t end = (nl == std::string::npos) ? text.size() : nl;
        size_t lend = end;
        if (lend > pos && text[lend - 1] == '\r')
            --lend;
        ++idx;
        ++total;
        if (!budget_stop && idx >= offset && (idx - offset) < limit) {
            char num[24];
            int nn = 0;
            long long v = idx;
            char rev[24];
            int r = 0;
            if (v == 0)
                rev[r++] = '0';
            while (v > 0 && r < 23) {
                rev[r++] = (char)('0' + (int)(v % 10));
                v /= 10;
            }
            while (r > 0)
                num[nn++] = rev[--r];
            num[nn] = '\0';
            size_t need = (size_t)nn + 1 + (lend - pos) + (content.empty() ? 0 : 1);
            if (max_bytes != 0 && content.size() + need > max_bytes) {
                // Y-O5: butce doldu; dongu kirilmaz. Kalan satirlar sayilmaya
                // devam eder, boylece total_lines eksik bildirilmez.
                budget_stop = true;
            } else {
                if (!content.empty())
                    content.push_back('\n');
                content.append(num, (size_t)nn);
                content.push_back('|');
                content.append(text, pos, lend - pos);
                if (out.first_line == 0)
                    out.first_line = idx;
                out.last_line = idx;
            }
        }
        if (nl == std::string::npos)
            break;
        pos = nl + 1;
    }
    // O7: offset+limit-1 tasmaz; kalan satir sayisi ile karsilastirilir.
    bool more = false;
    if (offset <= total) {
        long long remaining = total - offset + 1; // >= 1, tasma yok
        more = (limit < remaining);
    }
    out.total_lines = total;
    out.truncated = budget_stop || more;
    out.content.swap(content);
}

bool fs_read_text_all(const std::wstring &abs_path, FsTextFile &out, std::string &error,
                      volatile long *cancel) {
    out = FsTextFile();
    std::string raw;
    FsFileStamp stamp;
    if (!read_bytes_with_stamp(abs_path, raw, stamp, error, cancel))
        return false;
    std::string text;
    FsEncoding enc = FS_ENC_UTF8;
    if (!fs_decode_text(raw, text, enc, error))
        return false;
    out.encoding = enc;
    out.stamp = stamp;
    out.stamp_valid = stamp.valid;
    out.text.swap(text);
    return true;
}

bool fs_read_text_file(const std::wstring &abs_path, long long offset, long long limit,
                       size_t max_bytes, FsReadText &out, std::string &error,
                       FsFileStamp *stamp_out, volatile long *cancel) {
    FsTextFile tf;
    if (!fs_read_text_all(abs_path, tf, error, cancel))
        return false;
    fs_format_slice(tf.text, offset, limit, max_bytes, out);
    out.encoding = tf.encoding; // Y-O4: fs_format_slice varsayilana sifirlar
    if (stamp_out != 0) {
        if (tf.stamp_valid)
            *stamp_out = tf.stamp;
        else
            *stamp_out = FsFileStamp();
    }
    return true;
}

// R16-O04: open_path_w ayri bir kopya degil, long_path_w'nin ayni
// normalizasyonudur (>= 248 karakterde \\?\ oneki, ardisik '\' daraltma).
// Aksi halde "a\\\\b" gibi 248+ yollarda fs_read_file_checked ile
// fs_path_exists/fs_check_reparse farkli yollari acar (ayrisma).
static std::wstring open_path_w(const std::wstring &p) { return long_path_w(p); }

bool fs_read_file_checked(const std::wstring &abs_path, size_t max_bytes, std::string &data,
                          std::string &error, bool *too_large) {
    data.clear();
    error.clear();
    if (too_large != 0)
        *too_large = false;
    if (abs_path.empty()) {
        error = L("path is empty", "yol bos");
        return false;
    }
    if (abs_path.find(L'\0') != std::wstring::npos) {
        error = L("path contains an embedded NUL", "yol gomulu NUL iceriyor");
        return false;
    }
    if (max_bytes == 0) {
        error = L("invalid size limit (0)", "gecersiz boyut tavani (0)");
        return false;
    }
    const std::wstring open_path = open_path_w(abs_path);
    if (open_path.empty()) {
        error = L("path could not be opened (invalid)", "yol acilamadi (gecersiz)");
        return false;
    }
    // R11-U02 deseni: son bilesen bu arada junction/symlink'e cevrilmisse
    // FILE_FLAG_OPEN_REPARSE_POINT sayesinde hedef DEGIL baglanti nesnesi acilir
    // ve asagida reddedilir. FILE_FLAG_BACKUP_SEMANTICS bilincli olarak YOK:
    // yalniz normal dosyalar acilir (klasor acilamaz). Tum bayraklar XP/2000'de var.
    HANDLE h = CreateFileW(open_path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT |
                               FILE_FLAG_SEQUENTIAL_SCAN,
                           NULL);
    if (h == INVALID_HANDLE_VALUE) {
        error = L("file could not be opened", "dosya acilamadi");
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info)) {
        error = L("file information could not be read (not a regular file)", "dosya bilgisi okunamadi (normal dosya degil)");
        CloseHandle(h);
        return false;
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        error = L("path is a folder (not a file)", "yol bir klasor (dosya degil)");
        CloseHandle(h);
        return false;
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        error = L("file is a reparse point (junction/symlink)", "dosya bir reparse (junction/symlink) noktasi");
        CloseHandle(h);
        return false;
    }
    // Sert bag: ayni icerik baska bir yol/ad altinda da erisilebilir; guven
    // sinirindaki (config.yaml/SOUL.md/.env/MEMORY.md) tek-ad kurali bozulur.
    if (info.nNumberOfLinks > 1) {
        error = L("file has more than one hard link", "dosyaya birden fazla sert bag (hardlink) var");
        CloseHandle(h);
        return false;
    }
    const unsigned long long size =
        ((unsigned long long)info.nFileSizeHigh << 32) | (unsigned long long)info.nFileSizeLow;
    if (size > (unsigned long long)max_bytes) {
        error = L("file exceeds the size limit", "dosya boyut sinirini asiyor");
        if (too_large != 0)
            *too_large = true;
        CloseHandle(h);
        return false;
    }
    data.reserve((size_t)size);
    char buf[8192];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(h, buf, (DWORD)sizeof buf, &got, NULL)) {
            error = L("file could not be read (I/O error)", "dosya okunamadi (G/C hatasi)");
            CloseHandle(h);
            data.clear();
            return false;
        }
        if (got == 0)
            break;
        if (data.size() + (size_t)got > max_bytes) {
            // Acildiktan sonra buyuyen dosya: tavan asildi, kismi icerik donmez.
            error = L("file exceeded the size limit (growing file)", "dosya boyut sinirini asti (buyumekte olan dosya)");
            if (too_large != 0)
                *too_large = true;
            CloseHandle(h);
            data.clear();
            return false;
        }
        data.append(buf, (size_t)got);
    }
    CloseHandle(h);
    return true;
}

bool fs_list_directory(const std::wstring &abs_path, size_t max_entries,
                       std::vector<FsDirEntry> &out, bool &truncated, std::string &error,
                       volatile long *cancel) {
    out.clear();
    truncated = false;
    std::wstring pattern = abs_path;
    if (!pattern.empty() && !is_sep(pattern[pattern.size() - 1]))
        pattern += L'\\';
    pattern += L'*';

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        // Y-O6: yalniz "klasor bos" (ERROR_FILE_NOT_FOUND) bos liste sayilir.
        // ERROR_PATH_NOT_FOUND = klasor yok/erisilemez: hata (fail-closed).
        if (e == ERROR_FILE_NOT_FOUND)
            return true;
        error = error_text(L("folder could not be listed", "klasor listelenemedi"), e);
        return false;
    }
    std::vector<SortEntry> arena;
    if (max_entries != 0)
        arena.reserve(max_entries < 4096 ? max_entries : 4096);
    unsigned long scanned = 0;
    do {
        if ((scanned & 0xFF) == 0 && is_cancelled(cancel)) {
            FindClose(h);
            error = L("operation cancelled", "islem iptal edildi");
            return false;
        }
        ++scanned;
        std::wstring name(fd.cFileName);
        if (name == L"." || name == L"..")
            continue;
        if (arena.size() >= max_entries) {
            // Y-O6: sinir doldu; tarama durur (continue ile 50.000 girdi
            // boyunca FindNextFileW cagirmak gereksizdi).
            truncated = true;
            break;
        }
        SortEntry se;
        se.e.name = fs_utf8_from_wide(name);
        if (se.e.name.empty())
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            se.e.type = "dir";
            se.e.size = 0;
        } else {
            se.e.type = "file";
            se.e.size = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        }
        se.key.swap(name);
        arena.push_back(se);
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    // K6: O(N log N), anahtarlar onceden hesaplandi.
    std::sort(arena.begin(), arena.end(), dir_entry_less);
    out.reserve(arena.size());
    for (size_t i = 0; i < arena.size(); ++i)
        out.push_back(arena[i].e);
    return true;
}

bool fs_stamp_file(const std::wstring &abs_path, FsFileStamp &out, std::string &error,
                   volatile long *cancel) {
    out = FsFileStamp();
    HANDLE h = CreateFileW(abs_path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        error = error_text(L("file could not be opened", "dosya acilamadi"), GetLastError());
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(h, &info)) {
        error = error_text(L("file information could not be read", "dosya bilgisi okunamadi"), GetLastError());
        CloseHandle(h);
        return false;
    }
    unsigned long long size = ((unsigned long long)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    if (size > kMaxReadBytes) {
        error = L("file too large (over 64 MB)", "dosya cok buyuk (64 MB ustu)");
        CloseHandle(h);
        return false;
    }
    unsigned long h32 = 2166136261u;
    unsigned long long total = 0;
    char buf[8192];
    for (;;) {
        if (is_cancelled(cancel)) {
            error = L("operation cancelled", "islem iptal edildi");
            CloseHandle(h);
            return false;
        }
        DWORD got = 0;
        if (!ReadFile(h, buf, (DWORD)sizeof buf, &got, NULL)) {
            error = error_text(L("file could not be read", "dosya okunamadi"), GetLastError());
            CloseHandle(h);
            return false;
        }
        if (got == 0)
            break;
        total += got;
        if (total > kMaxReadBytes) {
            error = L("file exceeded the 64 MB limit (growing file)", "dosya 64 MB sinirini asti (buyumekte olan dosya)");
            CloseHandle(h);
            return false;
        }
        for (DWORD i = 0; i < got; ++i) {
            h32 ^= (unsigned char)buf[i];
            h32 *= 16777619u;
        }
    }
    CloseHandle(h);
    out.size = total;
    out.mtime = ((unsigned long long)info.ftLastWriteTime.dwHighDateTime << 32) |
                info.ftLastWriteTime.dwLowDateTime;
    out.hash = (unsigned long long)h32;
    out.volume_serial = info.dwVolumeSerialNumber;
    out.file_index = ((unsigned long long)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    out.valid = true;
    return true;
}

// Y-O10: reparse kapisi. Yazma API'si kendi icinde denetler; yalniz arac
// katmanindaki denetime guvenilmez ve dogrulama ile MoveFileExW arasindaki
// TOCTOU penceresi kucultulur.
bool write_reparse_blocked(const std::wstring &abs_path, std::string &error) {
    FsPathFlags flags;
    std::string err;
    if (!fs_check_reparse(abs_path, flags, err)) {
        error = err;
        return true;
    }
    if (flags.target_reparse || flags.ancestor_reparse) {
        error = L("path contains a junction/reparse point; write rejected", "yol junction/reparse point iceriyor; yazma reddedildi");
        return true;
    }
    return false;
}

bool fs_write_file_atomic(const std::wstring &abs_path, const std::string &utf8,
                          unsigned long long &written, std::string &error) {
    written = 0;
    if (abs_path.empty()) {
        error = L("path cannot be empty", "yol bos olamaz");
        return false;
    }
    if (is_sep(abs_path[abs_path.size() - 1])) {
        error = L("path ends with a folder separator; a file name is required", "yol klasor ayraci ile bitiyor; dosya adi gerekli");
        return false;
    }
    if (abs_path.size() > MAX_PATH - 1) {
        error = L("path too long (MAX_PATH limit)", "yol cok uzun (MAX_PATH siniri)");
        return false;
    }
    if (write_reparse_blocked(abs_path, error))
        return false;
    size_t slash = abs_path.find_last_of(L"\\/");
    std::wstring dir = (slash == std::wstring::npos) ? std::wstring() : abs_path.substr(0, slash);
    std::string suffix = make_temp_suffix();
    if (dir.size() + 1 + suffix.size() > MAX_PATH - 1) {
        error = L("path too long (temporary file name exceeds MAX_PATH)", "yol cok uzun (gecici dosya adi MAX_PATH sinirini asiyor)");
        return false;
    }
    if (!dir.empty())
        ensure_dirs(dir);

    std::wstring suffix_w = fs_wide_from_utf8(suffix);
    if (suffix_w.empty()) {
        error = L("temporary file name could not be generated", "gecici dosya adi uretilemedi");
        return false;
    }
    std::wstring temp = dir;
    if (!temp.empty())
        temp += L'\\';
    temp += suffix_w;

    HANDLE h = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (attempt > 0) {
            // Ayni surecte cakisma: yeni sira numarasi. Y-U4: yeni ad da
            // MAX_PATH sinirinda denetlenir (seq buyuyunce ad uzayabilir).
            std::string s2 = make_temp_suffix();
            if (dir.size() + 1 + s2.size() > MAX_PATH - 1) {
                error = L("path too long (temporary file name exceeds MAX_PATH)", "yol cok uzun (gecici dosya adi MAX_PATH sinirini asiyor)");
                return false;
            }
            std::wstring w2 = fs_wide_from_utf8(s2);
            if (w2.empty())
                break;
            temp = dir;
            if (!temp.empty())
                temp += L'\\';
            temp += w2;
        }
        h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                        NULL);
        if (h != INVALID_HANDLE_VALUE)
            break;
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) {
            error = error_text(L("temporary file could not be created", "gecici dosya olusturulamadi"), GetLastError());
            return false;
        }
    }
    if (h == INVALID_HANDLE_VALUE) {
        error = L("temporary file name could not be generated", "gecici dosya adi uretilemedi");
        return false;
    }

    size_t off = 0;
    bool ok = true;
    while (off < utf8.size()) {
        size_t chunk = utf8.size() - off;
        if (chunk > 64 * 1024)
            chunk = 64 * 1024;
        DWORD put = 0;
        if (!WriteFile(h, utf8.data() + off, (DWORD)chunk, &put, NULL) || put == 0) {
            error = error_text(L("file could not be written", "dosya yazilamadi"), GetLastError());
            ok = false;
            break;
        }
        off += put;
        written += put;
    }
    // O6: onbellek I/O hatasi yok sayilmaz; bozuk dosya hedefin ustune tasinmaz.
    if (ok && !FlushFileBuffers(h)) {
        error = error_text(L("file could not be flushed to disk (FlushFileBuffers)", "dosya diske yazilamadi (FlushFileBuffers)"), GetLastError());
        ok = false;
    }
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(temp.c_str());
        written = 0;
        return false;
    }
    // Y-O10: yazma oncesi son reparse denetimi (TOCTOU penceresi daraltilir).
    {
        std::string rerr;
        if (write_reparse_blocked(abs_path, rerr)) {
            DeleteFileW(temp.c_str());
            written = 0;
            error = rerr;
            return false;
        }
    }
    if (!MoveFileExW(temp.c_str(), abs_path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = error_text(L("file could not be moved into place", "dosya yerine tasinamadi"), GetLastError());
        DeleteFileW(temp.c_str());
        written = 0;
        return false;
    }
    return true;
}

// Y-O8: kilit RAII. std::bad_alloc gibi istisnalarda LeaveCriticalSection
// atlanmaz (aksi halde kilit sizar -> kalici kilitlenme).
struct CsGuard {
    CRITICAL_SECTION *cs;
    explicit CsGuard(CRITICAL_SECTION *c) : cs(c) { EnterCriticalSection(cs); }
    ~CsGuard() { LeaveCriticalSection(cs); }

private:
    CsGuard(const CsGuard &);
    CsGuard &operator=(const CsGuard &);
};

struct FileReadRegistry::Impl {
    CRITICAL_SECTION cs;
    std::map<std::wstring, FsFileStamp> map;
    std::vector<std::wstring> order; // FIFO tahliye sirasi
};

FileReadRegistry::FileReadRegistry() : impl_(new (std::nothrow) Impl) {
    if (impl_ == 0)
        return; // bellek yok: kayit devre disi; eslesme false (fail-closed)
    InitializeCriticalSection(&impl_->cs);
    try {
        // Anahtar siniri kadar on-tahsis: remember() icinde push_back tahsis etmez.
        impl_->order.reserve(kMaxRegistryKeys);
    } catch (...) {
        // reserve basarisiz olsa da kayit calisir.
    }
}

FileReadRegistry::~FileReadRegistry() {
    if (impl_ == 0)
        return;
    DeleteCriticalSection(&impl_->cs);
    delete impl_;
}

void FileReadRegistry::remember(const std::wstring &abs_path, const FsFileStamp &stamp) {
    if (impl_ == 0)
        return;
    std::wstring key;
    std::string err;
    if (!fs_canonical_path(abs_path, key, err))
        return; // kanoniklestirilemeyen yol kaydedilmez (fail-closed)
    CsGuard guard(&impl_->cs);
    std::map<std::wstring, FsFileStamp>::iterator it = impl_->map.find(key);
    bool added = false;
    if (it == impl_->map.end()) {
        if (impl_->map.size() >= kMaxRegistryKeys && !impl_->order.empty()) {
            impl_->map.erase(impl_->order.front());
            impl_->order.erase(impl_->order.begin());
        }
        impl_->order.push_back(key);
        added = true;
    }
    try {
        impl_->map[key] = stamp;
    } catch (...) {
        // Tahsis hatasi: order'da map'te olmayan yetim anahtar birakma.
        if (added && !impl_->order.empty() && impl_->order.back() == key)
            impl_->order.pop_back();
        throw;
    }
}

bool FileReadRegistry::matches(const std::wstring &abs_path, const FsFileStamp &stamp) const {
    if (impl_ == 0)
        return false;
    std::wstring key;
    std::string err;
    if (!fs_canonical_path(abs_path, key, err))
        return false;
    bool hit = false;
    CsGuard guard(&impl_->cs);
    std::map<std::wstring, FsFileStamp>::const_iterator it = impl_->map.find(key);
    if (it != impl_->map.end()) {
        const FsFileStamp &s = it->second;
        hit = s.valid && stamp.valid && s.size == stamp.size && s.mtime == stamp.mtime &&
              s.hash == stamp.hash && s.volume_serial == stamp.volume_serial &&
              s.file_index == stamp.file_index;
    }
    return hit;
}

void FileReadRegistry::erase(const std::wstring &abs_path) {
    if (impl_ == 0)
        return;
    std::wstring key;
    std::string err;
    if (!fs_canonical_path(abs_path, key, err))
        return;
    CsGuard guard(&impl_->cs);
    impl_->map.erase(key);
    for (size_t i = 0; i < impl_->order.size(); ++i) {
        if (impl_->order[i] == key) {
            impl_->order.erase(impl_->order.begin() + (std::ptrdiff_t)i);
            break;
        }
    }
}

void FileReadRegistry::clear() {
    if (impl_ == 0)
        return;
    CsGuard guard(&impl_->cs);
    impl_->map.clear();
    impl_->order.clear();
}

} // namespace rasat
