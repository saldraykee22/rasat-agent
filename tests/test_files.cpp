// Rasat Agent — dosya araclari birim testleri (v0.0.2, duzeltme E).
// Bagimsiz calisir: gecici klasor olusturur, sonunda temizler. Cikis: N/N PASS.
// Kapsam: yol dogrulama (K4/O5), kanonik kimlik (O4), BOM/ikili (K5),
// dizin siralama (K6), istisna sozlesmesi (K7), 64 MB/offset-limit (O7),
// case-sensitive argumanlar (U2), cancel_flag (U3).

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "cJSON.h"
#include "platform/fs_win32.h"
#include "tools/file_tools.h"

static int g_pass = 0;
static int g_fail = 0;
static int g_skip = 0;

static void check_impl(const char *file, int line, const char *expr, bool ok) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
    }
}

static void check_str_impl(const char *file, int line, const char *expr, const std::string &got,
                           const std::string &want) {
    if (got == want) {
        ++g_pass;
    } else {
        ++g_fail;
        fprintf(stderr, "FAIL %s:%d: %s\n  alinan: %s\n  beklenen: %s\n", file, line, expr,
                got.c_str(), want.c_str());
    }
}

static void check_contains_impl(const char *file, int line, const char *expr,
                                const std::string &hay, const std::string &needle) {
    if (hay.find(needle) != std::string::npos) {
        ++g_pass;
    } else {
        ++g_fail;
        fprintf(stderr, "FAIL %s:%d: %s (\"%s\" icinde \"%s\" yok)\n", file, line, expr,
                hay.c_str(), needle.c_str());
    }
}

#define CHECK(cond) check_impl(__FILE__, __LINE__, #cond, (cond))
#define CHECK_STR(got, want) check_str_impl(__FILE__, __LINE__, #got " == " #want, (got), (want))
#define CHECK_CONTAINS(hay, needle) \
    check_contains_impl(__FILE__, __LINE__, #hay " contains " #needle, (hay), (needle))

static std::wstring g_root;
static rasat::ToolContext g_ctx;

static std::wstring wp(const std::string &rel) {
    std::wstring w = rasat::fs_wide_from_utf8(rel);
    for (size_t i = 0; i < w.size(); ++i) {
        if (w[i] == L'/')
            w[i] = L'\\';
    }
    return g_root + L"\\" + w;
}

static std::string esc(const std::string &s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '\\')
            o += "\\\\";
        else if (c == '"')
            o += "\\\"";
        else if (c == '\n')
            o += "\\n";
        else
            o += c;
    }
    return o;
}

static bool write_raw_w(const std::wstring &path, const std::string &bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD put = 0;
    bool ok = bytes.empty() || (WriteFile(h, bytes.data(), (DWORD)bytes.size(), &put, NULL) &&
                                put == (DWORD)bytes.size());
    CloseHandle(h);
    return ok;
}

static bool write_raw(const std::string &rel, const std::string &bytes) {
    std::wstring p = wp(rel);
    size_t slash = p.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        std::wstring dir = p.substr(0, slash);
        // Tek seviye yeterli; testler ic ice klasoru ayrica olusturuyor.
        CreateDirectoryW(dir.c_str(), NULL);
    }
    return write_raw_w(p, bytes);
}

static std::string read_raw_w(const std::wstring &path) {
    std::string out;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return out;
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(h, buf, (DWORD)sizeof buf, &got, NULL) && got > 0)
        out.append(buf, got);
    CloseHandle(h);
    return out;
}

static bool exists_w(const std::wstring &path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES;
}

static bool mtime_of(const std::wstring &path, FILETIME &ft) {
    HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    FILETIME ct, at;
    bool ok = GetFileTime(h, &ct, &at, &ft) != 0;
    CloseHandle(h);
    return ok;
}

static bool set_mtime(const std::wstring &path, const FILETIME &ft) {
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    bool ok = SetFileTime(h, NULL, NULL, &ft) != 0;
    CloseHandle(h);
    return ok;
}

// Disktan gelen baytlar (ACP'den bagimsiz: beklenen deger UTF-16'dan uretilir).
static std::wstring acp_to_wide(const std::string &bytes) {
    if (bytes.empty())
        return std::wstring();
    UINT cp = GetACP();
    int n = MultiByteToWideChar(cp, 0, bytes.data(), (int)bytes.size(), NULL, 0);
    if (n <= 0)
        return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(cp, 0, bytes.data(), (int)bytes.size(), &out[0], n);
    return out;
}

static std::string utf16le_bytes(const std::wstring &w) {
    std::string out;
    out.push_back((char)0xFF);
    out.push_back((char)0xFE);
    for (size_t i = 0; i < w.size(); ++i) {
        unsigned int c = (unsigned int)(unsigned short)w[i];
        out.push_back((char)(c & 0xFF));
        out.push_back((char)((c >> 8) & 0xFF));
    }
    return out;
}

static cJSON *parse(const std::string &s) { return cJSON_Parse(s.c_str()); }

static cJSON *call_read(const std::string &args) {
    std::string r = rasat::tool_read_file(args, g_ctx);
    return parse(r);
}

static cJSON *call_write(const std::string &args) {
    std::string r = rasat::tool_write_file(args, g_ctx);
    return parse(r);
}

static cJSON *call_list(const std::string &args) {
    std::string r = rasat::tool_list_dir(args, g_ctx);
    return parse(r);
}

static bool jok(cJSON *o) {
    if (!o)
        return false;
    cJSON *i = cJSON_GetObjectItemCaseSensitive(o, "ok");
    return cJSON_IsTrue(i) != 0;
}

static std::string jstr(cJSON *o, const char *k) {
    if (!o)
        return "<json yok>";
    cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!i || !cJSON_IsString(i) || !i->valuestring)
        return "<yok>";
    return std::string(i->valuestring);
}

static double jnum(cJSON *o, const char *k) {
    if (!o)
        return -1;
    cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(i) ? i->valuedouble : -1;
}

static bool jbool(cJSON *o, const char *k) {
    if (!o)
        return false;
    cJSON *i = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsTrue(i) != 0;
}

static bool jhas(cJSON *o, const char *k) {
    if (!o)
        return false;
    return cJSON_GetObjectItemCaseSensitive(o, k) != 0;
}

static bool resolve_ok(const std::string &p) {
    std::wstring abs;
    std::string err;
    return rasat::fs_resolve_path(g_ctx.cwd_utf8, p, abs, err);
}

static std::string resolve_error(const std::string &p) {
    std::wstring abs;
    std::string err;
    if (rasat::fs_resolve_path(g_ctx.cwd_utf8, p, abs, err))
        return std::string();
    return err;
}

