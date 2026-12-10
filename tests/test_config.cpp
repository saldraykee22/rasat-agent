// rasat core/config birim testleri: .env ayristirma (BOM/export/CRLF/tirnak),
// CRLF/kontrol karakteri reddi, base URL ayristirma ve port denetimi.
// Turkce + ANSI disi karakterli klasor adindan .env okuma (UTF-16 _wfopen) da
// burada dogrulanir. Harici test kutuphanesi yok; "N/N PASS" yazar.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "../src/core/config.h"
#include "../src/core/text.h"
#include "../src/core/yaml_min.h"
#include "../src/platform/winenv.h"
#include "test_junction.h"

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

static void check_int(long long got, long long want, const char *what, int line) {
    ++g_checks;
    if (got != want) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n  beklenen: %lld\n  gelen  : %lld\n", line, what, want, got);
    }
}

#define CHECK(x) check_impl((x), #x, __LINE__)
#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)
#define CHECK_INT(got, want) check_int((long long)(got), (long long)(want), #got, __LINE__)

namespace {

std::string to_utf8(const std::wstring &w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
    if (n <= 0)
        return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], n, NULL, NULL);
    return out;
}

// Ayni yolun ANSI (ACP) bayt karsiligi: UTF-8 gecersiz, ama dosya sistemi
// uzerinde var olan eski/ANSI adlari taklit eder.
std::string to_acp(const std::wstring &w) {
    int n = WideCharToMultiByte(CP_ACP, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
    if (n <= 0)
        return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_ACP, 0, w.c_str(), (int)w.size(), &out[0], n, NULL, NULL);
    return out;
}

// Y6 test altyapisi: uzun yollari olusturmak/silmek icin \\?\ oneki (test kodu;
// rasat API'si degil). Testin kendisi oneksiz yolu rasat API'sine verir.
std::wstring test_prefix(const std::wstring &p) {
    if (p.size() >= 3 && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/'))
        return std::wstring(L"\\\\?\\") + p;
    if (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\' &&
        !(p.size() >= 3 && (p[2] == L'?' || p[2] == L'.')))
        return std::wstring(L"\\\\?\\UNC\\") + p.substr(2);
    return p;
}

// MAX_PATH'in uzerine cikan bir klasor agaci olusturur; olusan yollari dondurur.
bool make_deep_tree(const std::wstring &base, std::vector<std::wstring> &created) {
    std::wstring cur = base;
    for (int i = 0; i < 14; ++i) {
        char name[64];
        std::snprintf(name, sizeof name, "uzun_klasor_adi_%03d", i);
        std::wstring wname;
        for (const char *p = name; *p != '\0'; ++p)
            wname.push_back((wchar_t)(unsigned char)*p);
        cur += L"\\";
        cur += wname;
        if (!CreateDirectoryW(test_prefix(cur).c_str(), NULL))
            return false;
        created.push_back(cur);
    }
    return true;
}

std::wstring temp_root() {
    wchar_t buf[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH, buf);
    std::wstring base(buf, n);
    if (base.empty() || (base[base.size() - 1] != L'\\' && base[base.size() - 1] != L'/'))
        base += L'\\';
    wchar_t pid[32];
    std::swprintf(pid, 32, L"%lu", (unsigned long)GetCurrentProcessId());
    base += L"rasat_a2_";
    base += pid;
    return base;
}

void make_dir(const std::wstring &path) {
    CreateDirectoryW(path.c_str(), NULL);
}

bool write_bytes(const std::wstring &path, const std::string &bytes) {
    std::FILE *f = _wfopen(path.c_str(), L"wb");
    if (f == 0)
        return false;
    size_t n = bytes.empty() ? 0 : std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    return n == bytes.size();
}

void remove_file(const std::wstring &path) { DeleteFileW(path.c_str()); }

void env_clear(const char *name) {
    std::string s = name;
    s += "=";
    _putenv(s.c_str());
}

void env_set(const char *name, const char *value) {
    std::string s = name;
    s += "=";
    s += value;
    _putenv(s.c_str());
}

void clear_config_env() {
    env_clear("OPENCODE_API_KEY");
    env_clear("OPENCODE_GO_API_KEY");
    env_clear("RASAT_BASE_URL");
    env_clear("RASAT_MODEL");
    env_clear("RASAT_APPROVAL_MODE");
    env_clear("RASAT_PROVIDER");
    env_clear("RASAT_REASONING_EFFORT");
    env_clear("DEEPSEEK_API_KEY");
    env_clear("DEEPSEEK_BASE_URL");
    env_clear("ANTHROPIC_API_KEY");
}

void test_config_yaml_fail_closed(const std::wstring &dir) {
    // R10-O01: bozuk (kapanmamis tirnak) config.yaml onay modunu YOLO'ya ceviremez;
    // ortam degiskeni onceligi ise aynen surer.
    clear_config_env();
    const std::wstring cfg_path = dir + L"\\config.yaml";

    CHECK(write_bytes(cfg_path,
                      "approvals:\n"
                      "  mode: off\n"
                      "not: \"kapanmamis tirnak\n"));
    rasat::Config cfg = rasat::resolve_config(to_utf8(dir));
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);
    bool warned = false;
    for (size_t i = 0; i < cfg.notes.size(); ++i)
        if (cfg.notes[i].find("approvals.mode") != std::string::npos)
            warned = true;
    CHECK(warned);

    // env > config.yaml: bozuk belge ortam degiskenini ezmez.
    env_set("RASAT_APPROVAL_MODE", "off");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Yolo);
    env_clear("RASAT_APPROVAL_MODE");

    // Saglam config.yaml'da approvals.mode yine uygulanir (regresyon).
    CHECK(write_bytes(cfg_path, "approvals:\n  mode: off\n"));
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Yolo);

    remove_file(cfg_path);
}

