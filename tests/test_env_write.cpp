// rasat core/config write_env_values birim testleri (v0.0.3).
// Yalniz %TEMP% altinda kendi benzersiz klasorunde calisir ve sonunda temizler.
// Harici test kutuphanesi yok; "N/N PASS" yazar.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "../src/core/config.h"
#include "../src/core/text.h"
#include "../src/platform/winenv.h"

static int g_checks = 0;
static int g_fail = 0;

static void check_impl(bool ok, const char *what, int line) {
    ++g_checks;
    if (!ok) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n", line, what);
    }
}

static void check_str(const std::string &got, const std::string &want, const char *what, int line) {
    ++g_checks;
    if (got != want) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n  beklenen: \"%s\"\n  gelen  : \"%s\"\n", line, what,
                    want.c_str(), got.c_str());
    }
}

#define CHECK(x) check_impl((x), #x, __LINE__)
#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)

namespace {

typedef std::vector<std::pair<std::string, std::string> > EnvPairs;

std::wstring temp_root() {
    wchar_t buf[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH, buf);
    std::wstring base(buf, n);
    if (base.empty() || (base[base.size() - 1] != L'\\' && base[base.size() - 1] != L'/'))
        base += L'\\';
    wchar_t tag[64];
    std::swprintf(tag, 64, L"rasat_envw_%lu_%lu", (unsigned long)GetCurrentProcessId(),
                  (unsigned long)GetTickCount());
    base += tag;
    return base;
}

bool write_raw(const std::wstring &path, const std::string &bytes) {
    std::FILE *f = _wfopen(path.c_str(), L"wb");
    if (f == 0)
        return false;
    size_t n = bytes.empty() ? 0 : std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    return n == bytes.size();
}

bool read_raw(const std::wstring &path, std::string &out) {
    out.clear();
    std::FILE *f = _wfopen(path.c_str(), L"rb");
    if (f == 0)
        return false;
    char buf[4096];
    for (;;) {
        size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n > 0)
            out.append(buf, n);
        if (n < sizeof buf)
            break;
    }
    std::fclose(f);
    return true;
}

size_t count_files_in_dir(const std::wstring &dir) {
    WIN32_FIND_DATAW fd;
    std::wstring pat = dir + L"\\*";
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    size_t count = 0;
    do {
        std::wstring name(fd.cFileName);
        if (name == L"." || name == L"..")
            continue;
        ++count;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return count;
}

void remove_tree(const std::wstring &dir) {
    WIN32_FIND_DATAW fd;
    std::wstring pat = dir + L"\\*";
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name(fd.cFileName);
            if (name == L"." || name == L"..")
                continue;
            std::wstring child = dir + L"\\" + name;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                remove_tree(child);
            } else {
                SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(child.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    SetFileAttributesW(dir.c_str(), FILE_ATTRIBUTE_NORMAL);
    RemoveDirectoryW(dir.c_str());
}

void env_clear(const char *name) {
    std::string s(name);
    s += "=";
    _putenv(s.c_str());
}

void test_new_file_crlf(const std::wstring &root) {
    std::wstring p = root + L"\\new.env";
    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("RASAT_BASE_URL"),
                                  std::string("https://opencode.ai/zen/go/v1")));
    vals.push_back(std::make_pair(std::string("RASAT_MODEL"), std::string("deepseek-v4.1-flash")));
    vals.push_back(std::make_pair(std::string("OPENCODE_API_KEY"), std::string("sk-yeni-001")));

    std::string err;
    CHECK(rasat::write_env_values(rasat::utf8_from_wide(p), vals, err));
    CHECK_STR(err, std::string(""));

    std::string raw;
    CHECK(read_raw(p, raw));
    std::string want = "RASAT_BASE_URL=https://opencode.ai/zen/go/v1\r\n"
                       "RASAT_MODEL=deepseek-v4.1-flash\r\n"
                       "OPENCODE_API_KEY=sk-yeni-001\r\n";
    CHECK_STR(raw, want);

    std::map<std::string, std::string> parsed;
    CHECK(rasat::read_env_file(rasat::utf8_from_wide(p), parsed, err));
    CHECK_STR(parsed["RASAT_BASE_URL"], std::string("https://opencode.ai/zen/go/v1"));
    CHECK_STR(parsed["RASAT_MODEL"], std::string("deepseek-v4.1-flash"));
    CHECK_STR(parsed["OPENCODE_API_KEY"], std::string("sk-yeni-001"));
}

