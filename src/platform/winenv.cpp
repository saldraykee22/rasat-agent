#include "winenv.h"

#include <windows.h>
#include <wincrypt.h>
#include <shellapi.h>

namespace rasat {

std::string utf8_from_wide(const std::wstring &w) {
    if (w.empty())
        return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
    if (n <= 0)
        return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], n, NULL, NULL);
    return out;
}

// Katı UTF-8 denetimi (overlong, vekil, > U+10FFFF, eksik dizi reddedilir).
// XP/2000'de MB_ERR_INVALID_CHARS + CP_UTF8 bozuk diziyi reddetmiyor (VM:
// test_config:349, "\xE7.txt" kabul edildi); bu yuzden surumden bagimsiz denetim.
static bool strict_utf8(const std::string &s) {
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        const unsigned char c = (unsigned char)s[i];
        if (c == 0)
            return false; // R7-O3: gomulu NUL Win32 C-dizesini sessizce kirpar
        if (c < 0x80) {
            ++i;
            continue;
        }
        size_t need;
        unsigned v;
        unsigned min_cp;
        if (c >= 0xC2 && c <= 0xDF) {
            need = 2;
            v = c & 0x1F;
            min_cp = 0x80;
        } else if (c >= 0xE0 && c <= 0xEF) {
            need = 3;
            v = c & 0x0F;
            min_cp = 0x800;
        } else if (c >= 0xF0 && c <= 0xF4) {
            need = 4;
            v = c & 0x07;
            min_cp = 0x10000;
        } else {
            return false;
        }
        if (need > n - i)
            return false;
        for (size_t k = 1; k < need; ++k) {
            const unsigned char cc = (unsigned char)s[i + k];
            if ((cc & 0xC0) != 0x80)
                return false;
            v = (v << 6) | (cc & 0x3F);
        }
        if (v < min_cp || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF))
            return false;
        i += need;
    }
    return true;
}

std::wstring wide_from_utf8(const std::string &u) {
    if (u.empty())
        return std::wstring();
    // Katı: gecersiz UTF-8 kabul edilmez, CP_ACP yedegine dusulmez (fail-closed).
    if (!strict_utf8(u))
        return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), NULL, 0);
    if (n <= 0)
        return std::wstring();
    std::wstring out((size_t)n, L'\0');
    if (MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), &out[0], n) != n)
        return std::wstring();
    return out;
}