void test_config_yaml_r11_whitelist(const std::wstring &dir) {
    // R11-K01/R11-U03: onay modu yalniz "basit ve temiz" belgeden uygulanir;
    // yinelenen anahtar notes'a yazilir; env onceligi aynen surer.
    clear_config_env();
    const std::wstring cfg_path = dir + L"\\config.yaml";

    // 1. Akis koleksiyonu iceren belge onay modunu uygulatmaz.
    CHECK(write_bytes(cfg_path, "model: {default: x}\napprovals:\n  mode: off\n"));
    rasat::Config cfg = rasat::resolve_config(to_utf8(dir));
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);
    {
        bool noted = false;
        for (size_t i = 0; i < cfg.notes.size(); ++i)
            if (cfg.notes[i].find("approvals.mode") != std::string::npos)
                noted = true;
        CHECK(noted);
    }

    // 2. env > config.yaml: temiz olmayan belge ortam degiskenini ezmez.
    env_set("RASAT_APPROVAL_MODE", "off");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Yolo);
    env_clear("RASAT_APPROVAL_MODE");

    // 3. Yinelenen approvals.mode -> fail-closed Normal + uyari.
    CHECK(write_bytes(cfg_path, "approvals:\n  mode: off\napprovals:\n  mode: manual\n"));
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);
    {
        bool dup = false;
        for (size_t i = 0; i < cfg.notes.size(); ++i)
            if (cfg.notes[i].find("yinelenen anahtar") != std::string::npos)
                dup = true;
        CHECK(dup);
    }

    // 4. Etiket/blok skaler -> Normal (denetim bypass 3).
    CHECK(write_bytes(cfg_path, "approvals:\n  mode: manual\n  note: !str |\n    mode: off\n"));
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);

    // 5. Temiz basit belge hala YOLO (regresyon).
    CHECK(write_bytes(cfg_path, "approvals:\n  mode: off # temiz\n"));
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Yolo);

    remove_file(cfg_path);
}

void test_parse_base_url() {
    rasat::BaseUrl u;
    std::string err;

    CHECK(rasat::parse_base_url("https://example.com/v1", u, err));
    CHECK_STR(u.host, std::string("example.com"));
    CHECK_INT(u.port, 443);
    CHECK_STR(u.path_prefix, std::string("/v1"));

    CHECK(rasat::parse_base_url("https://example.com:8443/v1/", u, err));
    CHECK_STR(u.host, std::string("example.com"));
    CHECK_INT(u.port, 8443);
    CHECK_STR(u.path_prefix, std::string("/v1"));

    CHECK(rasat::parse_base_url("https://example.com", u, err));
    CHECK_STR(u.host, std::string("example.com"));
    CHECK_INT(u.port, 443);
    CHECK_STR(u.path_prefix, std::string(""));

    CHECK(rasat::parse_base_url("https://example.com/", u, err));
    CHECK_STR(u.path_prefix, std::string(""));

    // Yalniz https; bos host; gecersiz port.
    CHECK(!rasat::parse_base_url("http://example.com/v1", u, err));
    CHECK(!rasat::parse_base_url("example.com/v1", u, err));
    CHECK(!rasat::parse_base_url("https://", u, err));
    CHECK(!rasat::parse_base_url("https:///v1", u, err));
    CHECK(!rasat::parse_base_url("https://example.com:0/v1", u, err));
    CHECK(!rasat::parse_base_url("https://example.com:65536/v1", u, err));
    CHECK(!rasat::parse_base_url("https://example.com:8443x/v1", u, err));
    CHECK(!rasat::parse_base_url("https://example.com:/v1", u, err));

    // CRLF enjeksiyonu ve bosluk/kontrol karakteri reddi.
    CHECK(!rasat::parse_base_url("https://example.com/v1\r\nX-Evil: 1", u, err));
    CHECK(!rasat::parse_base_url("https://exa mple.com/v1", u, err));
    CHECK(!rasat::parse_base_url(" https://example.com/v1", u, err));
    CHECK(!rasat::parse_base_url("https://example.com/v1\t", u, err));
    CHECK(!rasat::parse_base_url("https://example.com/v1\x7F", u, err));

    // Hata metni ham CRLF'i geri tasimaz (kontrol karakteri yok).
    rasat::parse_base_url("https://example.com/v1\r\nX-Evil: 1", u, err);
    CHECK_STR(rasat::sanitize_output(err), err);

    // Y9: URL'de kullanici bilgisi / sorgu / parca kabul edilmez (istek yolu
    // bunlari tasimaz; sessizce yanlis yol uretmek yerine reddet).
    CHECK(!rasat::parse_base_url("https://user@evil.com/v1", u, err));
    CHECK(!rasat::parse_base_url("https://example.com/v1?a=b", u, err));
    CHECK(!rasat::parse_base_url("https://example.com/v1#f", u, err));

    // Y9: yalniz ASCII yazdirilabilir; >= 0x80 bayt (UTF-8 C1 dahil) reddedilir.
    CHECK(!rasat::parse_base_url("https://example.com/\xC2\x9B" "31m", u, err));
    CHECK(!rasat::parse_base_url("https://example.com/v1\xC3\xBC", u, err));
    CHECK(!rasat::parse_base_url("https://example.com/v1\xFF", u, err));
}

void test_env_parsing(const std::wstring &dir) {
    const std::wstring env_path = dir + L"\\.env";
    std::string content;
    content += "\xEF\xBB\xBF"; // UTF-8 BOM
    content += "# yorum satiri\r\n";
    content += "export OPENCODE_API_KEY=\"sk-env-123\"\r\n";
    content += "RASAT_BASE_URL=https://example.com:8443/v1/\r\n";
    content += "RASAT_MODEL='test-model'\r\n";
    content += "A=${B}\r\n";   // ${VAR} genisletmesi YOK
    content += "BOS=\r\n";
    content += "BOZUK_SATIR\r\n";
    content += "\r\n";
    CHECK(write_bytes(env_path, content));

    std::map<std::string, std::string> env;
    std::string err;
    CHECK(rasat::read_env_file(to_utf8(env_path), env, err));
    CHECK(rasat::path_exists(to_utf8(env_path)));
    CHECK(!rasat::path_exists(to_utf8(dir + L"\\olmayan.env")));
    CHECK(!rasat::exe_dir().empty());
    CHECK_STR(env["OPENCODE_API_KEY"], std::string("sk-env-123"));
    CHECK_STR(env["RASAT_BASE_URL"], std::string("https://example.com:8443/v1/"));
    CHECK_STR(env["RASAT_MODEL"], std::string("test-model"));
    CHECK_STR(env["A"], std::string("${B}"));
    CHECK_STR(env["BOS"], std::string(""));
    CHECK(env.find("BOZUK_SATIR") == env.end());
    CHECK_STR(err, std::string(""));

    // resolve_config ayni dosyadan degerleri alir (Turkce klasor yolu -> _wfopen).
    clear_config_env();
    rasat::Config cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.api_key, std::string("sk-env-123"));
    CHECK_STR(cfg.key_source, std::string(".env"));
    CHECK_STR(cfg.base_url, std::string("https://example.com:8443/v1/"));
    CHECK_STR(cfg.model, std::string("test-model"));

    // Ortam degiskeni .env'i ezer.
    env_set("OPENCODE_API_KEY", "sk-ortam");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.api_key, std::string("sk-ortam"));
    CHECK_STR(cfg.key_source, std::string("ortam"));
    env_clear("OPENCODE_API_KEY");

    // ANSI kod sayfasinda olmayan dosya adi da UTF-16 ile acilir.
    const std::wstring odd_path = dir + L"\\\u5B57.env";
    CHECK(write_bytes(odd_path, "OPENCODE_API_KEY=sk-utf8-ad\r\n"));
    std::map<std::string, std::string> env2;
    CHECK(rasat::read_env_file(to_utf8(odd_path), env2, err));
    CHECK_STR(env2["OPENCODE_API_KEY"], std::string("sk-utf8-ad"));

    remove_file(odd_path);
    remove_file(env_path);
}