void test_preserve_comments_lf_and_no_trailing_nl(const std::wstring &root) {
    std::wstring p = root + L"\\lf.env";
    std::string orig = "# ust yorum\n"
                       "OTHER=kalir\n"
                       "RASAT_MODEL=eski-model\n"
                       "# alt yorum\n"
                       "LAST_KEY=son"; // sonda LF yok
    CHECK(write_raw(p, orig));

    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("RASAT_MODEL"), std::string("yeni-model")));
    vals.push_back(std::make_pair(std::string("ADDED_KEY"), std::string("eklenen")));

    std::string err;
    CHECK(rasat::write_env_values(rasat::utf8_from_wide(p), vals, err));
    CHECK_STR(err, std::string(""));

    std::string raw;
    CHECK(read_raw(p, raw));
    std::string want = "# ust yorum\n"
                       "OTHER=kalir\n"
                       "RASAT_MODEL=yeni-model\n"
                       "# alt yorum\n"
                       "LAST_KEY=son\n"
                       "ADDED_KEY=eklenen\n";
    CHECK_STR(raw, want);
    CHECK(raw.find('\r') == std::string::npos); // LF korundu
}

void test_export_prefix_and_leading_spaces(const std::wstring &root) {
    std::wstring p = root + L"\\export.env";
    std::string orig = "  export RASAT_MODEL=eski\r\n"
                       "export   OPENCODE_API_KEY=\"sk-old\"\r\n"
                       "# export RASAT_MODEL=yorumda\r\n";
    CHECK(write_raw(p, orig));

    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("RASAT_MODEL"), std::string("yeni-m")));
    vals.push_back(std::make_pair(std::string("OPENCODE_API_KEY"), std::string("sk-new")));

    std::string err;
    CHECK(rasat::write_env_values(rasat::utf8_from_wide(p), vals, err));

    std::string raw;
    CHECK(read_raw(p, raw));
    std::string want = "RASAT_MODEL=yeni-m\r\n"
                       "OPENCODE_API_KEY=sk-new\r\n"
                       "# export RASAT_MODEL=yorumda\r\n";
    CHECK_STR(raw, want);
}

void test_duplicate_keys_and_resolve_consistency(const std::wstring &root) {
    std::wstring dir = root + L"\\dupdir";
    CreateDirectoryW(dir.c_str(), NULL);
    std::wstring p = dir + L"\\.env";
    std::string orig = "# bas\n"
                       "RASAT_MODEL=birinci\n"
                       "OTHER=x\n"
                       "export RASAT_MODEL=ikinci\n"
                       "  RASAT_MODEL = ucuncu\n";
    CHECK(write_raw(p, orig));

    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("RASAT_MODEL"), std::string("son-secim")));

    std::string err;
    CHECK(rasat::write_env_values(rasat::utf8_from_wide(p), vals, err));

    std::string raw;
    CHECK(read_raw(p, raw));
    std::string want = "# bas\n"
                       "RASAT_MODEL=son-secim\n"
                       "OTHER=x\n";
    CHECK_STR(raw, want);

    env_clear("RASAT_MODEL");
    env_clear("RASAT_BASE_URL");
    env_clear("OPENCODE_API_KEY");
    rasat::Config cfg = rasat::resolve_config(rasat::utf8_from_wide(dir));
    CHECK_STR(cfg.model, std::string("son-secim"));
}

void test_bom_preserved(const std::wstring &root) {
    std::wstring p = root + L"\\bom.env";
    std::string orig = "\xEF\xBB\xBF"
                       "# bomlu\r\n"
                       "RASAT_MODEL=eski\r\n";
    CHECK(write_raw(p, orig));

    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("RASAT_MODEL"), std::string("yeni")));
    vals.push_back(std::make_pair(std::string("EXTRA"), std::string("1")));

    std::string err;
    CHECK(rasat::write_env_values(rasat::utf8_from_wide(p), vals, err));

    std::string raw;
    CHECK(read_raw(p, raw));
    std::string want = "\xEF\xBB\xBF"
                       "# bomlu\r\n"
                       "RASAT_MODEL=yeni\r\n"
                       "EXTRA=1\r\n";
    CHECK_STR(raw, want);
}