namespace {

// GetModuleFileNameW ile tam yolu alir; tampon yetmezse buyuterek yeniden dener.
// Basarisizlikta bos string doner (CWD'ye dusulmez).
std::wstring exe_path_w() {
    std::wstring buf;
    DWORD cap = MAX_PATH;
    for (int attempt = 0; attempt < 8; ++attempt) { // 260 .. 33280
        buf.resize((size_t)cap);
        DWORD n = GetModuleFileNameW(NULL, &buf[0], cap);
        if (n == 0)
            return std::wstring();
        if (n < cap) {
            buf.resize((size_t)n);
            return buf;
        }
        if (cap >= 32768) // ust sinir: daha fazla buyutme yok
            return std::wstring();
        cap *= 2;
    }
    return std::wstring();
}

bool is_sep(wchar_t c) { return c == L'\\' || c == L'/'; }

bool is_ascii_alpha_w(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

bool is_unc_tag(const std::wstring &s, size_t off) {
    if (off + 4 > s.size())
        return false;
    wchar_t c0 = s[off];
    wchar_t c1 = s[off + 1];
    wchar_t c2 = s[off + 2];
    return (c0 == L'U' || c0 == L'u') && (c1 == L'N' || c1 == L'n') &&
           (c2 == L'C' || c2 == L'c') && s[off + 3] == L'\\';
}

bool has_non_sep_after(const std::wstring &s, size_t start) {
    for (size_t i = start; i < s.size(); ++i)
        if (!is_sep(s[i]))
            return true;
    return false;
}

// Kok onekinden sonraki yolu '\' uzerinden boler; '.', '..' ve bos bilesenleri
// sozcuksel olarak daraltir (kok ustune cikan '..' yok sayilir).
std::wstring collapse_tail(const std::wstring &root_prefix, const std::wstring &tail) {
    std::vector<std::wstring> parts;
    size_t i = 0;
    const size_t n = tail.size();
    while (i < n) {
        while (i < n && tail[i] == L'\\')
            ++i;
        if (i >= n)
            break;
        size_t j = i;
        while (j < n && tail[j] != L'\\')
            ++j;
        size_t len = j - i;
        if (len == 1 && tail[i] == L'.') {
            // '.' atlanir
        } else if (len == 2 && tail[i] == L'.' && tail[i + 1] == L'.') {
            if (!parts.empty())
                parts.pop_back();
        } else {
            parts.push_back(tail.substr(i, len));
        }
        i = j;
    }
    std::wstring out = root_prefix;
    for (size_t k = 0; k < parts.size(); ++k) {
        if (!out.empty() && out[out.size() - 1] != L'\\')
            out.push_back(L'\\');
        out += parts[k];
    }
    return out;
}

} // namespace

// >= 248 karakterlik TAM yollara \\?\ oneki ekler (XP/2000'de MAX_PATH sinirini
// asmak icin). Once '/' -> '\' normalizasyonu ve '.', '..', ardışık '\'
// bilesenlerinin sozcuksel daraltmasi yapilir; goreli/bozuk yollara onek eklenmez.
std::wstring long_path_w(const std::wstring &wp) {
    if (wp.find(L'\0') != std::wstring::npos)
        return std::wstring(); // R7-O3: gomulu NUL -> bos (fail-closed)
    if (wp.size() < 248)
        return wp;
    std::wstring norm = wp;
    for (size_t i = 0; i < norm.size(); ++i)
        if (norm[i] == L'/')
            norm[i] = L'\\';

    if (norm.size() >= 3 && norm[0] == L'\\' && norm[1] == L'\\' &&
        (norm[2] == L'?' || norm[2] == L'.')) {
        // R7-O4: zaten onekli. Ileri bolulu "//?/" Win32'de onek sayilmaz; ters
        // boluye cevrilmis norm doner. \\?\X:\ altinda '.', '..' sozcuksel daraltilir
        // (yerel surucu yolunda verbatim '..' bileseni anlamsizdir).
        if (norm.size() >= 7 && norm[2] == L'?' && norm[3] == L'\\' &&
            is_ascii_alpha_w(norm[4]) && norm[5] == L':' && norm[6] == L'\\') {
            std::wstring collapsed = collapse_tail(norm.substr(4, 3), norm.substr(7));
            if (collapsed.size() < 248)
                return collapsed;
            return std::wstring(L"\\\\?\\") + collapsed;
        }
        return norm;
    }

    if (norm.size() >= 3 && is_ascii_alpha_w(norm[0]) && norm[1] == L':' &&
        norm[2] == L'\\') {
        std::wstring collapsed = collapse_tail(norm.substr(0, 3), norm.substr(3));
        if (collapsed.size() < 248)
            return collapsed;
        return std::wstring(L"\\\\?\\") + collapsed;
    }

    if (norm.size() >= 2 && norm[0] == L'\\' && norm[1] == L'\\' &&
        (norm.size() == 2 || norm[2] != L'\\')) {
        size_t p1 = norm.find(L'\\', 2);
        if (p1 == std::wstring::npos || p1 == 2)
            return wp;
        size_t p2 = norm.find(L'\\', p1 + 1);
        std::wstring server = norm.substr(2, p1 - 2);
        std::wstring share = (p2 == std::wstring::npos) ? norm.substr(p1 + 1)
                                                        : norm.substr(p1 + 1, p2 - (p1 + 1));
        if (share.empty() || server == L"." || server == L".." ||
            share == L"." || share == L"..")
            return wp;
        std::wstring root = L"\\\\" + server + L"\\" + share;
        std::wstring tail = (p2 == std::wstring::npos) ? std::wstring() : norm.substr(p2 + 1);
        std::wstring collapsed = collapse_tail(root, tail);
        if (collapsed.size() < 248)
            return collapsed;
        return std::wstring(L"\\\\?\\UNC\\") + collapsed.substr(2);
    }

    return wp; // goreli yol: onek anlami degistirir
}

std::wstring parent_dir_w(const std::wstring &path) {
    if (path.empty() || path.find(L'\0') != std::wstring::npos)
        return std::wstring();

    // 1. \\?\X:\... ve \\?\UNC\srv\share\... (yalniz '\' ayirici)
    if (path.size() >= 4 && path[0] == L'\\' && path[1] == L'\\' && path[2] == L'?' &&
        path[3] == L'\\') {
        if (path.size() >= 7 && is_ascii_alpha_w(path[4]) && path[5] == L':' &&
            path[6] == L'\\') {
            if (!has_non_sep_after(path, 7))
                return std::wstring(); // kok: "\\?\X:\"
            // R7-O5: sondaki ayiricilar once soyulur ("...\b\" -> ust "...").
            size_t end = path.size();
            while (end > 7 && path[end - 1] == L'\\')
                --end;
            size_t slash = path.find_last_of(L'\\', end - 1);
            while (slash > 6 && path[slash - 1] == L'\\')
                --slash;
            if (slash == 6)
                return path.substr(0, 7); // kokte sondaki '\' korunur
            return path.substr(0, slash);
        }
        if (path.size() >= 8 && is_unc_tag(path, 4)) {
            size_t p1 = path.find(L'\\', 8);
            if (p1 == std::wstring::npos || p1 == 8)
                return std::wstring();
            size_t p2 = path.find(L'\\', p1 + 1);
            if (p2 == std::wstring::npos || p2 == p1 + 1)
                return std::wstring();
            std::wstring srv = path.substr(8, p1 - 8);
            std::wstring share = path.substr(p1 + 1, p2 - (p1 + 1));
            if (srv == L"." || srv == L".." || share == L"." || share == L"..")
                return std::wstring();
            if (!has_non_sep_after(path, p2 + 1))
                return std::wstring(); // kok: "\\?\UNC\srv\share\"
            size_t end = path.size();
            while (end > p2 + 1 && path[end - 1] == L'\\')
                --end;
            size_t slash = path.find_last_of(L'\\', end - 1);
            while (slash > p2 && path[slash - 1] == L'\\')
                --slash;
            return path.substr(0, slash);
        }
        return std::wstring();
    }

    // 2. X:\... veya X:/...
    if (path.size() >= 3 && is_ascii_alpha_w(path[0]) && path[1] == L':' && is_sep(path[2])) {
        if (!has_non_sep_after(path, 3))
            return std::wstring(); // kok: "X:\"
        size_t end = path.size();
        while (end > 3 && is_sep(path[end - 1]))
            --end;
        size_t slash = path.find_last_of(L"\\/", end - 1);
        while (slash > 2 && is_sep(path[slash - 1]))
            --slash;
        if (slash == 2)
            return path.substr(0, 3); // "C:\rasat.exe" -> "C:\"
        return path.substr(0, slash);
    }

    // 3. \\srv\share\... veya //srv/share/... (\\.\ ve ///... haric)
    if (path.size() >= 2 && is_sep(path[0]) && is_sep(path[1]) &&
        (path.size() == 2 || (!is_sep(path[2]) && path[2] != L'.' && path[2] != L'?'))) {
        size_t p1 = path.find_first_of(L"\\/", 2);
        if (p1 == std::wstring::npos || p1 == 2)
            return std::wstring();
        size_t p2 = path.find_first_of(L"\\/", p1 + 1);
        if (p2 == std::wstring::npos || p2 == p1 + 1)
            return std::wstring(); // UNC kok eksik
        std::wstring srv = path.substr(2, p1 - 2);
        std::wstring share = path.substr(p1 + 1, p2 - (p1 + 1));
        if (srv == L"." || srv == L".." || share == L"." || share == L"..")
            return std::wstring();
        if (!has_non_sep_after(path, p2 + 1))
            return std::wstring(); // kok: "\\srv\share\"
        size_t end = path.size();
        while (end > p2 + 1 && is_sep(path[end - 1]))
            --end;
        size_t slash = path.find_last_of(L"\\/", end - 1);
        while (slash > p2 && is_sep(path[slash - 1]))
            --slash;
        return path.substr(0, slash);
    }

    return std::wstring(); // goreli ya da taninmayan onek: fail-closed
}

std::string exe_dir() {
    std::wstring dir = parent_dir_w(exe_path_w());
    if (dir.empty())
        return std::string();
    return utf8_from_wide(dir);
}

std::FILE *fopen_utf8(const std::string &path, const char *mode) {
    if (path.empty() || path.find('\0') != std::string::npos)
        return NULL;
    if (mode == NULL || *mode == '\0')
        return NULL;
    std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty())
        return NULL;
    wpath = long_path_w(wpath);
    std::wstring wmode;
    for (const char *p = mode; *p != '\0'; ++p)
        wmode.push_back((wchar_t)(unsigned char)*p);
    return _wfopen(wpath.c_str(), wmode.c_str());
}