static void remove_tree(const std::wstring &p) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((p + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name(fd.cFileName);
            if (name == L"." || name == L"..")
                continue;
            std::wstring child = p + L"\\" + name;
            // Y-U5: reparse point (junction) icine girilmez; aksi halde hedef
            // klasorun icerigi silinirdi. Baglanti dogrudan RemoveDirectoryW
            // ile kaldirilir (hedef kalir).
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                    RemoveDirectoryW(child.c_str());
                else
                    DeleteFileW(child.c_str());
                continue;
            }
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                remove_tree(child);
            else
                DeleteFileW(child.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(p.c_str());
}

// ---------------------------------------------------------------- testler

static void test_line_numbers() {
    CHECK(write_raw("satirlar.txt", "a\nb\nc\nd\n"));

    cJSON *o = call_read("{\"path\":\"satirlar.txt\",\"offset\":2,\"limit\":2}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "encoding"), "utf-8");
    CHECK(jnum(o, "total_lines") == 4);
    CHECK_STR(jstr(o, "content"), "2|b\n3|c");
    CHECK(jbool(o, "truncated"));
    CHECK(!jbool(o, "reparse"));
    cJSON_Delete(o);

    o = call_read("{\"path\":\"satirlar.txt\",\"offset\":1,\"limit\":10}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|a\n2|b\n3|c\n4|d");
    CHECK(!jbool(o, "truncated"));
    cJSON_Delete(o);

    o = call_read("{\"path\":\"satirlar.txt\",\"offset\":99}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "");
    CHECK(jnum(o, "first_line") == 0);
    CHECK(!jbool(o, "truncated"));
    cJSON_Delete(o);
}

static void test_bom_utf8() {
    std::string bytes("\xEF\xBB\xBF\x54\xC3\xBCrk\xC3\xA7""e\nikinci\n");
    CHECK(write_raw("bom.txt", bytes));
    CHECK(resolve_ok("bom.txt"));
    cJSON *o = call_read("{\"path\":\"bom.txt\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "encoding"), "utf-8");
    CHECK_STR(jstr(o, "content"), "1|T\xC3\xBCrk\xC3\xA7""e\n2|ikinci");
    cJSON_Delete(o);
}

static void test_utf16le() {
    std::string bytes = utf16le_bytes(L"Bir\r\n\x130ki\r\n");
    CHECK(write_raw("utf16.txt", bytes));
    cJSON *o = call_read("{\"path\":\"utf16.txt\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "encoding"), "utf-16le");
    CHECK_STR(jstr(o, "content"), "1|Bir\n2|\xC4\xB0ki");
    cJSON_Delete(o);
}

static void test_ansi_env_independent() {
    // denetim O8: CP1254 testi ortamdan bagimsiz olmali. ACP 1254 ise gercek
    // Turkce baytlar; degilse cozumleyicinin kullandigi ACP ile beklenen UTF-8
    // dinamik uretilir (testi koda uydurmak degil: beklenen, ACP cozumlemesinin
    // bagimsiz ikinci uygulamasidir).
    std::string bytes;
    std::string expected;
    if (GetACP() == 1254) {
        bytes = "T\xFCrk\xE7""e \xFE\xF0\xFD";
        expected = "T\xC3\xBCrk\xC3\xA7""e \xC5\x9F\xC4\x9F\xC4\xB1";
    } else {
        bytes = "T";
        bytes.push_back((char)0xC0);
        bytes.push_back((char)0xE7);
        bytes.push_back((char)0xFD);
        expected = rasat::fs_utf8_from_wide(acp_to_wide(bytes));
        CHECK(!expected.empty());
    }
    bytes += "\n";
    CHECK(write_raw("ansi_dinamik.txt", bytes));

    cJSON *o = call_read("{\"path\":\"ansi_dinamik.txt\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "encoding"), "ansi");
    CHECK_STR(jstr(o, "content"), "1|" + expected);
    cJSON_Delete(o);

    if (GetACP() != 1254) {
        ++g_skip; // SKIP: ACP 1254 degil; dinamik dogrulama yukarida yapildi
        fprintf(stderr, "SKIP: ACP 1254 degil (dinamik dogrulama yapildi)\n");
    }
}

static void test_binary_rejected() {
    std::string bytes("abc");
    bytes.push_back('\0');
    bytes += "def";
    CHECK(write_raw("ikili.bin", bytes));
    cJSON *o = call_read("{\"path\":\"ikili.bin\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "ikili");
    cJSON_Delete(o);
}

static void test_bom_branches_binary() {
    // K5: UTF-8 BOM sonrasi NUL -> ikili
    std::string b1("\xEF\xBB\xBF""abc");
    b1.push_back('\0');
    b1 += "def";
    CHECK(write_raw("bom_nul.txt", b1));
    cJSON *o = call_read("{\"path\":\"bom_nul.txt\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "ikili");
    cJSON_Delete(o);

    // BOM + gecerli UTF-8 kabul edilir
    std::string b2("\xEF\xBB\xBF\xC3\xBC");
    CHECK(write_raw("bom_gecerli.txt", b2));
    o = call_read("{\"path\":\"bom_gecerli.txt\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|\xC3\xBC");
    cJSON_Delete(o);

    // 8 KB taramasindan sonra gelen NUL -> yine ikili (O7/K5)
    std::string b3(8192, 'a');
    b3.push_back('\0');
    b3 += "def";
    CHECK(write_raw("nul_sonra.txt", b3));
    o = call_read("{\"path\":\"nul_sonra.txt\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "ikili");
    cJSON_Delete(o);
}

static void test_utf32_and_utf16_errors() {
    // UTF-32 LE BOM
    std::string u32le;
    u32le.push_back((char)0xFF);
    u32le.push_back((char)0xFE);
    u32le.push_back((char)0x00);
    u32le.push_back((char)0x00);
    u32le.push_back('A');
    u32le.push_back((char)0x00);
    u32le.push_back((char)0x00);
    u32le.push_back((char)0x00);
    CHECK(write_raw("utf32le.txt", u32le));
    cJSON *o = call_read("{\"path\":\"utf32le.txt\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "UTF-32");
    cJSON_Delete(o);

    // UTF-32 BE BOM
    std::string u32be;
    u32be.push_back((char)0x00);
    u32be.push_back((char)0x00);
    u32be.push_back((char)0xFE);
    u32be.push_back((char)0xFF);
    u32be.push_back((char)0x00);
    u32be.push_back((char)0x00);
    u32be.push_back((char)0x00);
    u32be.push_back('A');
    CHECK(write_raw("utf32be.txt", u32be));
    o = call_read("{\"path\":\"utf32be.txt\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "UTF-32");
    cJSON_Delete(o);

    // UTF-16 BE BOM
    std::string u16be;
    u16be.push_back((char)0xFE);
    u16be.push_back((char)0xFF);
    u16be.push_back((char)0x00);
    u16be.push_back('A');
    CHECK(write_raw("utf16be.txt", u16be));
    o = call_read("{\"path\":\"utf16be.txt\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "UTF-16 BE");
    cJSON_Delete(o);

    // UTF-16 LE tek bayt (bozuk)
    std::string odd = utf16le_bytes(L"AB");
    odd.erase(odd.size() - 1);
    CHECK(write_raw("utf16tek.txt", odd));
    o = call_read("{\"path\":\"utf16tek.txt\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "UTF-16");
    cJSON_Delete(o);

    // UTF-16 LE NUL kod birimi -> ikili
    std::string nulw;
    nulw.push_back((char)0xFF);
    nulw.push_back((char)0xFE);
    nulw.push_back('A');
    nulw.push_back((char)0x00);
    nulw.push_back((char)0x00);
    nulw.push_back((char)0x00);
    nulw.push_back('B');
    nulw.push_back((char)0x00);
    CHECK(write_raw("utf16nul.txt", nulw));
    o = call_read("{\"path\":\"utf16nul.txt\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "NUL");
    cJSON_Delete(o);
}

static void test_directory_mode() {
    CreateDirectoryW(wp("dizin").c_str(), NULL);
    CreateDirectoryW(wp("dizin/z_klasor").c_str(), NULL);
    CHECK(write_raw("dizin/a.txt", "a"));
    CHECK(write_raw("dizin/b.txt", "bb"));

    cJSON *o = call_read("{\"path\":\"dizin\"}");
    CHECK(jok(o));
    CHECK(jbool(o, "is_directory"));
    CHECK(jhas(o, "reparse"));
    CHECK(!jbool(o, "reparse"));
    CHECK(!jbool(o, "truncated"));
    cJSON *arr = cJSON_GetObjectItemCaseSensitive(o, "entries");
    CHECK(cJSON_IsArray(arr));
    CHECK(cJSON_GetArraySize(arr) == 3);
    cJSON *e0 = cJSON_GetArrayItem(arr, 0);
    cJSON *e1 = cJSON_GetArrayItem(arr, 1);
    cJSON *e2 = cJSON_GetArrayItem(arr, 2);
    CHECK_STR(jstr(e0, "type"), "dir");
    CHECK_STR(jstr(e0, "name"), "z_klasor");
    CHECK_STR(jstr(e1, "name"), "a.txt");
    CHECK_STR(jstr(e2, "name"), "b.txt");
    CHECK(jnum(e2, "size") == 2);
    cJSON_Delete(o);

    o = call_list("{\"path\":\"dizin\"}");
    CHECK(jok(o));
    CHECK(jbool(o, "is_directory"));
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(o, "entries")) == 3);
    cJSON_Delete(o);

    o = call_list("{\"path\":\"dizin/a.txt\"}");
    CHECK(!jok(o));
    cJSON_Delete(o);

    // write_file klasor yolunu reddeder
    o = call_write("{\"path\":\"dizin\",\"content\":\"x\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "klasor");
    cJSON_Delete(o);
}

static void test_dir_sorting_case_insensitive() {
    // K6: LOCALE_INVARIANT yerine LOCALE_SYSTEM_DEFAULT + NORM_IGNORECASE;
    // beklenti: klasorler once, sonra a.txt < B.txt < Z.txt (harf duyarsiz).
    CreateDirectoryW(wp("siralama").c_str(), NULL);
    CreateDirectoryW(wp("siralama/alt_klasor").c_str(), NULL);
    CHECK(write_raw("siralama/Z.txt", "z"));
    CHECK(write_raw("siralama/a.txt", "a"));
    CHECK(write_raw("siralama/B.txt", "b"));

    cJSON *o = call_list("{\"path\":\"siralama\"}");
    CHECK(jok(o));
    cJSON *arr = cJSON_GetObjectItemCaseSensitive(o, "entries");
    CHECK(cJSON_IsArray(arr));
    CHECK(cJSON_GetArraySize(arr) == 4);
    CHECK_STR(jstr(cJSON_GetArrayItem(arr, 0), "name"), "alt_klasor");
    CHECK_STR(jstr(cJSON_GetArrayItem(arr, 1), "name"), "a.txt");
    CHECK_STR(jstr(cJSON_GetArrayItem(arr, 2), "name"), "B.txt");
    CHECK_STR(jstr(cJSON_GetArrayItem(arr, 3), "name"), "Z.txt");
    cJSON_Delete(o);

    // Bos klasor: hata degil, bos liste.
    CreateDirectoryW(wp("bos_klasor").c_str(), NULL);
    o = call_list("{\"path\":\"bos_klasor\"}");
    CHECK(jok(o));
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(o, "entries")) == 0);
    CHECK(!jbool(o, "truncated"));
    cJSON_Delete(o);
}

static void test_write_requires_read() {
    CHECK(write_raw("koruma.txt", "eski"));
    cJSON *o = call_write("{\"path\":\"koruma.txt\",\"content\":\"yeni\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "read_file");
    CHECK_STR(read_raw_w(wp("koruma.txt")), "eski");
    cJSON_Delete(o);
}

static void test_write_after_read_consecutive() {
    CHECK(write_raw("okunan.txt", "eski"));
    cJSON *o = call_read("{\"path\":\"okunan.txt\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|eski");
    cJSON_Delete(o);

    const std::string yeni = "yeni i\xC3\xA7""erik\n";
    o = call_write("{\"path\":\"okunan.txt\",\"content\":\"yeni i\xC3\xA7""erik\\n\"}");
    CHECK(jok(o));
    CHECK(jnum(o, "bytes") == (double)yeni.size());
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp("okunan.txt")), yeni);

    // Proje karari 2: basarili yazmadan sonra kayit tazelenir -> ardisik yazma
    // serbesttir (eski davranis: ikinci yazma reddediliyordu).
    o = call_write("{\"path\":\"okunan.txt\",\"content\":\"ikinci\"}");
    CHECK(jok(o));
    CHECK(jnum(o, "bytes") == 6);
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp("okunan.txt")), "ikinci");

    o = call_read("{\"path\":\"okunan.txt\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|ikinci");
    cJSON_Delete(o);
}

static void test_write_after_external_change() {
    CHECK(write_raw("degisen.txt", "abc"));
    cJSON *o = call_read("{\"path\":\"degisen.txt\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    CHECK(write_raw("degisen.txt", "abcd")); // boyut degisti
    o = call_write("{\"path\":\"degisen.txt\",\"content\":\"x\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "read_file");
    cJSON_Delete(o);

    // Ayni boyut, farkli icerik, mtime SetFileTime ile sabitlenir: yalniz
    // FNV-1a hash farki yakalar (denetim O8).
    CHECK(write_raw("ayni.txt", "abcdef"));
    FILETIME ft;
    CHECK(mtime_of(wp("ayni.txt"), ft));
    o = call_read("{\"path\":\"ayni.txt\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    CHECK(write_raw("ayni.txt", "abcdeg"));
    CHECK(set_mtime(wp("ayni.txt"), ft));
    o = call_write("{\"path\":\"ayni.txt\",\"content\":\"x\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "read_file");
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp("ayni.txt")), "abcdeg");
}

static void test_new_file_nested() {
    CHECK(!exists_w(wp("yeni")));
    const std::string icerik = "merhaba d\xC3\xBCnya\n";
    cJSON *o = call_write("{\"path\":\"yeni/alt/derin.txt\",\"content\":\"merhaba d\xC3\xBCnya\\n\"}");
    CHECK(jok(o));
    CHECK(jnum(o, "bytes") == (double)icerik.size());
    cJSON_Delete(o);
    CHECK(exists_w(wp("yeni/alt/derin.txt")));
    CHECK_STR(read_raw_w(wp("yeni/alt/derin.txt")), icerik);

    o = call_read("{\"path\":\"yeni/alt/derin.txt\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|merhaba d\xC3\xBCnya");
    cJSON_Delete(o);
}

static void test_turkish_path() {
    const std::string rel = "\xC3\xA7""al\xC4\xB1\xC5\x9Fma/dosya\xC4\xB1\xC4\x9F.txt"; // çalışma/dosyaığ.txt
    CreateDirectoryW(wp("\xC3\xA7""al\xC4\xB1\xC5\x9Fma").c_str(), NULL);
    cJSON *o = call_write("{\"path\":\"" + esc(rel) + "\",\"content\":\"T\xC3\xBCrk\xC3\xA7""e yol\\n\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    CHECK(exists_w(wp(rel)));

    o = call_read("{\"path\":\"" + esc(rel) + "\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|T\xC3\xBCrk\xC3\xA7""e yol");
    cJSON_Delete(o);
}

static void test_turkish_case_registry() {
    // O4/Y-O11: NTFS $UpCase tablosu 'ı' (U+0131) <-> 'I' eslemesini YAPMAZ; bu
    // yuzden harf varyanti senaryosu NTFS'in gercekten katladigi harflerle
    // (ç/ş/ğ/ü/ö) kurulur. 'ı/İ' kanoniklestirmesi ayri testte tutulur.
    const std::string dir_lo = "\xC3\xA7\xC3\xB6z\xC3\xBCm";          // çözüm
    const std::string file_lo = dir_lo + "/dosya.txt";
    const std::string dir_up = "\xC3\x87\xC3\x96Z\xC3\x9C" "M";       // ÇÖZÜM
    const std::string file_up = dir_up + "/DOSYA.TXT";
    CreateDirectoryW(wp(dir_lo).c_str(), NULL);
    CHECK(write_raw(file_lo, "ilk\n"));

    std::string err;
    std::wstring c1, c2;
    CHECK(rasat::fs_canonical_path(wp(file_lo), c1, err));
    CHECK(rasat::fs_canonical_path(wp(file_up), c2, err));
    CHECK_STR(rasat::fs_utf8_from_wide(c1), rasat::fs_utf8_from_wide(c2));
    CHECK_CONTAINS(rasat::fs_utf8_from_wide(c1), "DOSYA.TXT");
    CHECK_CONTAINS(rasat::fs_utf8_from_wide(c1), dir_up);

    cJSON *o = call_read("{\"path\":\"" + esc(file_lo) + "\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|ilk");
    cJSON_Delete(o);

    // Y-O11: bu senaryo artik SKIP'e dusmez; NTFS varyanti gercekten bulur.
    CHECK(exists_w(wp(file_up)));
    o = call_write("{\"path\":\"" + esc(file_up) + "\",\"content\":\"ikinci\\n\"}");
    CHECK(jok(o)); // kanonik anahtar + dosya kimligi eslesmeli
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp(file_lo)), "ikinci\n");

    // Disaridan degisiklik (kucuk harf yolla) sonrasi buyuk harfli yazma reddedilir.
    CHECK(write_raw(file_lo, "disaridan"));
    o = call_write("{\"path\":\"" + esc(file_up) + "\",\"content\":\"ucuncu\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "read_file");
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp(file_lo)), "disaridan");
}

static void test_turkish_i_fold() {
    // Y-O11: 'ı/İ/i -> I' katlamasi NTFS'ten bagimsiz olarak kanonik anahtarda
    // yapilir (veri kaybi yok: ayrim dosya kimligiyle yapilir).
    CreateDirectoryW(wp("i_katlama").c_str(), NULL);
    CHECK(write_raw("i_katlama/dosya\xC4\xB1\xC4\x9F.txt", "abc")); // dosyaığ.txt
    std::wstring c1, c2;
    std::string err;
    CHECK(rasat::fs_canonical_path(wp("i_katlama/dosya\xC4\xB1\xC4\x9F.txt"), c1, err));
    CHECK(rasat::fs_canonical_path(wp("i_katlama/DOSYAI\xC4\x9E.TXT"), c2, err)); // DOSYAIĞ.TXT
    CHECK_STR(rasat::fs_utf8_from_wide(c1), rasat::fs_utf8_from_wide(c2));
    CHECK_CONTAINS(rasat::fs_utf8_from_wide(c1), "DOSYAI\xC4\x9E.TXT");
}

static void test_bad_paths() {
    // Aygit adlari ve bosluklu/uzantili varyantlari (K4).
    CHECK(!resolve_ok("CON"));
    CHECK_CONTAINS(resolve_error("CON"), "cihaz");
    CHECK(!resolve_ok("CON .txt"));
    CHECK(!resolve_ok("NUL   .log"));
    CHECK(!resolve_ok("com1.txt"));
    CHECK(!resolve_ok("COM0"));
    CHECK(!resolve_ok("LPT9.tar.gz"));
    CHECK(!resolve_ok("CONIN$"));
    CHECK(!resolve_ok("CONOUT$"));
    CHECK(!resolve_ok("aux"));
    CHECK(!resolve_ok("prn.txt"));
    CHECK(!resolve_ok("dizin/CON.txt"));

    // Karisik ayracli aygit ad alani (denetim K4-1).
    std::string mixed1;
    mixed1 += '\\';
    mixed1 += '/';
    mixed1 += '.';
    mixed1 += '\\';
    mixed1 += "PhysicalDrive0";
    CHECK(!resolve_ok(mixed1));
    std::string mixed2;
    mixed2 += '/';
    mixed2 += '/';
    mixed2 += '.';
    mixed2 += '\\';
    mixed2 += "CON";
    CHECK(!resolve_ok(mixed2));

    // \\?\ ve \\.\ (kisa ve uzun)
    CHECK(!resolve_ok("\\\\?\\C:\\x"));
    CHECK(!resolve_ok("\\\\.\\PhysicalDrive0"));
    CHECK(!resolve_ok("\\\\."));
    CHECK(!resolve_ok("\\\\?\\"));
    CHECK_CONTAINS(resolve_error("\\\\?\\C:\\x"), "desteklenmiyor");

    // Karisik ayracli \\?\ varyanti (denetim K4-1)
    std::string mixed3;
    mixed3 += '\\';
    mixed3 += '/';
    mixed3 += '?';
    mixed3 += '\\';
    mixed3 += "C:";
    CHECK(!resolve_ok(mixed3));

    // UNC (O5)
    CHECK(!resolve_ok("\\\\198.51.100.1\\share\\x"));
    CHECK(!resolve_ok("//198.51.100.1/share/x"));
    CHECK(!resolve_ok("\\\\localhost\\c$\\windows"));
    CHECK_CONTAINS(resolve_error("\\\\server\\share"), "UNC");

    // ADS (K4-3 / ':' denetimi)
    CHECK(!resolve_ok("a.txt:stream"));
    CHECK_CONTAINS(resolve_error("a.txt:stream"), ":");
    CHECK(!resolve_ok("C:\\tmp\\a.txt::$DATA"));
    CHECK(!resolve_ok("1:"));
    CHECK(!resolve_ok("::"));

    // Bilesen sonunda nokta/bosluk (K4-2)
    CHECK(!resolve_ok("dosya. "));
    CHECK(!resolve_ok("dosya "));
    CHECK(!resolve_ok("dizin/sub./a.txt"));
    CHECK_CONTAINS(resolve_error("dosya. "), "bitemez");

    // Kontrol karakterleri ve yasak karakterler
    std::string ctrl("a");
    ctrl.push_back('\x01');
    ctrl += "b.txt";
    CHECK(!resolve_ok(ctrl));
    CHECK(!resolve_ok("a?b.txt"));
    CHECK(!resolve_ok("a*b.txt"));
    CHECK(!resolve_ok("a|b.txt"));
    CHECK(!resolve_ok("a<b.txt"));
    CHECK(!resolve_ok("a>b.txt"));
    CHECK_CONTAINS(resolve_error("a?b.txt"), "gecersiz karakter");

    // Gecersiz UTF-8 (O7-4): sessizce U+FFFD'ye donusmemeli
    std::string bad_utf8("\xFF\xFEtest.txt");
    CHECK(!resolve_ok(bad_utf8));
    CHECK_CONTAINS(resolve_error(bad_utf8), "UTF-8");
    std::string bad_utf8b("\xC3\x28");
    CHECK(!resolve_ok(bad_utf8b));

    // Surucu-goreli ve ':' onekleri
    CHECK(!resolve_ok("C:foo"));
    CHECK_CONTAINS(resolve_error("C:foo"), "surucu-goreli");
    CHECK(!resolve_ok("1:C:\\x"));

    // Gecerli yollar
    CHECK(resolve_ok("alt/klasor/dosya.txt"));
    CHECK(resolve_ok("."));
    CHECK(resolve_ok(".."));
    CHECK(resolve_ok("C:\\"));

    // Yol cok uzun
    std::string longp(400, 'a');
    CHECK(!resolve_ok(longp));
    CHECK_CONTAINS(resolve_error(longp), "uzun");
}

static void test_root_relative() {
    // O5-2: "\Windows\win.ini" sessizce cwd altina degil, surucu kokune cozulur.
    std::wstring abs;
    std::string err;
    CHECK(rasat::fs_resolve_path(g_ctx.cwd_utf8, "\\Windows\\win.ini", abs, err));
    CHECK(abs.size() >= 3);
    CHECK(abs[1] == L':');
    CHECK(abs[2] == L'\\');
    std::wstring cwdw = rasat::fs_wide_from_utf8(g_ctx.cwd_utf8);
    CHECK(!cwdw.empty() && abs[0] == cwdw[0]);
    CHECK(abs.find(g_root) == std::wstring::npos);
    CHECK_CONTAINS(rasat::fs_utf8_from_wide(abs), "\\Windows\\win.ini");
}

static void test_short_name_registry() {
    // O4-2: 8.3 kisa ad ile once-oku kaydini atlatma denemesi.
    // Kayit KISA adla tutulur; kanonik anahtar uzun ada acilmazsa yazma
    // reddedilir (test bu durumu yakalar). Yazma uzun adla yapilir; boylece
    // dosya adi 8.3 bicimine donusmez.
    CreateDirectoryW(wp("uzun_klasor_adi").c_str(), NULL);
    CHECK(write_raw("uzun_klasor_adi/uzun_dosya_adi.txt", "abc"));

    wchar_t shortbuf[MAX_PATH];
    DWORD sn = GetShortPathNameW(wp("uzun_klasor_adi/uzun_dosya_adi.txt").c_str(), shortbuf,
                                 MAX_PATH);
    std::wstring shortw = (sn > 0 && sn < MAX_PATH) ? std::wstring(shortbuf, sn) : std::wstring();
    std::string short_u8 = rasat::fs_utf8_from_wide(shortw);
    const std::string long_rel = "uzun_klasor_adi/uzun_dosya_adi.txt";
    if (short_u8.empty() || short_u8 == rasat::fs_utf8_from_wide(wp(long_rel))) {
        ++g_skip; // SKIP: 8.3 ad uretimi kapali
        fprintf(stderr, "SKIP: 8.3 kisa ad uretimi yok\n");
        return;
    }

    std::string err;
    std::wstring c1, c2;
    CHECK(rasat::fs_canonical_path(wp(long_rel), c1, err));
    CHECK(rasat::fs_canonical_path(shortw, c2, err));
    CHECK_STR(rasat::fs_utf8_from_wide(c1), rasat::fs_utf8_from_wide(c2));

    cJSON *o = call_read("{\"path\":\"" + esc(short_u8) + "\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|abc");
    cJSON_Delete(o);

    // Uzun adla yazma, kisa adla yapilan okumanin kaydina eslesmeli.
    o = call_write("{\"path\":\"" + esc(long_rel) + "\",\"content\":\"kisa\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp(long_rel)), "kisa");

    // Disaridan degisiklik (uzun ad) sonrasi kisa adla yazma reddedilir.
    CHECK(write_raw(long_rel, "disaridan"));
    o = call_write("{\"path\":\"" + esc(short_u8) + "\",\"content\":\"z\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "read_file");
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp(long_rel)), "disaridan");
}

// cmd /c mklink /J ile junction olusturur (XP/2000'de FSCTL API'si yok).
static bool make_junction(const std::string &link_rel, const std::string &target_rel) {
    std::string link_u8 = rasat::fs_utf8_from_wide(wp(link_rel));
    std::string target_u8 = rasat::fs_utf8_from_wide(wp(target_rel));
    if (link_u8.empty() || target_u8.empty())
        return false;
    if (link_u8.find_first_of(" \t") != std::string::npos ||
        target_u8.find_first_of(" \t") != std::string::npos)
        return false;
    const char *safe = "\\/:abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-";
    if (link_u8.find_first_not_of(safe) != std::string::npos ||
        target_u8.find_first_not_of(safe) != std::string::npos)
        return false;
    std::string cmd = "cmd /c mklink /J \"" + link_u8 + "\" \"" + target_u8 + "\" > NUL 2>&1";
    return system(cmd.c_str()) == 0 && exists_w(wp(link_rel));
}

static void test_junction() {
    // O5-3: junction uzerinden yazma reddedilir; okuma izinli + reparse:true.
    CreateDirectoryW(wp("hedef").c_str(), NULL);
    CHECK(write_raw("hedef/ic.txt", "merhaba"));

    if (!make_junction("baglanti", "hedef")) {
        ++g_skip;
        fprintf(stderr, "SKIP: junction olusturulamadi (mklink /J yok)\n");
        return;
    }

    cJSON *o = call_read("{\"path\":\"baglanti/ic.txt\"}");
    CHECK(jok(o));
    CHECK(jbool(o, "reparse"));
    CHECK_STR(jstr(o, "content"), "1|merhaba");
    cJSON_Delete(o);

    o = call_list("{\"path\":\"baglanti\"}");
    CHECK(jok(o));
    CHECK(jbool(o, "reparse"));
    cJSON_Delete(o);

    o = call_write("{\"path\":\"baglanti/yeni.txt\",\"content\":\"x\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "reparse");
    cJSON_Delete(o);
    CHECK(!exists_w(wp("hedef/yeni.txt")));

    // Y-O10: fs_write_file_atomic dogrudan cagrildiginda da reparse reddedilir
    // (API katmani korumali; yalniz arac katmani degil).
    unsigned long long written = 0;
    std::string werr;
    CHECK(!rasat::fs_write_file_atomic(wp("baglanti/api_yeni.txt"), "x", written, werr));
    CHECK_CONTAINS(werr, "reparse");
    CHECK(written == 0);
    CHECK(!exists_w(wp("hedef/api_yeni.txt")));

    // Reparse olmayan hedef uzerinden normal okuma/yazma calisir.
    o = call_list("{\"path\":\"hedef\"}");
    CHECK(jok(o));
    CHECK(!jbool(o, "reparse"));
    cJSON_Delete(o);
    o = call_read("{\"path\":\"hedef/ic.txt\"}");
    CHECK(jok(o));
    CHECK(!jbool(o, "reparse"));
    cJSON_Delete(o);
    o = call_write("{\"path\":\"hedef/ic.txt\",\"content\":\"guncel\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp("hedef/ic.txt")), "guncel");
}

static void test_cancel_flag() {
    volatile long flag = 0;
    rasat::ToolContext c = g_ctx;
    c.cancel_flag = &flag;

    std::string r = rasat::tool_read_file("{\"path\":\"satirlar.txt\"}", c);
    cJSON *o = parse(r);
    CHECK(jok(o)); // iptal yokken normal
    cJSON_Delete(o);

    flag = 1;
    r = rasat::tool_read_file("{\"path\":\"satirlar.txt\"}", c);
    o = parse(r);
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "iptal");
    cJSON_Delete(o);

    r = rasat::tool_list_dir("{\"path\":\".\"}", c);
    o = parse(r);
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "iptal");
    cJSON_Delete(o);

    r = rasat::tool_write_file("{\"path\":\"iptal.txt\",\"content\":\"x\"}", c);
    o = parse(r);
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "iptal");
    cJSON_Delete(o);
    CHECK(!exists_w(wp("iptal.txt")));

    // fs katmani da bayragi okur
    rasat::FsFileStamp st;
    std::string err;
    CHECK(!rasat::fs_stamp_file(wp("satirlar.txt"), st, err, &flag));
    CHECK_CONTAINS(err, "iptal");
    std::vector<rasat::FsDirEntry> ents;
    bool tr = false;
    CHECK(!rasat::fs_list_directory(g_root, 10, ents, tr, err, &flag));

    flag = 0;
    CHECK(rasat::fs_stamp_file(wp("satirlar.txt"), st, err, &flag));
    CHECK(st.valid);
}

static void test_offset_limit_overflow() {
    CHECK(write_raw("tasma.txt", "1\n2\n3\n"));

    // O7-1: offset + limit - 1 signed overflow (limit guvenli tavana kirpilir)
    cJSON *o = call_read("{\"path\":\"tasma.txt\",\"offset\":1,\"limit\":9223372036854775807}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|1\n2|2\n3|3");
    CHECK(!jbool(o, "truncated"));
    cJSON_Delete(o);

    o = call_read("{\"path\":\"tasma.txt\",\"limit\":1e20}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|1\n2|2\n3|3");
    CHECK(!jbool(o, "truncated"));
    cJSON_Delete(o);

    o = call_read("{\"path\":\"tasma.txt\",\"limit\":1.5}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|1");
    CHECK(jbool(o, "truncated"));
    cJSON_Delete(o);

    o = call_read("{\"path\":\"tasma.txt\",\"offset\":1e20}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "");
    CHECK(jnum(o, "first_line") == 0);
    cJSON_Delete(o);

    o = call_read("{\"path\":\"tasma.txt\",\"offset\":-5,\"limit\":0}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "content"), "1|1");
    CHECK(jbool(o, "truncated"));
    cJSON_Delete(o);
}

static void test_dir_truncation() {
    // Y-O6 / Y-O11: max_entries (500) kirpmasi gercekten tetiklenmeli ve
    // tarama ilk 500 girdiden sonra durmali.
    CreateDirectoryW(wp("cok_dosya").c_str(), NULL);
    int created = 0;
    for (int i = 0; i < 520; ++i) {
        char nm[32];
        snprintf(nm, sizeof nm, "f%03d.txt", i);
        if (write_raw(std::string("cok_dosya/") + nm, "x"))
            ++created;
    }
    CHECK(created == 520);

    cJSON *o = call_list("{\"path\":\"cok_dosya\"}");
    CHECK(jok(o));
    CHECK(jbool(o, "truncated"));
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(o, "entries")) == 500);
    cJSON_Delete(o);
}

static void test_output_budget() {
    std::string big;
    for (int i = 0; i < 200; ++i)
        big += "0123456789012345678901234567890123456789\n";
    CHECK(write_raw("buyuk.txt", big));

    // Y-O7: her satiri 20 kontrol karakteri iceren dosya JSON kacisinda 6x
    // buyur ("\u0007"); butce asildiginda icerik tamamen bosaltilmamali.
    std::string kacisli;
    for (int i = 0; i < 30; ++i) {
        kacisli += "satir";
        for (int k = 0; k < 20; ++k)
            kacisli += "\x07";
        kacisli += "\n";
    }
    CHECK(write_raw("kacisli.txt", kacisli));

    unsigned saved = g_ctx.max_output_bytes;
    g_ctx.max_output_bytes = 400;
    std::string raw = rasat::tool_read_file("{\"path\":\"buyuk.txt\"}", g_ctx);
    std::string raw_list = rasat::tool_list_dir("{\"path\":\"cok_dosya\"}", g_ctx);
    g_ctx.max_output_bytes = 1000;
    std::string raw_kacis = rasat::tool_read_file("{\"path\":\"kacisli.txt\"}", g_ctx);
    g_ctx.max_output_bytes = saved;

    CHECK(raw.size() <= 400);
    cJSON *o = parse(raw);
    CHECK(jok(o));
    CHECK(jbool(o, "truncated"));
    CHECK(jnum(o, "total_lines") == 200); // Y-O5 / Y-O11: gercek satir sayisi
    CHECK(!jstr(o, "content").empty());   // Y-O7: sigacak satirlar atilmamali
    CHECK(jnum(o, "last_line") > 0 && jnum(o, "last_line") < 200);
    cJSON_Delete(o);

    CHECK(raw_list.size() <= 400);
    o = parse(raw_list);
    CHECK(jok(o));
    CHECK(jbool(o, "truncated")); // Y-O11: list_dir butce kirpmasi tetiklendi
    cJSON_Delete(o);

    CHECK(raw_kacis.size() <= 1000);
    o = parse(raw_kacis);
    CHECK(jok(o));
    CHECK_CONTAINS(jstr(o, "content"), "1|satir\x07"); // icerik gercekten donuyor
    CHECK(jstr(o, "content").size() > 100); // Y-O7 kirmizi: eskiden "" donuyordu
    CHECK(jnum(o, "total_lines") == 30);
    CHECK(jnum(o, "last_line") >= 4 && jnum(o, "last_line") < 30);
    CHECK(jbool(o, "truncated"));
    cJSON_Delete(o);
}

static void test_trailing_separator_write() {
    // O6-1: "yeni_klasor/" yetim bos klasor birakmamali.
    cJSON *o = call_write("{\"path\":\"yetim_klasor/\",\"content\":\"x\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "ayrac");
    cJSON_Delete(o);
    CHECK(!exists_w(wp("yetim_klasor")));
}

static void test_arg_key_case_sensitivity() {
    // U2: yalniz tam anahtar adlari kabul edilir.
    cJSON *o = call_read("{\"PATH\":\"satirlar.txt\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "path");
    cJSON_Delete(o);

    o = call_read("{\"Path\":\"satirlar.txt\"}");
    CHECK(!jok(o));
    cJSON_Delete(o);

    o = call_write("{\"path\":\"anahtar.txt\",\"Content\":\"x\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "content");
    cJSON_Delete(o);
    CHECK(!exists_w(wp("anahtar.txt")));

    o = call_list("{\"Path\":\"dizin\"}");
    CHECK(!jok(o));
    cJSON_Delete(o);
}

static void test_invalid_args() {
    std::string r = rasat::tool_read_file("{bozuk", g_ctx);
    cJSON *o = parse(r);
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "JSON");
    cJSON_Delete(o);

    r = rasat::tool_write_file("", g_ctx);
    o = parse(r);
    CHECK(!jok(o));
    cJSON_Delete(o);

    r = rasat::tool_list_dir("null", g_ctx);
    o = parse(r);
    CHECK(!jok(o));
    cJSON_Delete(o);

    r = rasat::tool_read_file("[]", g_ctx);
    o = parse(r);
    CHECK(!jok(o));
    cJSON_Delete(o);

    r = rasat::tool_read_file("{\"path\":\"\"}", g_ctx);
    o = parse(r);
    CHECK(!jok(o));
    cJSON_Delete(o);

    r = rasat::tool_read_file("{\"path\":\"yok/boyle/dosya.txt\"}", g_ctx);
    o = parse(r);
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "bulunamadi");
    cJSON_Delete(o);
}

static void test_long_path_no_crash() {
    std::string longp(400, 'a');
    cJSON *o = call_read("{\"path\":\"" + longp + "\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "uzun");
    cJSON_Delete(o);

    o = call_write("{\"path\":\"" + longp + "\",\"content\":\"x\"}");
    CHECK(!jok(o));
    cJSON_Delete(o);
}

static void test_stamp_identity() {
    CHECK(write_raw("kimlik.txt", "abc"));
    rasat::FsFileStamp st;
    std::string err;
    CHECK(rasat::fs_stamp_file(wp("kimlik.txt"), st, err));
    CHECK(st.valid);
    CHECK(st.size == 3);
    CHECK(st.volume_serial != 0);
    CHECK(st.file_index != 0);

    std::wstring canon;
    CHECK(rasat::fs_canonical_path(wp("kimlik.txt"), canon, err));
    CHECK(!canon.empty());
    CHECK_CONTAINS(rasat::fs_utf8_from_wide(canon), "KIMLIK.TXT");

    // Buyuk harfli ve farkli ayracli yol ayni anahtari verir.
    std::wstring canon2;
    std::string alt = "KIMLIK.TXT";
    CHECK(rasat::fs_canonical_path(wp(alt), canon2, err));
    CHECK_STR(rasat::fs_utf8_from_wide(canon), rasat::fs_utf8_from_wide(canon2));

    // Icerik degisirse hash de degisir.
    CHECK(write_raw("kimlik.txt", "abcd"));
    rasat::FsFileStamp st2;
    CHECK(rasat::fs_stamp_file(wp("kimlik.txt"), st2, err));
    CHECK(st2.hash != st.hash);
    CHECK(st2.size == 4);

    // Eski imza (6 arguman) varsayilan parametrelerle calismaya devam eder.
    rasat::FsReadText rt;
    CHECK(rasat::fs_read_text_file(wp("kimlik.txt"), 1, 10, 0, rt, err));
    CHECK(rt.total_lines == 1);
    CHECK_STR(rt.content, "1|abcd");

    // cwd bos verilirse surec CWD'si kullanilir; mutlak yol etkilenmez.
    std::wstring abs;
    CHECK(rasat::fs_resolve_path("", "C:\\", abs, err));
    CHECK(abs.size() >= 3);
    CHECK(abs[1] == L':');
}

static void test_read_text_file_encoding() {
    // Y-O4: fs_format_slice FsReadText'i sifirladigi icin fs_read_text_file
    // kodlamayi acikca tasimali (varsayilan UTF-8'e dusmemeli).
    rasat::FsReadText rt;
    std::string err;

    CHECK(write_raw("kod_utf16.txt", utf16le_bytes(L"abc\n")));
    CHECK(rasat::fs_read_text_file(wp("kod_utf16.txt"), 1, 10, 0, rt, err));
    CHECK(rt.encoding == rasat::FS_ENC_UTF16LE);
    CHECK_STR(rt.content, "1|abc");

    CHECK(write_raw("kod_utf8.txt", "sade\n"));
    CHECK(rasat::fs_read_text_file(wp("kod_utf8.txt"), 1, 10, 0, rt, err));
    CHECK(rt.encoding == rasat::FS_ENC_UTF8);

    // ANSI: ACP UTF-8 (65001) ise gecersiz bayt cozulemez; bu durum SKIP.
    if (GetACP() == 65001) {
        ++g_skip;
        fprintf(stderr, "SKIP: ACP 65001; ANSI kodlama yolu denenemedi\n");
        return;
    }
    std::string ansi("T");
    ansi.push_back((char)0xE9);
    ansi += "\n";
    CHECK(write_raw("kod_ansi.txt", ansi));
    CHECK(rasat::fs_read_text_file(wp("kod_ansi.txt"), 1, 10, 0, rt, err));
    CHECK(rt.encoding == rasat::FS_ENC_ANSI);
}

static void test_format_slice_total_lines() {
    // Y-O5: bayt butcesi kirptiginda total_lines TAM satir sayisi olmali.
    std::string big;
    for (int i = 0; i < 200; ++i)
        big += "0123456789012345678901234567890123456789\n";
    CHECK(write_raw("satir_sayaci.txt", big));

    rasat::FsReadText rt;
    std::string err;
    CHECK(rasat::fs_read_text_file(wp("satir_sayaci.txt"), 1, 2000, 400, rt, err));
    CHECK(rt.total_lines == 200);
    CHECK(rt.truncated);
    CHECK(!rt.content.empty());
    CHECK(rt.first_line == 1);
    CHECK(rt.last_line > 0 && rt.last_line < 200);

    // Butcesiz okuma da ayni sayiyi verir.
    CHECK(rasat::fs_read_text_file(wp("satir_sayaci.txt"), 1, 2000, 0, rt, err));
    CHECK(rt.total_lines == 200);
    CHECK(!rt.truncated);
}

static void test_bom_ansi_fallback() {
    // Y-U3: UTF-8 BOM + gecersiz UTF-8 -> ANSI yedek yolu BOM baytlarini
    // sessizce silmemeli (tam ham bayt cozulur).
    if (GetACP() == 65001) {
        ++g_skip;
        fprintf(stderr, "SKIP: ACP 65001; ANSI yedek yolu denenemedi\n");
        return;
    }
    std::string raw("\xEF\xBB\xBF");
    raw.push_back((char)0xE9);
    raw += "\n";
    CHECK(write_raw("bom_ansi.txt", raw));

    std::string body = raw.substr(0, raw.size() - 1);
    std::string expected = rasat::fs_utf8_from_wide(acp_to_wide(body));
    CHECK(!expected.empty());

    cJSON *o = call_read("{\"path\":\"bom_ansi.txt\"}");
    CHECK(jok(o));
    CHECK_STR(jstr(o, "encoding"), "ansi");
    CHECK_STR(jstr(o, "content"), "1|" + expected);
    cJSON_Delete(o);
}

static void test_list_dir_errors() {
    // Y-O6: olmayan klasor hata dondurmeli (sessiz bos liste degil).
    std::vector<rasat::FsDirEntry> ents;
    bool tr = true;
    std::string err;
    CHECK(!rasat::fs_list_directory(wp("olmayan_klasor_xyz"), 500, ents, tr, err));
    CHECK_CONTAINS(err, "listelenemedi");
    CHECK(ents.empty());

    CreateDirectoryW(wp("bos_dizin").c_str(), NULL);
    CHECK(rasat::fs_list_directory(wp("bos_dizin"), 500, ents, tr, err));
    CHECK(ents.empty());
    CHECK(!tr);
}

static void test_device_name_ascii_fold() {
    // Y-O9: aygit adi denetimi ASCII buyutme ile yapilmali. 'ı' (U+0131) 'I'ya
    // katlanirsa gecerli "conın$" adi yanlislikla CONIN$ sayilir; ayrica
    // LCMapStringW basarisiz oldugunda denetim fail-open kalmamali.
    CHECK(!resolve_ok("CONIN$"));
    CHECK(!resolve_ok("conin$.txt"));
    CHECK(!resolve_ok("con"));
    CHECK(resolve_ok("con\xC4\xB1n$.txt")); // conın$.txt gecerli dosya adi
}

static void test_remove_tree_reparse() {
    // Y-U5: remove_tree junction icine girmemeli (hedef agac korunur).
    CreateDirectoryW(wp("rt_hedef").c_str(), NULL);
    CHECK(write_raw("rt_hedef/marker.txt", "korun"));
    CreateDirectoryW(wp("rt_ic").c_str(), NULL);
    if (!make_junction("rt_ic/baglanti", "rt_hedef")) {
        ++g_skip;
        fprintf(stderr, "SKIP: junction olusturulamadi (remove_tree testi)\n");
        return;
    }
    remove_tree(wp("rt_ic"));
    CHECK(!exists_w(wp("rt_ic")));
    CHECK(exists_w(wp("rt_hedef/marker.txt")));
    CHECK_STR(read_raw_w(wp("rt_hedef/marker.txt")), "korun");
}

static void test_long_dir_write() {
    // Y-U4: gecici dosya adi (~26 bayt) MAX_PATH'i tasirmamali. Hedef:
    // klasor yolu 235 karakter (dosya 241, gecici dosya <= 255).
    const size_t base = g_root.size() + 1; // g_root + "\"
    if (base >= 235) {
        ++g_skip;
        fprintf(stderr, "SKIP: gecici klasor yolu cok uzun (uzun yol testi)\n");
        return;
    }
    const size_t dlen = 235 - base;
    if (dlen < 1 || dlen > 200) {
        ++g_skip;
        fprintf(stderr, "SKIP: uzun klasor adi uretilemedi\n");
        return;
    }
    const std::string dirname(dlen, 'd');
    const std::string rel = dirname + "/a.txt";
    cJSON *o = call_write("{\"path\":\"" + rel + "\",\"content\":\"x\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    CHECK(exists_w(wp(rel)));
    CHECK_STR(read_raw_w(wp(rel)), "x");
}

static void test_registry_limits() {
    // Y-O8: kilit RAII + map/order tutarliligi (512 anahtar FIFO siniri).
    rasat::FileReadRegistry reg;
    rasat::FsFileStamp st;
    st.valid = true;
    st.size = 3;
    st.hash = 7;
    for (int i = 0; i < 600; ++i) {
        char nm[32];
        snprintf(nm, sizeof nm, "k%03d.txt", i);
        reg.remember(g_root + L"\\" + rasat::fs_wide_from_utf8(nm), st);
    }
    CHECK(!reg.matches(g_root + L"\\k000.txt", st)); // en eski tahliye edildi
    CHECK(reg.matches(g_root + L"\\k599.txt", st));
    reg.erase(g_root + L"\\k599.txt");
    CHECK(!reg.matches(g_root + L"\\k599.txt", st));
    reg.clear();
    CHECK(!reg.matches(g_root + L"\\k598.txt", st));
}

static void test_session_reset() {
    // Y-U5: yeni oturum okuma kaydini sifirlar; yazma yine once-okuma ister.
    CHECK(write_raw("oturum.txt", "abc"));
    cJSON *o = call_read("{\"path\":\"oturum.txt\"}");
    CHECK(jok(o));
    cJSON_Delete(o);

    o = call_write("{\"path\":\"oturum.txt\",\"content\":\"x\"}");
    CHECK(jok(o));
    cJSON_Delete(o);

    rasat::tool_files_reset_session();
    o = call_write("{\"path\":\"oturum.txt\",\"content\":\"y\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "read_file");
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp("oturum.txt")), "x");
}

static void test_short_parent_canonical() {
    // XP/2000 VM bulgusu: %TEMP% kisa adli (C:\DOCUME~1\...). Henuz olmayan dosyanin
    // kanonik anahtari, kisa ve uzun ust klasorle ayni olmali; aksi halde dosya
    // olusmadan once/sonra anahtar degisir.
    CreateDirectoryW(wp("uzun_ust_klasor_adi").c_str(), NULL);
    wchar_t shortbuf[MAX_PATH];
    DWORD sn = GetShortPathNameW(wp("uzun_ust_klasor_adi").c_str(), shortbuf, MAX_PATH);
    std::wstring shortdir = (sn > 0 && sn < MAX_PATH) ? std::wstring(shortbuf, sn) : std::wstring();
    if (shortdir.empty() || shortdir == wp("uzun_ust_klasor_adi")) {
        ++g_skip;
        fprintf(stderr, "SKIP: 8.3 kisa ad uretimi yok (kisa ust klasor testi)\n");
        return;
    }
    std::string err;
    std::wstring c_long, c_short;
    CHECK(rasat::fs_canonical_path(wp("uzun_ust_klasor_adi/yeni_dosya.txt"), c_long, err));
    CHECK(rasat::fs_canonical_path(shortdir + L"\\yeni_dosya.txt", c_short, err));
    CHECK_STR(rasat::fs_utf8_from_wide(c_short), rasat::fs_utf8_from_wide(c_long));
    // Iki seviye olmayan alt klasor.
    CHECK(rasat::fs_canonical_path(wp("uzun_ust_klasor_adi/yok/yeni.txt"), c_long, err));
    CHECK(rasat::fs_canonical_path(shortdir + L"\\yok\\yeni.txt", c_short, err));
    CHECK_STR(rasat::fs_utf8_from_wide(c_short), rasat::fs_utf8_from_wide(c_long));
    // Olusturulduktan sonra anahtar degismemeli.
    std::wstring before = c_short;
    CHECK(write_raw("uzun_ust_klasor_adi/yok/yeni.txt", "x"));
    CHECK(rasat::fs_canonical_path(shortdir + L"\\yok\\yeni.txt", c_short, err));
    CHECK_STR(rasat::fs_utf8_from_wide(c_short), rasat::fs_utf8_from_wide(before));
}

static void test_nul_escape_rejected() {
    // W-L: "\u0000" cJSON'da C dizesini keser; icerik/yol sessizce kirpilmamali.
    CHECK(write_raw("sifir.txt", "abc"));
    cJSON *o = call_read("{\"path\":\"sifir.txt\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    o = call_write("{\"path\":\"sifir.txt\",\"content\":\"once\\u0000sonra\"}");
    CHECK(!jok(o));
    CHECK_CONTAINS(jstr(o, "error"), "NUL");
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp("sifir.txt")), "abc");
    o = call_read("{\"path\":\"sifir.txt\\u0000.exe\"}");
    CHECK(!jok(o));
    cJSON_Delete(o);
    o = call_list("{\"path\":\".\\u0000x\"}");
    CHECK(!jok(o));
    cJSON_Delete(o);
    // Kacisli ters bolu + "u0000" metni NUL degildir: aynen yazilir.
    o = call_write("{\"path\":\"sifir.txt\",\"content\":\"a\\\\u0000b\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp("sifir.txt")), "a\\u0000b");
    // r6 R6-K1: gecersiz \u kacisi (cJSON parse_hex4 -> 0 -> NUL) ve ham NUL.
    CHECK(write_raw("sifir.txt", "abc"));
    const char *bad[] = {
        "{\"path\":\"sifir.txt\",\"content\":\"once\\u000gsonra\"}",
        "{\"path\":\"sifir.txt\",\"content\":\"ikinci\\uZZZZson\"}",
        "{\"path\":\"sifir.txt\",\"content\":\"kisa\\u00\"}",
    };
    // Her denemeden once okuma kapisi acilir: red yalniz kacis korumasindan gelmeli.
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        o = call_read("{\"path\":\"sifir.txt\"}");
        CHECK(jok(o));
        cJSON_Delete(o);
        o = call_write(bad[i]);
        CHECK(!jok(o));
        CHECK_CONTAINS(jstr(o, "error"), "NUL");
        cJSON_Delete(o);
    }
    o = call_read("{\"path\":\"sifir.txt\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    o = call_write(std::string("{\"path\":\"sifir.txt\",\"content\":\"raw\"}") + std::string(1, '\0') + "kuyruk");
    CHECK(!jok(o));
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp("sifir.txt")), "abc");
    o = call_read("{\"path\":\"sifir.txt\\u000g.exe\"}");
    CHECK(!jok(o));
    cJSON_Delete(o);
    o = call_list("{\"path\":\".\\u000g_x\"}");
    CHECK(!jok(o));
    cJSON_Delete(o);
    // Gecerli \u kacisi (Turkce harf) etkilenmez (yazmadan once okuma kapisi).
    o = call_read("{\"path\":\"sifir.txt\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    o = call_write("{\"path\":\"sifir.txt\",\"content\":\"\\u00e7ay\"}");
    CHECK(jok(o));
    cJSON_Delete(o);
    CHECK_STR(read_raw_w(wp("sifir.txt")), "\xC3\xA7" "ay");
}

static void test_dir_budget_long_names() {
    // R6-O3: uzun adli (>=139 karakter) cok dosyada dir_result ikili aramayla
    // butceye sigan en buyuk girdi sayisini dondurmeli (bos "entries":[] degil).
    CreateDirectoryW(wp("u").c_str(), NULL);
    const std::string prefix(132, 'x'); // 132 + "_000.txt" (8) = 140 karakter
    int created = 0;
    for (int i = 0; i < 350; ++i) {
        char tail[16];
        snprintf(tail, sizeof tail, "_%03d.txt", i);
        if (write_raw("u/" + prefix + tail, "a"))
            ++created;
    }
    CHECK(created == 350);

    // Varsayilan butce (32768): ~170 girdi rahatca sigar.
    std::string raw_def = rasat::tool_list_dir("{\"path\":\"u\"}", g_ctx);
    CHECK(raw_def.size() <= g_ctx.max_output_bytes);
    cJSON *o = parse(raw_def);
    CHECK(jok(o));
    CHECK(jbool(o, "truncated"));
    cJSON *arr = cJSON_GetObjectItemCaseSensitive(o, "entries");
    CHECK(cJSON_IsArray(arr));
    CHECK(cJSON_GetArraySize(arr) >= 100);
    cJSON_Delete(o);

    // Kucuk butce (1000): 3+ girdi sigar.
    unsigned saved = g_ctx.max_output_bytes;
    g_ctx.max_output_bytes = 1000;
    std::string raw_sm = rasat::tool_list_dir("{\"path\":\"u\"}", g_ctx);
    g_ctx.max_output_bytes = saved;
    CHECK(raw_sm.size() <= 1000);
    o = parse(raw_sm);
    CHECK(jok(o));
    CHECK(jbool(o, "truncated"));
    arr = cJSON_GetObjectItemCaseSensitive(o, "entries");
    CHECK(cJSON_IsArray(arr));
    CHECK(cJSON_GetArraySize(arr) >= 3);
    cJSON_Delete(o);
}

static void test_reparse_fail_closed() {
    // R6-O5: fs_check_reparse X:\ biciminde olmayan yolda fail-closed (false + hata);
    // fs_write_file_atomic dogrudan cagrida \\?\ veya goreli yolla junction'a yazamaz.
    rasat::FsPathFlags flags;
    std::string err;
    CHECK(!rasat::fs_check_reparse(L"", flags, err));
    CHECK(!err.empty());
    err.clear();
    CHECK(!rasat::fs_check_reparse(L"goreli\\dosya.txt", flags, err));
    CHECK(!err.empty());
    err.clear();
    CHECK(!rasat::fs_check_reparse(L"C:goreli.txt", flags, err));
    CHECK(!err.empty());
    err.clear();
    CHECK(!rasat::fs_check_reparse(L"\\\\server\\share\\x.txt", flags, err));
    CHECK(!err.empty());
    err.clear();
    CHECK(!rasat::fs_check_reparse(L"\\\\?\\" + wp("satirlar.txt"), flags, err));
    CHECK(!err.empty());

    CreateDirectoryW(wp("j_r6_hedef").c_str(), NULL);
    if (!make_junction("j_r6_link", "j_r6_hedef")) {
        ++g_skip;
        fprintf(stderr, "SKIP: junction olusturulamadi (R6-O5 testi)\n");
        return;
    }

    const std::wstring ext_j = L"\\\\?\\" + wp("j_r6_link/bypass.txt");
    err.clear();
    CHECK(!rasat::fs_check_reparse(ext_j, flags, err));
    CHECK(!err.empty());

    unsigned long long written = 0;
    std::string werr;
    CHECK(!rasat::fs_write_file_atomic(ext_j, "pwned", written, werr));
    CHECK(!werr.empty());
    CHECK(written == 0);
    CHECK(!exists_w(wp("j_r6_hedef/bypass.txt")));

    // Goreli yolla dogrudan fs_write_file_atomic de junction icine yazamaz.
    wchar_t old_cwd[MAX_PATH];
    DWORD cn = GetCurrentDirectoryW(MAX_PATH, old_cwd);
    CHECK(cn > 0 && cn < MAX_PATH);
    if (cn > 0 && cn < MAX_PATH && SetCurrentDirectoryW(g_root.c_str())) {
        written = 0;
        werr.clear();
        CHECK(!rasat::fs_write_file_atomic(L"j_r6_link\\rel_bypass.txt", "pwned", written, werr));
        CHECK(!werr.empty());
        CHECK(written == 0);
        CHECK(!exists_w(wp("j_r6_hedef/rel_bypass.txt")));
        SetCurrentDirectoryW(old_cwd);
    }
}

static void test_utf8_strict_wide_and_cwd() {
    // R6-U1: fs_wide_from_utf8 gecersiz UTF-8'de bos doner; fs_resolve_path bozuk cwd'yi reddeder.
    CHECK(rasat::fs_wide_from_utf8("\xFF\xFE").empty());
    CHECK(rasat::fs_wide_from_utf8("\xC3\x28").empty());
    CHECK(rasat::fs_wide_from_utf8("\xE0\x80\xAF").empty());
    CHECK(rasat::fs_wide_from_utf8("\xED\xA0\x80").empty());
    CHECK(!rasat::fs_wide_from_utf8("T\xC3\xBCrk\xC3\xA7" "e").empty());

    std::wstring abs;
    std::string err;
    CHECK(!rasat::fs_resolve_path("C:\\temp\\\xE7", "a.txt", abs, err));
    CHECK(abs.empty());
    CHECK_CONTAINS(err, "UTF-8");

    err.clear();
    CHECK(!rasat::fs_resolve_path("\xFF\xFE", "a.txt", abs, err));
    CHECK(abs.empty());
    CHECK_CONTAINS(err, "UTF-8");
}

static void test_superscript_devices_and_small_read_budget() {
    // R6-U4 (1): COM/LPT + ust indis 1/2/3 (U+00B9/U+00B2/U+00B3) cihaz adi sayilir.
    CHECK(!resolve_ok("COM\xC2\xB9"));
    CHECK_CONTAINS(resolve_error("COM\xC2\xB9"), "cihaz");
    CHECK(!resolve_ok("com\xC2\xB2"));
    CHECK(!resolve_ok("Com\xC2\xB3.log"));
    CHECK(!resolve_ok("LPT\xC2\xB9"));
    CHECK(!resolve_ok("lpt\xC2\xB2.txt"));
    CHECK_CONTAINS(resolve_error("lpt\xC2\xB2.txt"), "cihaz");
    CHECK(!resolve_ok("Lpt\xC2\xB3   .tar.gz"));
    CHECK(!resolve_ok("dizin/COM\xC2\xB9"));
    // Cihaz olmayan benzer adlar kabul edilir.
    CHECK(resolve_ok("COM\xC2\xB0.txt"));
    CHECK(resolve_ok("COM\xC2\xB9\xC2\xB9.txt"));
    CHECK(resolve_ok("CON\xC2\xB9.txt"));

    // R6-U4 (2): read_text_result sabit 64 B tavanina takilmaz; budget=350'de 2+ satir doner.
    std::string lines5;
    for (int i = 0; i < 5; ++i)
        lines5 += "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"; // 35 karakter -> "1|..." = 37 B
    CHECK(write_raw("b350.txt", lines5));
    unsigned saved = g_ctx.max_output_bytes;
    g_ctx.max_output_bytes = 350;
    std::string raw = rasat::tool_read_file("{\"path\":\"b350.txt\"}", g_ctx);
    g_ctx.max_output_bytes = saved;
    CHECK(raw.size() <= 350);
    cJSON *o = parse(raw);
    CHECK(jok(o));
    CHECK(jnum(o, "total_lines") == 5);
    CHECK(jnum(o, "first_line") == 1);
    CHECK(jnum(o, "last_line") >= 2);
    CHECK(jbool(o, "truncated"));
    cJSON_Delete(o);
}

// v0.0.5 (r12-r15 TAHMIN: okuma TOCTOU penceresi) — fs_read_file_checked:
// yol denetiminden SONRA tek handle uzerinden dogrulama + okuma. Sert bag,
// reparse noktasi, klasor ve boyut asimi reddedilir; normal dosya okunur.
// Junction/symlink testleri yalniz worktree'nin build\ klasoru altinda kurulur.
static std::wstring build_scratch_dir(const char *tag) {
    wchar_t cur[MAX_PATH + 1];
    DWORD cn = GetCurrentDirectoryW(MAX_PATH, cur);
    if (cn == 0 || cn >= MAX_PATH)
        return std::wstring();
    const std::wstring cwd(cur, cn);
    const std::wstring build = cwd + L"\\build";
    CreateDirectoryW(build.c_str(), NULL);
    const std::wstring dir = build + L"\\v5_io5_" + rasat::fs_wide_from_utf8(tag);
    CreateDirectoryW(dir.c_str(), NULL);
    return dir;
}

static bool make_hardlink_w(const std::wstring &link, const std::wstring &target) {
    return CreateHardLinkW(link.c_str(), target.c_str(), NULL) != FALSE;
}

// Dosya sembolik baglantisi: CreateSymbolicLinkW yalniz Vista+ kutuphanesinde var;
// GetProcAddress ile aranir (XP'de yok -> false -> SKIP). Ayricalik yoksa da false.
static bool make_file_symlink_w(const std::wstring &link, const std::wstring &target) {
    typedef BOOLEAN(WINAPI * CreateSymlinkW_t)(LPCWSTR, LPCWSTR, DWORD);
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    if (k == NULL)
        return false;
    CreateSymlinkW_t fn = (CreateSymlinkW_t)(void *)GetProcAddress(k, "CreateSymbolicLinkW");
    if (fn == NULL)
        return false;
    const DWORD allow_unprivileged = 0x00000002; // SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
    if (fn(link.c_str(), target.c_str(), allow_unprivileged) != FALSE)
        return true;
    return fn(link.c_str(), target.c_str(), 0) != FALSE;
}

static void test_r15_fs_read_file_checked() {
    const std::wstring base = build_scratch_dir("fs_checked");
    if (base.empty()) {
        ++g_skip;
        fprintf(stderr, "SKIP: build klasoru bulunamadi (fs_read_file_checked)\n");
        return;
    }
    std::string err;
    std::string data;
    bool too_large = true;

    // 1. Normal dosya okunur; tam tavan sinirda kabul, kismi icerik donmez.
    CHECK(write_raw_w(base + L"\\ok.txt", "ABCDE"));
    CHECK(rasat::fs_read_file_checked(base + L"\\ok.txt", 5, data, err, &too_large));
    CHECK_STR(data, std::string("ABCDE"));
    CHECK_STR(err, std::string(""));
    CHECK(!too_large);

    too_large = true;
    data = "eski";
    CHECK(!rasat::fs_read_file_checked(base + L"\\ok.txt", 4, data, err, &too_large));
    CHECK_STR(data, std::string(""));
    CHECK(too_large);
    CHECK_CONTAINS(err, "boyut");

    // 2. Bos dosya okunur; olmayan dosya reddedilir.
    CHECK(write_raw_w(base + L"\\bos.txt", std::string()));
    too_large = false;
    CHECK(rasat::fs_read_file_checked(base + L"\\bos.txt", 16, data, err, &too_large));
    CHECK_STR(data, std::string(""));
    CHECK(!too_large);
    CHECK(!rasat::fs_read_file_checked(base + L"\\yok.txt", 16, data, err, &too_large));
    CHECK(!err.empty());

    // 3. Klasor reddedilir (FILE_FLAG_BACKUP_SEMANTICS verilmez), bos/gecersiz
    //    tavan ve gomulu NUL reddedilir.
    CreateDirectoryW((base + L"\\klasor").c_str(), NULL);
    err.clear();
    CHECK(!rasat::fs_read_file_checked(base + L"\\klasor", 16, data, err, &too_large));
    CHECK(!err.empty());
    err.clear();
    CHECK(!rasat::fs_read_file_checked(base + L"\\ok.txt", 0, data, err, 0));
    CHECK(!err.empty());
    err.clear();
    CHECK(!rasat::fs_read_file_checked(std::wstring(), 16, data, err, 0));
    CHECK(!err.empty());
    err.clear();
    std::wstring nul_path = base + L"\\ok.txt";
    nul_path.insert(nul_path.size() - 4, 1, L'\0');
    CHECK(!rasat::fs_read_file_checked(nul_path, 16, data, err, 0));
    CHECK(!err.empty());

    // 4. Sert bag (CreateHardLinkW; XP'de de var) reddedilir. Ayni dosya kaydini
    //    paylasan IKI ad da reddedilir; bag silinince hedef yeniden okunur.
    CHECK(write_raw_w(base + L"\\hedef.txt", "SERT_BAG_ICERIK"));
    DeleteFileW((base + L"\\bag.txt").c_str()); // onceki kosudan kalan bag varsa
    if (make_hardlink_w(base + L"\\bag.txt", base + L"\\hedef.txt")) {
        err.clear();
        CHECK(!rasat::fs_read_file_checked(base + L"\\bag.txt", 64, data, err, 0));
        CHECK_CONTAINS(err, "sert bag");
        err.clear();
        CHECK(!rasat::fs_read_file_checked(base + L"\\hedef.txt", 64, data, err, 0));
        CHECK_CONTAINS(err, "sert bag");
        CHECK(DeleteFileW((base + L"\\bag.txt").c_str()) != FALSE);
        err.clear();
        CHECK(rasat::fs_read_file_checked(base + L"\\hedef.txt", 64, data, err, 0));
        CHECK_STR(data, std::string("SERT_BAG_ICERIK"));
    } else {
        ++g_skip;
        fprintf(stderr, "SKIP: sert bag olusturulamadi (NTFS degil?)\n");
    }

    // 5. Dosya symlink'i (reparse) reddedilir; yetki yoksa SKIP.
    CHECK(write_raw_w(base + L"\\sym_hedef.txt", "SYMLINK_ICERIK"));
    DeleteFileW((base + L"\\bag_sym.txt").c_str()); // onceki kosudan kalan bag varsa
    if (make_file_symlink_w(base + L"\\bag_sym.txt", base + L"\\sym_hedef.txt")) {
        err.clear();
        CHECK(!rasat::fs_read_file_checked(base + L"\\bag_sym.txt", 64, data, err, 0));
        CHECK_CONTAINS(err, "reparse");
        DeleteFileW((base + L"\\bag_sym.txt").c_str());
    } else {
        ++g_skip;
        fprintf(stderr, "SKIP: dosya symlink yetkisi yok (fs_read_file_checked)\n");
    }

    // 6. Uzun (>= MAX_PATH) surucu yolu: 248+ karakterde \\?\ oneki uygulanir.
    {
        std::wstring deep = base;
        bool made = true;
        while (deep.size() < 260) {
            deep += L"\\uzun_klasor_adi_0123456789";
            if (CreateDirectoryW((L"\\\\?\\" + deep).c_str(), NULL) == FALSE &&
                GetFileAttributesW((L"\\\\?\\" + deep).c_str()) == INVALID_FILE_ATTRIBUTES) {
                made = false;
                break;
            }
        }
        const std::wstring long_file = deep + L"\\derin.txt";
        bool wrote = false;
        if (made && deep.size() >= 248) {
            HANDLE h = CreateFileW((L"\\\\?\\" + long_file).c_str(), GENERIC_WRITE, 0, NULL,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD put = 0;
                wrote = WriteFile(h, "DERIN", 5, &put, NULL) != FALSE && put == 5;
                CloseHandle(h);
            }
        }
        if (wrote) {
            err.clear();
            CHECK(rasat::fs_read_file_checked(long_file, 16, data, err, 0));
            CHECK_STR(data, std::string("DERIN"));
        } else {
            ++g_skip;
            fprintf(stderr, "SKIP: uzun yol olusturulamadi\n");
        }
    }
}

int main() {
    wchar_t tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    if (n == 0 || n >= MAX_PATH) {
        fprintf(stderr, "FAIL: GetTempPathW\n");
        return 1;
    }
    char suffix[64];
    snprintf(suffix, sizeof suffix, "rasat_files_%lu_%lu", (unsigned long)GetCurrentProcessId(),
             (unsigned long)GetTickCount());
    g_root = std::wstring(tmp) + rasat::fs_wide_from_utf8(suffix);
    if (!CreateDirectoryW(g_root.c_str(), NULL)) {
        fprintf(stderr, "FAIL: gecici klasor olusturulamadi\n");
        return 1;
    }
    g_ctx.cwd_utf8 = rasat::fs_utf8_from_wide(g_root);
    g_ctx.max_output_bytes = 32768;

    test_line_numbers();
    test_bom_utf8();
    test_utf16le();
    test_ansi_env_independent();
    test_binary_rejected();
    test_bom_branches_binary();
    test_utf32_and_utf16_errors();
    test_directory_mode();
    test_dir_sorting_case_insensitive();
    test_dir_truncation();
    test_write_requires_read();
    test_write_after_read_consecutive();
    test_write_after_external_change();
    test_new_file_nested();
    test_turkish_path();
    test_turkish_case_registry();
    test_turkish_i_fold();
    test_bad_paths();
    test_device_name_ascii_fold();
    test_root_relative();
    test_short_name_registry();
    test_junction();
    test_remove_tree_reparse();
    test_cancel_flag();
    test_offset_limit_overflow();
    test_output_budget();
    test_trailing_separator_write();
    test_arg_key_case_sensitivity();
    test_invalid_args();
    test_long_path_no_crash();
    test_long_dir_write();
    test_stamp_identity();
    test_read_text_file_encoding();
    test_format_slice_total_lines();
    test_bom_ansi_fallback();
    test_list_dir_errors();
    test_registry_limits();
    test_session_reset();
    test_nul_escape_rejected();
    test_short_parent_canonical();
    test_dir_budget_long_names();
    test_reparse_fail_closed();
    test_utf8_strict_wide_and_cwd();
    test_r15_fs_read_file_checked();
    test_superscript_devices_and_small_read_budget();

    remove_tree(g_root);

    printf("%d/%d PASS (%d SKIP)\n", g_pass, g_pass + g_fail, g_skip);
    return g_fail == 0 ? 0 : 1;
}