void test_invalid_inputs_do_not_modify_file(const std::wstring &root) {
    std::wstring p = root + L"\\guard.env";
    std::string orig = "KEEP=dokunulmaz\r\n";
    CHECK(write_raw(p, orig));
    std::string utf8_p = rasat::utf8_from_wide(p);

    // CR iceren deger (gizli deger hata metnine sizmamali)
    {
        EnvPairs vals;
        vals.push_back(std::make_pair(std::string("OK_KEY"), std::string("ok")));
        vals.push_back(std::make_pair(std::string("SECRET_KEY"), std::string("gizli\rdeger")));
        std::string err;
        CHECK(!rasat::write_env_values(utf8_p, vals, err));
        CHECK(!err.empty());
        CHECK(err.find("gizli") == std::string::npos);
        std::string raw;
        CHECK(read_raw(p, raw));
        CHECK_STR(raw, orig);
    }

    // LF iceren deger
    {
        EnvPairs vals;
        vals.push_back(std::make_pair(std::string("SECRET_KEY"), std::string("gizli\nX=1")));
        std::string err;
        CHECK(!rasat::write_env_values(utf8_p, vals, err));
        CHECK(err.find("gizli") == std::string::npos);
        std::string raw;
        CHECK(read_raw(p, raw));
        CHECK_STR(raw, orig);
    }

    // NUL iceren deger
    {
        EnvPairs vals;
        std::string nul_val("gizli", 5);
        nul_val.push_back('\0');
        nul_val += "devam";
        vals.push_back(std::make_pair(std::string("SECRET_KEY"), nul_val));
        std::string err;
        CHECK(!rasat::write_env_values(utf8_p, vals, err));
        CHECK(err.find("gizli") == std::string::npos);
        std::string raw;
        CHECK(read_raw(p, raw));
        CHECK_STR(raw, orig);
    }

    // Gecersiz anahtarlar: kucuk harf, tire, bos, bosluklu, = iceren
    const char *bad_keys[] = {"", "rasat_model", "BAD-KEY", "BAD KEY", "A=B", "A\nB"};
    for (size_t i = 0; i < sizeof(bad_keys) / sizeof(bad_keys[0]); ++i) {
        EnvPairs vals;
        vals.push_back(std::make_pair(std::string(bad_keys[i]), std::string("val")));
        std::string err;
        CHECK(!rasat::write_env_values(utf8_p, vals, err));
        CHECK(!err.empty());
        std::string raw;
        CHECK(read_raw(p, raw));
        CHECK_STR(raw, orig);
    }
}

void test_quoting_roundtrip(const std::wstring &root) {
    std::wstring p = root + L"\\quote.env";
    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("PLAIN"), std::string("duz-deger_123")));
    vals.push_back(std::make_pair(std::string("WITH_SPACE"), std::string("merhaba dunya")));
    vals.push_back(std::make_pair(std::string("WITH_HASH"), std::string("abc#yorumdegil")));
    vals.push_back(std::make_pair(std::string("WITH_BOTH"), std::string("  bas ve # son  ")));
    vals.push_back(std::make_pair(std::string("QUOTED_VAL"), std::string("\"icinde\"")));

    std::string err;
    CHECK(rasat::write_env_values(rasat::utf8_from_wide(p), vals, err));

    std::string raw;
    CHECK(read_raw(p, raw));
    CHECK(raw.find("PLAIN=duz-deger_123\r\n") != std::string::npos);
    CHECK(raw.find("WITH_SPACE=\"merhaba dunya\"\r\n") != std::string::npos);
    CHECK(raw.find("WITH_HASH=\"abc#yorumdegil\"\r\n") != std::string::npos);
    CHECK(raw.find("WITH_BOTH=\"  bas ve # son  \"\r\n") != std::string::npos);

    std::map<std::string, std::string> parsed;
    CHECK(rasat::read_env_file(rasat::utf8_from_wide(p), parsed, err));
    CHECK_STR(parsed["PLAIN"], std::string("duz-deger_123"));
    CHECK_STR(parsed["WITH_SPACE"], std::string("merhaba dunya"));
    CHECK_STR(parsed["WITH_HASH"], std::string("abc#yorumdegil"));
    CHECK_STR(parsed["WITH_BOTH"], std::string("  bas ve # son  "));
    CHECK_STR(parsed["QUOTED_VAL"], std::string("\"icinde\""));
}