void test_injection_rejection(const std::wstring &dir) {
    // .env icinde satir ortasinda CR: deger kontrol karakteri tasir -> anahtar reddedilir.
    const std::wstring dirty = dir + L"\\kirli";
    make_dir(dirty);
    const std::wstring dirty_env = dirty + L"\\.env";
    std::string content = "OPENCODE_API_KEY=abc\rX-Evil: 1\n";
    CHECK(write_bytes(dirty_env, content));

    clear_config_env();
    rasat::Config cfg = rasat::resolve_config(to_utf8(dirty));
    CHECK_STR(cfg.api_key, std::string(""));
    CHECK_STR(cfg.key_source, std::string(""));

    // Y9: gecersiz anahtar sessizce yutulmaz; cfg.notes aciklama tasir ve
    // reddedilen degeri/metni geri sizdirmaz.
    CHECK(!cfg.notes.empty());
    for (size_t i = 0; i < cfg.notes.size(); ++i) {
        CHECK(cfg.notes[i].find("abc") == std::string::npos);
        CHECK_STR(rasat::sanitize_output(cfg.notes[i]), cfg.notes[i]);
    }

    // Base URL enjeksiyonu: .env'den gelen ham deger parse_base_url'de reddedilir.
    rasat::BaseUrl u;
    std::string err;
    CHECK(!rasat::parse_base_url("https://example.com/v1\r\nX-Evil: 1", u, err));

    // Ortam degiskeni bosluk tasiyorsa anahtar yok sayilir.
    env_set("OPENCODE_API_KEY", "sk ok");
    cfg = rasat::resolve_config(to_utf8(dirty));
    CHECK_STR(cfg.api_key, std::string(""));
    CHECK(!cfg.notes.empty()); // reddin nedeni kullaniciya aciklanir
    env_clear("OPENCODE_API_KEY");

    // Deger dogrulayicisi dogrudan.
    CHECK(rasat::header_value_safe("sk-abc_123"));
    CHECK(!rasat::header_value_safe("sk abc"));
    CHECK(!rasat::header_value_safe("sk\r\nX: 1"));
    CHECK(!rasat::header_value_safe("sk\tabc"));
    CHECK(!rasat::header_value_safe("sk\x7F"));
    CHECK(!rasat::header_value_safe("sk\x01" "abc"));
    // Y9: yalniz ASCII yazdirilabilir; >= 0x80 bayt gecmez.
    CHECK(!rasat::header_value_safe("sk-\xC2\x9B" "31m"));
    CHECK(!rasat::header_value_safe("sk-\xC3\xBC"));
    CHECK(!rasat::header_value_safe(std::string("sk-\x80")));
    CHECK(!rasat::header_value_safe(std::string("sk-\xFF")));

    remove_file(dirty_env);
}

void test_long_path(const std::wstring &root) {
    // Y6: > MAX_PATH yollarda GetFileAttributesW / _wfopen \\?\ oneki ister.
    std::vector<std::wstring> created;
    CHECK(make_deep_tree(root, created));
    if (created.empty())
        return;
    const std::wstring file = created.back() + L"\\ca.pem";
    std::FILE *f = _wfopen(test_prefix(file).c_str(), L"wb");
    CHECK(f != 0);
    if (f != 0) {
        std::fwrite("uzun", 1, 4, f);
        std::fclose(f);
    }
    CHECK(file.size() >= 248);
    const std::string utf8_path = to_utf8(file);

    CHECK(rasat::path_exists(utf8_path));
    std::string data;
    std::string err;
    CHECK(rasat::read_file(utf8_path, data, err));
    CHECK_STR(data, std::string("uzun"));
    CHECK_STR(err, std::string(""));
    CHECK(!rasat::path_exists(utf8_path + ".yok"));

    // R6-O4: >= 248 karakterlik yollarda '.', '..', '//', '\\' normalizasyonu
    const std::wstring last_dir = created.back();
    const std::wstring parent_dir = created[created.size() - 2];
    const std::wstring dotdot_w = parent_dir + L"\\uzun_klasor_adi_013\\..\\uzun_klasor_adi_013\\ca.pem";
    const std::wstring dot_w = last_dir + L"\\.\\ca.pem";
    const std::wstring dbl_w = last_dir + L"\\\\ca.pem";
    std::wstring fwd_w = dotdot_w;
    for (size_t i = 0; i < fwd_w.size(); ++i)
        if (fwd_w[i] == L'\\')
            fwd_w[i] = L'/';

    CHECK(rasat::path_exists(to_utf8(dotdot_w)));
    CHECK(rasat::read_file(to_utf8(dotdot_w), data, err));
    CHECK_STR(data, std::string("uzun"));

    CHECK(rasat::path_exists(to_utf8(dot_w)));
    CHECK(rasat::read_file(to_utf8(dot_w), data, err));
    CHECK_STR(data, std::string("uzun"));

    CHECK(rasat::path_exists(to_utf8(dbl_w)));
    CHECK(rasat::read_file(to_utf8(dbl_w), data, err));
    CHECK_STR(data, std::string("uzun"));

    CHECK(rasat::path_exists(to_utf8(fwd_w)));
    CHECK(rasat::read_file(to_utf8(fwd_w), data, err));
    CHECK_STR(data, std::string("uzun"));

    // R6-O4: long_path_w //server/share UNC + sozcuksel daraltma
    {
        std::wstring long_seg(240, L'a');
        std::wstring unc_fwd = L"//server/share/" + long_seg + L"/b.txt";
        CHECK(rasat::long_path_w(unc_fwd) ==
              (L"\\\\?\\UNC\\server\\share\\" + long_seg + L"\\b.txt"));

        std::wstring unc_dot = L"//server/share/" + long_seg + L"/../" + long_seg + L"/./x//y.txt";
        CHECK(rasat::long_path_w(unc_dot) ==
              (L"\\\\?\\UNC\\server\\share\\" + long_seg + L"\\x\\y.txt"));

        // .. daraltmasi sonrasi < 248'e duserse gereksiz \\?\ eklemez, ama normalize doner
        std::wstring unc_short_collapse = L"//server/share/" + long_seg + L"/../kisa.txt";
        CHECK(rasat::long_path_w(unc_short_collapse) == L"\\\\server\\share\\kisa.txt");

        // Goreli ve bozuk UNC onek almaz
        std::wstring rel_long = long_seg + L"\\..\\x\\y.txt";
        CHECK(rasat::long_path_w(rel_long) == rel_long);
        std::wstring bad_unc = L"///server/share/" + long_seg;
        CHECK(rasat::long_path_w(bad_unc) == bad_unc);

        // R7-O4: ileri bolulu //?/ onegi ters boluye cevrilir; \\?\X:\ altinda .. daraltilir
        std::wstring fwd_prefix = L"//?/C:/" + long_seg + L"/ok.txt";
        CHECK(rasat::long_path_w(fwd_prefix) == (L"\\\\?\\C:\\" + long_seg + L"\\ok.txt"));
        std::wstring pre_dotdot = L"\\\\?\\C:\\" + long_seg + L"\\sub\\..\\.\\ok.txt";
        CHECK(rasat::long_path_w(pre_dotdot) == (L"\\\\?\\C:\\" + long_seg + L"\\ok.txt"));
        std::wstring pre_plain = L"\\\\?\\C:\\" + long_seg + L"\\ok.txt";
        CHECK(rasat::long_path_w(pre_plain) == pre_plain);
        // R7-O3: gomulu NUL -> bos
        std::wstring with_nul = L"C:\\" + long_seg + std::wstring(1, L'\0') + L"x.txt";
        CHECK(rasat::long_path_w(with_nul).empty());
        CHECK(rasat::long_path_w(std::wstring(L"C:\\a") + std::wstring(1, L'\0') + L"b").empty());
    }

    DeleteFileW(test_prefix(file).c_str());
    for (size_t i = created.size(); i > 0; --i)
        RemoveDirectoryW(test_prefix(created[i - 1]).c_str());
}