bool path_exists(const std::string &path) {
    if (path.empty() || path.find('\0') != std::string::npos)
        return false;
    std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty())
        return false;
    wpath = long_path_w(wpath);
    DWORD attr = GetFileAttributesW(wpath.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::vector<std::string> command_line_args_utf8() {
    std::vector<std::string> out;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == NULL)
        return out;
    for (int i = 0; i < argc; ++i)
        out.push_back(utf8_from_wide(std::wstring(argv[i])));
    LocalFree(argv);
    return out;
}

std::string random_hex32() {
    unsigned char buf[16];
    bool ok = false;
    HCRYPTPROV hp = 0;
    if (CryptAcquireContext(&hp, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT | CRYPT_SILENT)) {
        ok = CryptGenRandom(hp, (DWORD)sizeof buf, buf) != FALSE;
        CryptReleaseContext(hp, 0);
    }
    if (!ok) {
        // Son care: zaman + surec kimligi (kriptografik degil, oturum etiketi icin yeter).
        DWORD seed[4];
        seed[0] = GetTickCount();
        seed[1] = GetCurrentProcessId();
        seed[2] = GetCurrentThreadId();
        LARGE_INTEGER qpc;
        if (QueryPerformanceCounter(&qpc))
            seed[3] = (DWORD)qpc.LowPart;
        else
            seed[3] = seed[0] ^ 0x9E3779B9u;
        unsigned int s = seed[0] ^ seed[1] ^ seed[2] ^ seed[3];
        for (int i = 0; i < 16; ++i) {
            s = s * 1103515245u + 12345u;
            buf[i] = (unsigned char)((s >> 16) & 0xFF);
        }
    }
    static const char *hex = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    for (int i = 0; i < 16; ++i) {
        out.push_back(hex[(buf[i] >> 4) & 0xF]);
        out.push_back(hex[buf[i] & 0xF]);
    }
    return out;
}

} // namespace rasat