void test_turkish_folder_path(const std::wstring &root) {
    std::wstring tr_dir = root + L"\\\u00E7al\u0131\u015Fma klas\u00F6r\u00FC \u011F\u00FC\u015F\u0131\u00F6\u00E7";
    CHECK(CreateDirectoryW(tr_dir.c_str(), NULL) != FALSE);
    std::wstring p = tr_dir + L"\\.env";

    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("RASAT_MODEL"), std::string("deepseek-v4.1-flash")));
    vals.push_back(std::make_pair(std::string("OPENCODE_API_KEY"), std::string("sk-tr-yol")));

    std::string err;
    CHECK(rasat::write_env_values(rasat::utf8_from_wide(p), vals, err));
    CHECK_STR(err, std::string(""));

    env_clear("RASAT_MODEL");
    env_clear("RASAT_BASE_URL");
    env_clear("OPENCODE_API_KEY");
    rasat::Config cfg = rasat::resolve_config(rasat::utf8_from_wide(tr_dir));
    CHECK_STR(cfg.model, std::string("deepseek-v4.1-flash"));
    CHECK_STR(cfg.api_key, std::string("sk-tr-yol"));
    CHECK_STR(cfg.key_source, std::string(".env"));
}

void test_readonly_target_fails_and_cleans_temp(const std::wstring &root) {
    std::wstring ro_dir = root + L"\\ro_test";
    CHECK(CreateDirectoryW(ro_dir.c_str(), NULL) != FALSE);
    std::wstring p = ro_dir + L"\\.env";
    std::string orig = "OPENCODE_API_KEY=sk-eski\r\n";
    CHECK(write_raw(p, orig));
    CHECK(SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);

    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("OPENCODE_API_KEY"),
                                  std::string("sk-gizli-sizmali-degil")));
    std::string err;
    CHECK(!rasat::write_env_values(rasat::utf8_from_wide(p), vals, err));
    CHECK(!err.empty());
    CHECK(err.find("sk-gizli") == std::string::npos);

    // Klasorde yalniz .env kalmali; hicbir gecici dosya artigi kalmamali.
    CHECK(count_files_in_dir(ro_dir) == 1);

    std::string raw;
    CHECK(read_raw(p, raw));
    CHECK_STR(raw, orig);

    SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
}

// O-01: \\?\X:\ onekli yol (onek soyulunca MAX_PATH altinda) yerel yazilabilmeli.
void test_extended_prefix_stripped_when_short(const std::wstring &root) {
    std::wstring p = root + L"\\ext_prefix.env";
    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("OPENCODE_API_KEY"), std::string("sk-ext-onek")));
    std::string err;
    CHECK(rasat::write_env_values(rasat::utf8_from_wide(std::wstring(L"\\\\?\\") + p), vals, err));
    CHECK_STR(err, std::string(""));

    std::string raw;
    CHECK(read_raw(p, raw));
    CHECK_STR(raw, std::string("OPENCODE_API_KEY=sk-ext-onek\r\n"));
}

// O-01: \\?\ onekli ama onek soyulunca MAX_PATH'i asan yol reddedilir (aciklayici mesajla).
void test_extended_prefix_too_long_rejected() {
    std::wstring long_p = L"\\\\?\\C:\\" + std::wstring(270, L'a') + L"\\.env";
    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("OPENCODE_API_KEY"), std::string("sk-uzun-yol")));
    std::string err;
    CHECK(!rasat::write_env_values(rasat::utf8_from_wide(long_p), vals, err));
    CHECK(err.find("MAX_PATH") != std::string::npos);
    CHECK(err.find("sk-uzun") == std::string::npos);
}

// O-01: UNC yollari bilerek yazilamaz; mesaj acik olmali ve dosya sistemine dokunmadan donmeli.
void test_unc_path_rejected_with_clear_message() {
    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("OPENCODE_API_KEY"), std::string("sk-unc-test")));
    const char *unc_paths[] = {
        "\\\\rasat-yok-sunucu\\paylas\\klasor\\.env",
        "\\\\?\\UNC\\rasat-yok-sunucu\\paylas\\klasor\\.env",
    };
    for (size_t i = 0; i < sizeof unc_paths / sizeof unc_paths[0]; ++i) {
        std::string err;
        CHECK(!rasat::write_env_values(unc_paths[i], vals, err));
        CHECK(err.find("UNC") != std::string::npos);
        CHECK(err.find("yerel bir surucuye") != std::string::npos);
        CHECK(err.find("sk-unc") == std::string::npos);
    }
}