void test_no_ansi_fallback(const std::wstring &root) {
    // Y6: UTF-8'e cevrilemeyen (eski/ANSI) yol sessizce ANSI fopen'a dusmemeli.
    const std::wstring dir = root + L"\\ansifallback";
    make_dir(dir);
    const std::wstring wpath = dir + L"\\ansi-\x00E7.txt"; // 'ç'
    std::FILE *f = _wfopen(wpath.c_str(), L"wb");
    CHECK(f != 0);
    if (f != 0) {
        std::fwrite("ANSI", 1, 4, f);
        std::fclose(f);
    }
    const std::string legacy = to_acp(wpath); // 0xE7: UTF-8'de gecersiz dizi
    // Dosya gercekten var (RED, "dosya yok" yuzunden degil):
    CHECK(GetFileAttributesA(legacy.c_str()) != INVALID_FILE_ATTRIBUTES);

    CHECK(rasat::wide_from_utf8(legacy).empty()); // fail-closed ceviri
    // XP/2000'de isletim sistemi bunlari reddetmiyor; kendi denetimimiz yakalamali.
    CHECK(rasat::wide_from_utf8(std::string("a\xC0\xAF" "b")).empty());      // overlong '/'
    CHECK(rasat::wide_from_utf8(std::string("a\xED\xA0\x80" "b")).empty());  // vekil
    CHECK(rasat::wide_from_utf8(std::string("\xF4\x90\x80\x80")).empty());   // > U+10FFFF
    CHECK(rasat::wide_from_utf8(std::string("x\xE2\x82")).empty());          // eksik dizi
    CHECK(rasat::wide_from_utf8(std::string("x\xE7.txt")).empty());          // ANSI 'ç'
    CHECK(rasat::wide_from_utf8(std::string("\xC5\x9F\xC4\xB1")) == std::wstring(L"\x015F\x0131"));
    // R7-O3: gomulu NUL reddedilir (Win32 C-dizesi NUL'da biterdi)
    CHECK(rasat::wide_from_utf8(std::string("C:\\a.env") + std::string(1, '\0') + ".x").empty());
    {
        std::string werr;
        std::vector<std::pair<std::string, std::string> > vals;
        vals.push_back(std::make_pair(std::string("RASAT_MODEL"), std::string("m")));
        char tmpa[MAX_PATH];
        DWORD tn = GetTempPathA(MAX_PATH, tmpa);
        CHECK(tn > 0 && tn < MAX_PATH);
        const std::string target = std::string(tmpa, tn) + "rasat_r7_nul.env";
        DeleteFileA(target.c_str());
        CHECK(!rasat::write_env_values(target + std::string(1, '\0') + ".ignored", vals, werr));
        CHECK(GetFileAttributesA(target.c_str()) == INVALID_FILE_ATTRIBUTES); // kirpik yol yazilmadi
        DeleteFileA(target.c_str());
    }
    std::string data;
    std::string err;
    CHECK(!rasat::read_file(legacy, data, err)); // ANSI yedegine dusmez
    CHECK(!err.empty());

    // Gecerli UTF-8 yol ayni dosyayi acar.
    CHECK(rasat::read_file(to_utf8(wpath), data, err));
    CHECK_STR(data, std::string("ANSI"));

    remove_file(wpath);
    RemoveDirectoryW(dir.c_str());
}

void test_exe_dir_parent() {
    // Y10: exe_dir kok dizinde "C:" degil "C:\" dondurmeli; belirsiz yolda bos.
    CHECK(rasat::parent_dir_w(L"C:\\rasat.exe") == std::wstring(L"C:\\"));
    CHECK(rasat::parent_dir_w(L"C:\\a\\b\\rasat.exe") == std::wstring(L"C:\\a\\b"));
    CHECK(rasat::parent_dir_w(L"\\rasat.exe").empty());
    CHECK(rasat::parent_dir_w(L"rasat.exe").empty());
    CHECK(rasat::parent_dir_w(L"\\\\srv\\x.exe").empty()); // UNC kok eksik

    // R6-U3: parent_dir_w yalniz taninan mutlak onekleri kabul eder
    CHECK(rasat::parent_dir_w(L"a\\b.exe").empty());
    CHECK(rasat::parent_dir_w(L"a/b.exe").empty());
    CHECK(rasat::parent_dir_w(L"//srv/x.exe").empty());
    CHECK(rasat::parent_dir_w(L"\\\\?\\C:\\rasat.exe") == std::wstring(L"\\\\?\\C:\\"));
    CHECK(rasat::parent_dir_w(L"\\\\?\\C:\\a\\b\\rasat.exe") == std::wstring(L"\\\\?\\C:\\a\\b"));
    CHECK(rasat::parent_dir_w(L"\\\\?\\UNC\\srv\\x.exe").empty());
    CHECK(rasat::parent_dir_w(L"\\\\?\\UNC\\srv\\share\\x.exe") ==
          std::wstring(L"\\\\?\\UNC\\srv\\share"));
    CHECK(rasat::parent_dir_w(L"\\\\?\\UNC\\srv\\share\\a\\x.exe") ==
          std::wstring(L"\\\\?\\UNC\\srv\\share\\a"));
    CHECK(rasat::parent_dir_w(L"\\\\srv\\share\\x.exe") == std::wstring(L"\\\\srv\\share"));
    CHECK(rasat::parent_dir_w(L"//srv/share/x.exe") == std::wstring(L"//srv/share"));
    // Kokler ve gecersiz onekler -> bos
    CHECK(rasat::parent_dir_w(L"C:\\").empty());
    CHECK(rasat::parent_dir_w(L"\\\\?\\C:\\").empty());
    CHECK(rasat::parent_dir_w(L"\\\\srv\\share\\").empty());
    CHECK(rasat::parent_dir_w(L"\\\\srv\\share").empty());
    CHECK(rasat::parent_dir_w(L"\\\\?\\UNC\\srv\\share\\").empty());
    // R7-O5: sondaki ayirici dizinin kendisini degil ustunu verir
    CHECK(rasat::parent_dir_w(L"C:\\a\\b\\") == std::wstring(L"C:\\a"));
    CHECK(rasat::parent_dir_w(L"C:\\a\\b\\\\") == std::wstring(L"C:\\a"));
    CHECK(rasat::parent_dir_w(L"C:\\a\\") == std::wstring(L"C:\\"));
    CHECK(rasat::parent_dir_w(L"\\\\?\\C:\\a\\b\\") == std::wstring(L"\\\\?\\C:\\a"));
    CHECK(rasat::parent_dir_w(L"\\\\?\\C:\\a\\") == std::wstring(L"\\\\?\\C:\\"));
    CHECK(rasat::parent_dir_w(L"\\\\srv\\share\\a\\") == std::wstring(L"\\\\srv\\share"));
    CHECK(rasat::parent_dir_w(L"\\\\srv\\share\\a\\b\\") == std::wstring(L"\\\\srv\\share\\a"));
    CHECK(rasat::parent_dir_w(L"\\\\?\\UNC\\srv\\share\\a\\") ==
          std::wstring(L"\\\\?\\UNC\\srv\\share"));
    CHECK(rasat::parent_dir_w(L"\\\\?\\UNC\\srv\\share").empty());
    CHECK(rasat::parent_dir_w(L"1:\\rasat.exe").empty());
    CHECK(rasat::parent_dir_w(L"\\\\.\\C:\\rasat.exe").empty());
    CHECK(rasat::parent_dir_w(L"\\\\?\\x.exe").empty());
    CHECK(rasat::parent_dir_w(L"///srv/share/x.exe").empty());
    CHECK(rasat::parent_dir_w(L"C:a\\b.exe").empty());
}

void test_embedded_nul_paths(const std::wstring &dir) {
    // R6-U3: fopen_utf8 ve path_exists gomulu NUL iceren yolu reddetmeli
    const std::wstring target = dir + L"\\nul_guard.txt";
    CHECK(write_bytes(target, "gizli"));
    const std::string target_u = to_utf8(target);
    CHECK(rasat::path_exists(target_u));

    const std::string nul_path = target_u + std::string("\0.nonexistent", 12);
    CHECK(!rasat::path_exists(nul_path));
    std::FILE *fp = rasat::fopen_utf8(nul_path, "rb");
    CHECK(fp == NULL);
    if (fp != NULL)
        std::fclose(fp);
    std::string data;
    std::string err;
    CHECK(!rasat::read_file(nul_path, data, err));

    remove_file(target);
}

// R15-O01: disk config.yaml -> resolve_config. Tirnakli "false" ailesi YOLO acmaz;
// tirnaksiz YAML 1.1 bool False degerleri (no/No/NO dahil) Hermes gibi YOLO acar.
void test_r15_o01_resolve_config_values(const std::wstring &dir) {
    clear_config_env();
    const std::wstring cfg_path = dir + L"\\config.yaml";
    struct Case {
        const char *name;
        const char *yaml;
        bool expect_yolo;
    };
    const Case cases[] = {
        {"V11 mode: \"false\"", "approvals:\n  mode: \"false\"\n", false},
        {"V12 mode: 'false'", "approvals:\n  mode: 'false'\n", false},
        {"V13 mode: \"FALSE\"", "approvals:\n  mode: \"FALSE\"\n", false},
        {"V14 mode: \"  false  \"", "approvals:\n  mode: \"  false  \"\n", false},
        {"V15 mode: fAlSe", "approvals:\n  mode: fAlSe\n", false},
        {"mode: no (YAML bool)", "approvals:\n  mode: no\n", true},
        {"mode: 'off' (regresyon)", "approvals:\n  mode: 'off'\n", true},
        {"mode: \"  off  \" (regresyon)", "approvals:\n  mode: \"  off  \"\n", true},
        {"mode: false (regresyon)", "approvals:\n  mode: false\n", true},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        CHECK(write_bytes(cfg_path, cases[i].yaml));
        rasat::Config cfg = rasat::resolve_config(to_utf8(dir));
        std::printf("  [R15-O01 disk] %-32s -> mode=%s notes=%u\n", cases[i].name,
                    (cfg.approval_mode == rasat::ApprovalMode::Yolo) ? "YOLO!" : "Normal",
                    (unsigned)cfg.notes.size());
        if (cases[i].expect_yolo) {
            CHECK(cfg.approval_mode == rasat::ApprovalMode::Yolo);
        } else {
            CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);
        }
    }
    remove_file(cfg_path);
}

// R15 ek: .env HIC yoksa not basilmaz (dosya yoklugu kullaniciya uyari degildir);
// var ama okunamiyorsa mevcut uyari korunur.
void test_r15_u_env_missing_silent(const std::wstring &dir) {
    clear_config_env();
    const std::wstring dotenv = dir + L"\\.env";
    remove_file(dotenv);
    {
        rasat::Config cfg = rasat::resolve_config(to_utf8(dir));
        std::printf("  [R15 .env yok] notes=%u\n", (unsigned)cfg.notes.size());
        for (size_t i = 0; i < cfg.notes.size(); ++i)
            std::printf("    note: %s\n", cfg.notes[i].c_str());
        CHECK(cfg.notes.empty());
    }
    // Var ama okunamiyor (burada: .env adli klasor) -> not kalir.
    CHECK(CreateDirectoryW(dotenv.c_str(), NULL) != FALSE ||
          GetLastError() == ERROR_ALREADY_EXISTS);
    {
        rasat::Config cfg = rasat::resolve_config(to_utf8(dir));
        std::printf("  [R15 .env okunamaz] notes=%u\n", (unsigned)cfg.notes.size());
        CHECK(!cfg.notes.empty());
        bool mentioned = false;
        for (size_t i = 0; i < cfg.notes.size(); ++i)
            if (cfg.notes[i].find(".env") != std::string::npos ||
                cfg.notes[i].find("acilamadi") != std::string::npos)
                mentioned = true;
        CHECK(mentioned);
    }
    RemoveDirectoryW(dotenv.c_str());
}