// O-01: kurulum penceresinin kaydetmeden once gosterdigi UNC uyarisi (dosya sistemine dokunmaz).
void test_env_path_is_unc_helper() {
    std::string msg;
    CHECK(rasat::env_path_is_unc("\\\\rasat-yok-sunucu\\paylas\\.env", msg));
    CHECK(msg.find("UNC") != std::string::npos);
    CHECK(!rasat::env_path_is_unc("C:\\rasat\\.env", msg));
    CHECK(msg.empty());
    CHECK(!rasat::env_path_is_unc("\\\\?\\C:\\rasat\\.env", msg));
    CHECK(msg.empty());
    // r8 KC-01: kucuk harfli unc etiketi de UNC; \\.\ ve //?/ UNC sayilmaz, yazim reddedilir
    CHECK(rasat::env_path_is_unc("\\\\?\\unc\\rasat-yok-sunucu\\paylas\\.env", msg));
    CHECK(!rasat::env_path_is_unc("\\\\.\\C:\\rasat_yok\\.env", msg));
    CHECK(!rasat::env_path_is_unc("//?/C:/rasat_yok/.env", msg));
    std::vector<std::pair<std::string, std::string> > vals;
    vals.push_back(std::make_pair(std::string("RASAT_MODEL"), std::string("m")));
    std::string err;
    CHECK(!rasat::write_env_values("\\\\.\\C:\\rasat_yok\\.env", vals, err));
    CHECK(err.find("yerel surucu") != std::string::npos);
    CHECK(!rasat::write_env_values("//?/C:/rasat_yok/.env", vals, err));
    CHECK(err.find("yerel surucu") != std::string::npos);
}

// O-01: goreli yol cagri aninda mutlaklastirilmali (kok-goreli, GetFullPathNameW).
void test_relative_path_absolutized(const std::wstring &root) {
    wchar_t old_cwd[MAX_PATH + 1];
    DWORD n = GetCurrentDirectoryW(MAX_PATH + 1, old_cwd);
    CHECK(n > 0 && n <= MAX_PATH);
    CHECK(SetCurrentDirectoryW(root.c_str()) != FALSE);

    EnvPairs vals;
    vals.push_back(std::make_pair(std::string("OPENCODE_API_KEY"), std::string("sk-rel-goreli")));
    std::string err;
    bool ok = rasat::write_env_values("rel_probe.env", vals, err);
    SetCurrentDirectoryW(old_cwd);

    CHECK(ok);
    CHECK_STR(err, std::string(""));
    std::string raw;
    CHECK(read_raw(root + L"\\rel_probe.env", raw));
    CHECK_STR(raw, std::string("OPENCODE_API_KEY=sk-rel-goreli\r\n"));
}

// KC-02: secure_clear buffer'i sifirlar ve dizeyi bosaltir.
void test_secure_clear_zeroes_buffer() {
    std::string s = "sk-gizli-deger-123";
    const char *buf = &s[0];
    size_t n = s.size();
    rasat::secure_clear(s);
    CHECK(s.empty());
    bool all_zero = true;
    for (size_t i = 0; i < n; ++i) {
        if (buf[i] != '\0')
            all_zero = false;
    }
    CHECK(all_zero);
}

} // namespace

int main() {
    std::wstring root = temp_root();
    if (!CreateDirectoryW(root.c_str(), NULL)) {
        std::printf("FAIL: gecici test klasoru olusturulamadi\n");
        return 1;
    }

    test_new_file_crlf(root);
    test_preserve_comments_lf_and_no_trailing_nl(root);
    test_export_prefix_and_leading_spaces(root);
    test_duplicate_keys_and_resolve_consistency(root);
    test_bom_preserved(root);
    test_invalid_inputs_do_not_modify_file(root);
    test_quoting_roundtrip(root);
    test_turkish_folder_path(root);
    test_readonly_target_fails_and_cleans_temp(root);
    test_extended_prefix_stripped_when_short(root);
    test_extended_prefix_too_long_rejected();
    test_unc_path_rejected_with_clear_message();
    test_env_path_is_unc_helper();
    test_relative_path_absolutized(root);
    test_secure_clear_zeroes_buffer();

    remove_tree(root);

    if (g_fail != 0) {
        std::printf("%d/%d PASS (%d FAIL)\n", g_checks - g_fail, g_checks, g_fail);
        return 1;
    }
    std::printf("%d/%d PASS\n", g_checks, g_checks);
    return 0;
}