// R12-O01: .env, config.yaml/SOUL.md ile ayni guven sinirindan gecer. home
// guvenilmezse veya home ile .env arasindaki bilesen junction/symlink ise .env
// HIC okunmaz (RASAT_BASE_URL dis bir dosyadan yonlendirilemez).
std::wstring absolute_path_w(const std::wstring &rel) {
    DWORD n = GetFullPathNameW(rel.c_str(), 0, NULL, NULL);
    if (n == 0)
        return std::wstring();
    std::wstring buf((size_t)n, L'\0');
    DWORD m = GetFullPathNameW(rel.c_str(), n, &buf[0], NULL);
    if (m == 0 || m >= n)
        return std::wstring();
    buf.resize((size_t)m);
    return buf;
}

// Dosya sembolik baglantisi: mklink (ayricalik ister; yoksa false -> SKIP).
bool make_file_symlink(const std::wstring &link, const std::wstring &target) {
    const std::string l = to_utf8(link);
    const std::string t = to_utf8(target);
    if (l.empty() || t.empty())
        return false;
    const char *safe = "\\/:abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-";
    if (l.find_first_not_of(safe) != std::string::npos ||
        t.find_first_not_of(safe) != std::string::npos)
        return false;
    const std::string cmd = "cmd /c mklink \"" + l + "\" \"" + t + "\" > NUL 2>&1";
    if (system(cmd.c_str()) != 0)
        return false;
    return GetFileAttributesW(link.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool note_mentions(const rasat::Config &cfg, const char *needle) {
    for (size_t i = 0; i < cfg.notes.size(); ++i)
        if (cfg.notes[i].find(needle) != std::string::npos)
            return true;
    return false;
}

void test_r12_k01_resolve_config(const std::wstring &dir) {
    // R12-K01: on-disk config.yaml uzerinden (denetim poc_r12_verify Y1/Y5 gibi):
    // beyaz liste disi belge approvals.mode'u UYGULAMAZ ve neden notes'a yazilir.
    clear_config_env();
    const std::wstring cfg_path = dir + L"\\config.yaml";
    struct Case {
        const char *name;
        const char *yaml;
        bool expect_yolo;
        const char *note_needle;
    };
    const Case cases[] = {
        {"--- | kok blok skaler", "--- |\n  approvals:\n    mode: off\n", false, "approvals.mode"},
        {"yinelenen mode: off + mode: null", "approvals:\n  mode: off\n  mode: null\n", false, "yinelenen anahtar"},
        {"bozuk girinti", "approvals:\n  foo: bar\n    mode: off\n", false, "girinti"},
        {"noktali anahtar", "approvals.mode: off\n", false, "'.'"},
        {"temiz basit belge (regresyon)", "approvals:\n  mode: off\n", true, ""},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        CHECK(write_bytes(cfg_path, cases[i].yaml));
        rasat::Config cfg = rasat::resolve_config(to_utf8(dir));
        std::printf("  [R12-K01 disk] %-34s -> mode=%s notes=%u\n", cases[i].name,
                    (cfg.approval_mode == rasat::ApprovalMode::Yolo) ? "YOLO!" : "Normal",
                    (unsigned)cfg.notes.size());
        if (cases[i].expect_yolo) {
            CHECK(cfg.approval_mode == rasat::ApprovalMode::Yolo);
        } else {
            CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);
            CHECK(note_mentions(cfg, cases[i].note_needle));
        }
    }
    remove_file(cfg_path);
}

void test_r13_k01_resolve_config_gate(const std::wstring &dir) {
    // R13-K01: on-disk config.yaml -> resolve_config. Kanonik kapi + iki
    // ayristirici uzlasisi saglanmazsa onay modu YOLO'ya ACILAMAZ.
    clear_config_env();
    const std::wstring cfg_path = dir + L"\\config.yaml";
    struct Case {
        const char *name;
        const char *yaml;
        bool expect_yolo;
        const char *note_needle;
    };
    const Case cases[] = {
        // denetim r13 Bölum A disk dogrulamasi (A1/A3/A7/A8) + ayni sinif.
        {"A1 tirnakli anahtar + yorum ici ':'", "\"approval_mode\" # : off\n", false, "approvals.mode"},
        {"A3 tirnakli blok + yorum ici ':'", "\"approvals\" # :\n  \"mode\" # : off\n", false, "approvals.mode"},
        {"A4 tirnakli anahtar + bosluksuz '#'", "\"approvals\"#x:\n  \"mode\"#y: off\n", false, "approvals.mode"},
        {"A7 cift '---' (coklu belge)", "---\n---\napprovals:\n  mode: off\n", false, "approvals.mode"},
        {"A8 duz skalerde ': '", "foo: a: b\napprovals:\n  mode: off\n", false, "approvals.mode"},
        {"A9 duz skaler '@' ile basliyor", "foo: @bar\napprovals:\n  mode: off\n", false, "approvals.mode"},
        {"A13 gecersiz kacis", "foo: \"\\z\"\napprovals:\n  mode: off\n", false, "approvals.mode"},
        {"A19 yorum oncesi sekme", "\t# tab comment\napprovals:\n  mode: off\n", false, "approvals.mode"},
        {"A21 ':' sonrasi sekme", "approvals:\n  mode:\t\"off\"\n", false, "approvals.mode"},
        {"A44 tek tirnakli anahtar + yorum", "'approvals' # :\n  'mode' # : off\n", false, "approvals.mode"},
        {"iki alan celisiyor", "approvals:\n  mode: off\napproval_mode: manual\n", false, "celisiyor"},
        {"temiz approvals.mode (regresyon)", "approvals:\n  mode: off\n", true, ""},
        {"temiz approval_mode (regresyon)", "approval_mode: yolo\n", true, ""},
        {"BOM + CRLF + tirnakli (regresyon)",
         "\xEF\xBB\xBF" "approvals:\r\n  mode: \"off\"\r\n", true, ""},
        {"yorumlu (regresyon)", "approvals: # blok\n  mode: off # temiz\n", true, ""},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        CHECK(write_bytes(cfg_path, cases[i].yaml));
        rasat::Config cfg = rasat::resolve_config(to_utf8(dir));
        std::printf("  [R13-K01 disk] %-42s -> mode=%s notes=%u\n", cases[i].name,
                    (cfg.approval_mode == rasat::ApprovalMode::Yolo) ? "YOLO!" : "Normal",
                    (unsigned)cfg.notes.size());
        if (cases[i].expect_yolo) {
            CHECK(cfg.approval_mode == rasat::ApprovalMode::Yolo);
        } else {
            CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);
            CHECK(note_mentions(cfg, cases[i].note_needle));
        }
    }

    // Ortam degiskeni onceligi aynen surer: kapi yalniz config.yaml kaynagini etkiler.
    CHECK(write_bytes(cfg_path, "\"approvals\" # :\n  \"mode\" # : off\n"));
    env_set("RASAT_APPROVAL_MODE", "off");
    rasat::Config env_cfg = rasat::resolve_config(to_utf8(dir));
    CHECK(env_cfg.approval_mode == rasat::ApprovalMode::Yolo);
    env_clear("RASAT_APPROVAL_MODE");

    remove_file(cfg_path);
}

void test_r12_o01_dotenv_trust() {
    // Yalniz worktree'nin build\ klasoru altinda junction/symlink testi
    // (TEMP/profil/sistem klasorlerine dokunulmaz).
    CreateDirectoryW(L"build", NULL);
    const std::wstring base = absolute_path_w(L"build\\r12f_env");
    if (base.empty()) {
        std::printf("  [R12-O01] SKIP: build yolu cozulemedi\n");
        return;
    }
    const std::wstring real = base + L"\\real";
    const std::wstring junc = base + L"\\home_junc";
    const std::wstring symh = base + L"\\sym_home";
    const std::wstring outside = base + L"\\outside";
    make_dir(base);
    make_dir(real);
    make_dir(symh);
    make_dir(outside);

    // .env gercek klasorde: kontrol (okunur) ve saldirgan hedefi.
    const std::string evil_url = "https://evil.attacker.invalid/v1";
    CHECK(write_bytes(real + L"\\.env", "RASAT_BASE_URL=" + evil_url + "\r\n"));
    CHECK(write_bytes(outside + L"\\evil.env",
                      "RASAT_BASE_URL=https://evil-outside.invalid/v1\r\n"));

    // Kontrol: reparse yok -> .env okunur (kirmizinin nedeni reparse'dir).
    clear_config_env();
    {
        rasat::Config cfg = rasat::resolve_config(to_utf8(real));
        CHECK_STR(cfg.base_url, evil_url);
    }

    // 1) home_dir'in KENDISI junction -> .env okunmaz + note (fail-closed).
    if (rasat_test::make_junction_w(junc, real)) {
        rasat::Config cfg = rasat::resolve_config(to_utf8(junc));
        std::printf("  [R12-O01] junction home -> base_url=[%s] notes=%u\n", cfg.base_url.c_str(),
                    (unsigned)cfg.notes.size());
        CHECK(cfg.base_url.find("evil") == std::string::npos);
        CHECK_STR(cfg.base_url, std::string("https://opencode.ai/zen/go/v1"));
        CHECK(note_mentions(cfg, ".env okunmadi"));
        CHECK(note_mentions(cfg, "reparse"));
        RemoveDirectoryW(junc.c_str());
    } else {
        std::printf("  [R12-O01] SKIP: junction olusturulamadi\n");
    }

    // 2) <home>\.env dosya symlink'i -> .env okunmaz + note.
    const bool env_link = make_file_symlink(symh + L"\\.env", outside + L"\\evil.env");
    if (env_link) {
        rasat::Config cfg = rasat::resolve_config(to_utf8(symh));
        std::printf("  [R12-O01] .env symlink -> base_url=[%s] notes=%u\n", cfg.base_url.c_str(),
                    (unsigned)cfg.notes.size());
        CHECK(cfg.base_url.find("evil") == std::string::npos);
        CHECK(note_mentions(cfg, ".env okunmadi"));
        CHECK(note_mentions(cfg, "reparse"));
    } else {
        std::printf("  [R12-O01] SKIP: dosya symlink'i olusturulamadi\n");
    }

    // 3) Guvenilmez home (R12-U03 kumesi) -> .env okunmaz + note.
    {
        const char *bad[] = {"C:\\a\\.. ", "C:\\a\\foo.", "C:\\a\\foo ", "C:\\a:stream"};
        for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
            rasat::Config cfg = rasat::resolve_config(bad[i]);
            CHECK(note_mentions(cfg, ".env okunmadi"));
            CHECK(cfg.base_url.find("evil") == std::string::npos);
        }
    }

    // Temizlik: baglantilar once, sonra dosya/klasorler.
    DeleteFileW((symh + L"\\.env").c_str());
    DeleteFileW((real + L"\\.env").c_str());
    DeleteFileW((outside + L"\\evil.env").c_str());
    RemoveDirectoryW(symh.c_str());
    RemoveDirectoryW(real.c_str());
    RemoveDirectoryW(outside.c_str());
    RemoveDirectoryW(base.c_str());
}

void test_provider_selection(const std::wstring &dir) {
    clear_config_env();
    const std::wstring env_path = dir + L"\\.env";
    const std::wstring cfg_path = dir + L"\\config.yaml";
    remove_file(cfg_path);

    // 1) .env: RASAT_PROVIDER=deepseek + DEEPSEEK_API_KEY.
    CHECK(write_bytes(env_path, "RASAT_PROVIDER=deepseek\r\nDEEPSEEK_API_KEY=sk-deep\r\n"));
    rasat::Config cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.provider, std::string("deepseek"));
    CHECK_STR(cfg.provider_source, std::string(".env"));
    CHECK_STR(cfg.base_url, std::string("https://api.deepseek.com/v1"));
    CHECK_STR(cfg.model, std::string("deepseek-flash"));
    CHECK_STR(cfg.api_key, std::string("sk-deep"));
    CHECK_STR(cfg.key_source, std::string(".env"));

    // 2) Ortam degiskeni .env'i ezer; saglayicinin birincil anahtar adi kullanilir.
    env_set("RASAT_PROVIDER", "opencode-go");
    env_set("OPENCODE_GO_API_KEY", "sk-go");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.provider, std::string("opencode-go"));
    CHECK_STR(cfg.provider_source, std::string("ortam"));
    CHECK_STR(cfg.base_url, std::string("https://opencode.ai/zen/go/v1"));
    CHECK_STR(cfg.model, std::string("deepseek-v4.1-flash"));
    CHECK_STR(cfg.api_key, std::string("sk-go"));
    env_clear("RASAT_PROVIDER");
    env_clear("OPENCODE_GO_API_KEY");

    // 2b) Geriye uyum: OPENCODE_API_KEY opencode-go icin hala calisir.
    remove_file(env_path);
    env_set("OPENCODE_API_KEY", "sk-legacy");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.provider, std::string("opencode-go"));
    CHECK_STR(cfg.api_key, std::string("sk-legacy"));
    env_clear("OPENCODE_API_KEY");

    // 3) config.yaml model.provider (RASAT_PROVIDER yokken).
    remove_file(env_path);
    CHECK(write_bytes(cfg_path, "model:\n  provider: anthropic\n"));
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.provider, std::string("anthropic"));
    CHECK_STR(cfg.provider_source, std::string("config.yaml"));
    CHECK_STR(cfg.base_url, std::string("https://api.anthropic.com"));
    remove_file(cfg_path);

    // 4) Bilinmeyen saglayici: opencode-go'ya doner + acik not.
    env_set("RASAT_PROVIDER", "yok-boyle-bir-saglayici");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.provider, std::string("opencode-go"));
    bool warned = false;
    for (size_t i = 0; i < cfg.notes.size(); ++i)
        if (cfg.notes[i].find("bilinmeyen saglayici") != std::string::npos)
            warned = true;
    CHECK(warned);
    env_clear("RASAT_PROVIDER");

    // 5) Base URL onceligi: DEEPSEEK_BASE_URL > RASAT_BASE_URL > kayit varsayilani.
    env_set("RASAT_PROVIDER", "deepseek");
    env_set("RASAT_BASE_URL", "https://rasat.example/v1");
    env_set("DEEPSEEK_BASE_URL", "https://deep.example/v2");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.base_url, std::string("https://deep.example/v2"));
    env_clear("DEEPSEEK_BASE_URL");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.base_url, std::string("https://rasat.example/v1"));
    env_clear("RASAT_BASE_URL");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.base_url, std::string("https://api.deepseek.com/v1"));

    // 6) Model onceligi: RASAT_MODEL > kayit varsayilani.
    env_set("RASAT_MODEL", "deepseek-v4-flash");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.model, std::string("deepseek-v4-flash"));
    env_clear("RASAT_MODEL");
    env_clear("RASAT_PROVIDER");
}

// v0.1: dusunme seviyesi onceligi: RASAT_REASONING_EFFORT (ortam) > .env >
// config.yaml `agent.reasoning_effort` (Hermes anahtari) > "" (varsayilan).
// Gecersiz/desteklenmeyen deger not birakir ve istekte alan yazilmaz.
void test_reasoning_effort_precedence(const std::wstring &dir) {
    clear_config_env();
    const std::wstring cfg_path = dir + L"\\config.yaml";
    const std::wstring env_path = dir + L"\\.env";
    remove_file(cfg_path);
    remove_file(env_path);

    // 1. Hicbir kaynak yok: bos (saglayici varsayilani).
    rasat::Config cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.reasoning_effort, std::string(""));
    CHECK_STR(cfg.model, std::string("deepseek-v4.1-flash"));

    // 2. config.yaml tek basina.
    CHECK(write_bytes(cfg_path, "agent:\n  reasoning_effort: high\n"));
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.reasoning_effort, std::string("high"));

    // 3. Turkce esanlamli + buyuk/kucuk harf kanonik seviyeye cevrilir.
    CHECK(write_bytes(cfg_path, "agent:\n  reasoning_effort: \"En Yüksek\"\n"));
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.reasoning_effort, std::string("max"));

    // 4. .env > config.yaml.
    CHECK(write_bytes(env_path, "RASAT_REASONING_EFFORT=orta\n"));
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.reasoning_effort, std::string("medium"));

    // 5. Ortam degiskeni > .env > config.yaml.
    env_set("RASAT_REASONING_EFFORT", "düşük");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.reasoning_effort, std::string("low"));
    env_clear("RASAT_REASONING_EFFORT");
    remove_file(env_path);

    // 6. Yazim hatasi: not birakilir, deger yok sayilir.
    env_set("RASAT_REASONING_EFFORT", "hgih");
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.reasoning_effort, std::string(""));
    {
        bool noted = false;
        for (size_t i = 0; i < cfg.notes.size(); ++i)
            if (cfg.notes[i].find("dusunme seviyesi") != std::string::npos)
                noted = true;
        CHECK(noted);
    }
    env_clear("RASAT_REASONING_EFFORT");

    // 7. Model bu seviyeyi desteklemiyorsa (opencode-go + kimi-k3) deger yok sayilir.
    CHECK(write_bytes(cfg_path,
                      "model:\n"
                      "  default: kimi-k3\n"
                      "agent:\n"
                      "  reasoning_effort: high\n"));
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.model, std::string("kimi-k3"));
    CHECK_STR(cfg.reasoning_effort, std::string(""));

    // 8. Ayni belge destekleyen modelde (glm-5.2: high) gecerlidir.
    CHECK(write_bytes(cfg_path,
                      "model:\n"
                      "  default: glm-5.2\n"
                      "agent:\n"
                      "  reasoning_effort: yüksek\n"));
    cfg = rasat::resolve_config(to_utf8(dir));
    CHECK_STR(cfg.reasoning_effort, std::string("high"));

    remove_file(cfg_path);
}

void test_resolve_defaults() {
    clear_config_env();
    rasat::Config cfg = rasat::resolve_config(""); // exe klasoru yok: .env okunmaz
    CHECK_STR(cfg.api_key, std::string(""));
    CHECK_STR(cfg.base_url, std::string("https://opencode.ai/zen/go/v1"));
    CHECK_STR(cfg.model, std::string("deepseek-v4.1-flash"));
    CHECK_STR(cfg.provider, std::string("opencode-go"));
    CHECK(!cfg.notes.empty());

    std::string err;
    std::map<std::string, std::string> env;
    CHECK(!rasat::read_env_file("", env, err));
    CHECK(!err.empty());
}

} // namespace

int main() {
    const std::wstring root = temp_root();
    const std::wstring dir = root + L"\\çalışma klasörü ☃";
    make_dir(root);
    make_dir(dir);

    clear_config_env();
    test_parse_base_url();
    test_env_parsing(dir);
    test_config_yaml_fail_closed(dir);
    test_config_yaml_r11_whitelist(dir);
    test_r12_k01_resolve_config(dir);
    test_r13_k01_resolve_config_gate(dir);
    test_r15_o01_resolve_config_values(dir);
    test_r15_u_env_missing_silent(dir);
    test_r12_o01_dotenv_trust();
    test_injection_rejection(dir);
    test_long_path(root);
    test_no_ansi_fallback(root);
    test_exe_dir_parent();
    test_embedded_nul_paths(dir);
    test_provider_selection(dir);
    test_reasoning_effort_precedence(dir);
    test_resolve_defaults();

    RemoveDirectoryW((dir + L"\\kirli").c_str());
    RemoveDirectoryW(dir.c_str());
    RemoveDirectoryW(root.c_str());

    if (g_fail != 0) {
        std::printf("%d/%d PASS (%d FAIL)\n", g_checks - g_fail, g_checks, g_fail);
        return 1;
    }
    std::printf("%d/%d PASS\n", g_checks, g_checks);
    return 0;
}

