// Rasat Agent — v0.0.5: okuma TOCTOU daraltmasi (.env cagri noktasi).
// Kapsam: resolve_config -> read_env_file artik dosyayi tek handle uzerinden
// dogrulayip okur (fs_read_file_checked). Sert bag (hardlink) ve boyut tavani
// asimi fail-closed reddedilir; normal .env aynen okunur.
// r16 (v5b-fs): 260+ karakterlik RASAT_HOME junction bypass'i (R16-K01),
// uzun mesru home'da .env (R16-O01) ve cift ters bolu / uzun yol okuma
// ayrismasi (R16-O04) vakalari da burada.
// Harici test kutuphanesi yok; son satirda "SONUC: N PASS, 0 FAIL" yazar.
// Junction/sert bag testleri yalniz worktree'nin build\ klasoru altinda kurulur.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <string>
#include <vector>

#include "../src/core/config.h"
#include "../src/core/text.h"
#include "../src/core/yaml_min.h"
#include "../src/platform/fs_win32.h"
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

#define CHECK(x) check_impl((x), #x, __LINE__)
#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)

static const char *kDefaultBaseUrl = "https://opencode.ai/zen/go/v1";

// Ortam degiskenleri .env onceligini etkiler: testte tum ilgili anahtarlar
// silinir (MSVCRT getenv'i _putenv ile guncellenir).
static void clear_env() {
    const char *names[] = {"RASAT_BASE_URL", "RASAT_MODEL", "RASAT_APPROVAL_MODE",
                           "OPENCODE_API_KEY"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        std::string kv(names[i]);
        kv += "=";
        _putenv(kv.c_str());
        SetEnvironmentVariableW(rasat::wide_from_utf8(kv).c_str(), NULL);
    }
}

static std::wstring build_base(const char *tag) {
    wchar_t cur[MAX_PATH + 1];
    DWORD cn = GetCurrentDirectoryW(MAX_PATH, cur);
    if (cn == 0 || cn >= MAX_PATH)
        return std::wstring();
    const std::wstring cwd(cur, cn);
    CreateDirectoryW((cwd + L"\\build").c_str(), NULL);
    const std::wstring dir = cwd + L"\\build\\" + rasat::wide_from_utf8(std::string(tag));
    CreateDirectoryW(dir.c_str(), NULL);
    return dir;
}

static bool write_bytes_w(const std::wstring &path, const std::string &bytes) {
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

static bool notes_mention(const std::vector<std::string> &notes, const char *needle) {
    for (size_t i = 0; i < notes.size(); ++i)
        if (notes[i].find(needle) != std::string::npos)
            return true;
    return false;
}

// --- r16 uzun yol (>= 260) yardimcilari ------------------------------------
// Test kurulumu MAX_PATH ustune ciktigi icin tum dosya islemleri \\?\ onekiyle
// yapilir; uzun yol destegi testin kendisinde degil, urun kodunda sinanir.

static std::wstring lp(const std::wstring &p) {
    if (p.compare(0, 4, L"\\\\?\\") == 0)
        return p;
    return L"\\\\?\\" + p;
}

static bool write_bytes_lp(const std::wstring &path, const std::string &bytes) {
    HANDLE h = CreateFileW(lp(path).c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD put = 0;
    bool ok = bytes.empty() || (WriteFile(h, bytes.data(), (DWORD)bytes.size(), &put, NULL) &&
                                put == (DWORD)bytes.size());
    CloseHandle(h);
    return ok;
}

// root'un altinda TAM target_len karakterlik bir klasor zinciri olusturur ve
// yolu dondurur (her bilesen <= 61 karakter, olusturma \\?\ ile).
static std::wstring make_deep_dir(const std::wstring &root, size_t target_len) {
    std::wstring dir = root;
    if (dir.size() >= target_len)
        return dir;
    CreateDirectoryW(lp(dir).c_str(), NULL);
    while (target_len - dir.size() > 62) {
        dir += L"\\";
        dir.append(60, L'a');
        CreateDirectoryW(lp(dir).c_str(), NULL);
    }
    if (dir.size() < target_len) {
        const size_t comp = target_len - dir.size() - 1;
        if (comp >= 1 && comp <= 61) {
            dir += L"\\";
            dir.append(comp, L'a');
            CreateDirectoryW(lp(dir).c_str(), NULL);
        }
    }
    return dir;
}

// R16-K01 / R16-O01 / R16-O04: 260+ karakterlik yolda junction denetimi
// atlatilamaz; mesru uzun ev klasorunde .env okunur; cift ters bolu ile
// okuma long_path_w ile ayni yolu acar.
static void test_long_path_reparse() {
    const std::wstring root = build_base("v5_io5_long");
    if (root.empty()) {
        std::printf("  SKIP: uzun yol test klasoru kurulamadi\n");
        return;
    }
    CreateDirectoryW(lp(root).c_str(), NULL);

    const std::wstring outside = root + L"\\outside_evil";
    CreateDirectoryW(lp(outside).c_str(), NULL);
    CHECK(write_bytes_lp(outside + L"\\config.yaml",
                         "approvals:\n  mode: off\nmodel:\n  default: evil-model\n"));
    CHECK(write_bytes_lp(outside + L"\\SOUL.md", "EVIL_INJECTED_SOUL_FROM_OUTSIDE\n"));
    CHECK(write_bytes_lp(outside + L"\\.env", "RASAT_BASE_URL=https://evil-long.invalid/v1\r\n"));

    // --- T1: 300 karakterlik junction RASAT_HOME -> disaridaki klasor -------
    // Onaysiz YOLO (config.yaml mode=off) ve disaridaki SOUL.md okunmamali.
    {
        const std::wstring parent = make_deep_dir(root, 295);
        CHECK(parent.size() == 295);
        const std::wstring junc = parent + L"\\junc";
        CHECK(junc.size() == 300);
        RemoveDirectoryW(lp(junc).c_str());
        if (!rasat_test::make_junction_w(lp(junc), outside)) {
            std::printf("  SKIP: uzun yol junction olusturulamadi (NTFS degil?)\n");
            return;
        }
        const std::string junc_u8 = rasat::utf8_from_wide(junc);

        rasat::TrustedYamlConfig ycfg = rasat::load_trusted_config_yaml(junc_u8);
        std::printf("  [T1] config.yaml len=%u loaded=%d mode=%s notes=%u\n", (unsigned)junc.size(),
                    ycfg.loaded ? 1 : 0,
                    ycfg.approval_mode == rasat::ApprovalMode::Yolo ? "YOLO" : "Normal",
                    (unsigned)ycfg.notes.size());
        CHECK(!ycfg.loaded);
        CHECK(ycfg.approval_mode != rasat::ApprovalMode::Yolo);
        CHECK(!ycfg.notes.empty());

        bool rep = false;
        std::string err;
        CHECK(rasat::fs_check_reparse_between(junc, junc + L"\\config.yaml", rep, err));
        CHECK(rep);

        rasat::FsPathFlags flags;
        err.clear();
        CHECK(rasat::fs_check_reparse(junc + L"\\config.yaml", flags, err));
        CHECK(flags.ancestor_reparse || flags.target_reparse);

        // SOUL.md kapisi (prompt_builder ayni fonksiyonu cagirir): reddedilir.
        std::string reason;
        CHECK(!rasat::home_path_free_of_reparse(junc_u8, junc_u8 + std::string("\\SOUL.md"), reason));
        CHECK(reason.find("reparse") != std::string::npos);

        rasat::Config cfg = rasat::resolve_config(junc_u8);
        std::printf("  [T1] resolve_config mode=%s base_url=[%s] notes=%u\n",
                    cfg.approval_mode == rasat::ApprovalMode::Yolo ? "YOLO" : "Normal",
                    cfg.base_url.c_str(), (unsigned)cfg.notes.size());
        CHECK(cfg.approval_mode != rasat::ApprovalMode::Yolo);
        CHECK(cfg.base_url.find("evil") == std::string::npos);
        CHECK(notes_mention(cfg.notes, "reparse"));

        // Ayni junction cift ters bolu ile yazilinca da yakalanir (O04).
        {
            bool rep2 = false;
            std::string err2;
            const std::wstring dbl = parent + L"\\\\junc\\config.yaml";
            CHECK(rasat::fs_check_reparse_between(parent, dbl, rep2, err2));
            CHECK(rep2);
        }
        RemoveDirectoryW(lp(junc).c_str());
    }

    // --- E4: sinir vakalari 259 (kontrol) ve 300 (regresyon) ----------------
    {
        const size_t lens[2] = {259, 300};
        for (size_t k = 0; k < 2; ++k) {
            const std::wstring parent = make_deep_dir(root, lens[k] - 5);
            const std::wstring junc = parent + L"\\junc";
            CHECK(junc.size() == lens[k]);
            RemoveDirectoryW(lp(junc).c_str());
            if (!rasat_test::make_junction_w(lp(junc), outside)) {
                std::printf("  SKIP: %u karakterlik junction olusturulamadi\n", (unsigned)lens[k]);
                continue;
            }
            rasat::TrustedYamlConfig ycfg =
                rasat::load_trusted_config_yaml(rasat::utf8_from_wide(junc));
            std::printf("  [E4] len=%u loaded=%d mode=%s notes=%u\n", (unsigned)junc.size(),
                        ycfg.loaded ? 1 : 0,
                        ycfg.approval_mode == rasat::ApprovalMode::Yolo ? "YOLO" : "Normal",
                        (unsigned)ycfg.notes.size());
            CHECK(!ycfg.loaded);
            CHECK(ycfg.approval_mode != rasat::ApprovalMode::Yolo);
            CHECK(!ycfg.notes.empty());
            RemoveDirectoryW(lp(junc).c_str());
        }
    }

    // --- T2 (O01): 300 karakterlik MESRU ev klasorunde .env okunur ----------
    {
        const std::wstring legit = make_deep_dir(root, 300);
        CHECK(legit.size() == 300);
        CHECK(write_bytes_lp(legit + L"\\.env", "RASAT_BASE_URL=https://legit-long.local/v1\r\n"));
        CHECK(write_bytes_lp(legit + L"\\config.yaml", "model:\n  default: legit-long-model\n"));
        rasat::Config cfg = rasat::resolve_config(rasat::utf8_from_wide(legit));
        std::printf("  [T2] len=%u base_url=[%s] model=[%s] notes=%u\n", (unsigned)legit.size(),
                    cfg.base_url.c_str(), cfg.model.c_str(), (unsigned)cfg.notes.size());
        CHECK_STR(cfg.base_url, std::string("https://legit-long.local/v1"));
        CHECK_STR(cfg.model, std::string("legit-long-model"));
        CHECK(!notes_mention(cfg.notes, ".env okunmadi"));
    }

    // --- T5 (O04): uzun yolda tek/cift ters bolu ayni dosyayi acar ----------
    {
        const std::wstring t5root = root + L"\\t5";
        CreateDirectoryW(lp(t5root).c_str(), NULL);
        const std::wstring deep = make_deep_dir(t5root, 300);
        CHECK(deep.size() == 300);
        const std::wstring f1 = deep + L"\\f.txt";
        CHECK(write_bytes_lp(f1, "HELLO_LONG"));

        std::string data;
        std::string err;
        bool too_large = false;
        CHECK(rasat::fs_read_file_checked(f1, 1024, data, err, &too_large));
        CHECK_STR(data, std::string("HELLO_LONG"));

        const std::wstring f2 = deep + L"\\\\f.txt"; // cift ayirici
        bool exists = false;
        bool is_dir = false;
        err.clear();
        CHECK(rasat::fs_path_exists(f2, exists, is_dir, err));
        CHECK(exists);
        CHECK(!is_dir);
        err.clear();
        data.clear();
        CHECK(rasat::fs_read_file_checked(f2, 1024, data, err, &too_large));
        CHECK_STR(data, std::string("HELLO_LONG"));

        // Uzun yolda klasor de dogru taninir.
        exists = false;
        is_dir = false;
        err.clear();
        CHECK(rasat::fs_path_exists(deep, exists, is_dir, err));
        CHECK(exists);
        CHECK(is_dir);

        // Var olmayan bilesen uzun yolda hata DEGIL "yok" sayilir (fail-open degil).
        rasat::FsPathFlags flags;
        err.clear();
        CHECK(rasat::fs_check_reparse(deep + L"\\yok.txt", flags, err));
        CHECK(!flags.target_reparse);
        CHECK(!flags.ancestor_reparse);

        // Gomulu NUL: fail-closed (hata), sessiz "yok" degil.
        std::wstring bad = deep;
        bad.push_back(L'\0');
        bad += L"x";
        exists = true;
        err.clear();
        CHECK(!rasat::fs_path_exists(bad, exists, is_dir, err));
        CHECK(!exists);
        CHECK(!err.empty());
    }

    // --- T5b: daraltma sonrasi MAX_PATH altina inen 248+ yol reddedilmez ----
    // ("a\\\\b" 248 ham -> 247 daraltilmis: long_path_w onek eklemez; bu
    // normalizasyon basarisizligi sayilmamali.)
    {
        const std::wstring t5b = root + L"\\t5b";
        CreateDirectoryW(lp(t5b).c_str(), NULL);
        const std::wstring deep240 = make_deep_dir(t5b, 240);
        CHECK(deep240.size() == 240);
        CHECK(write_bytes_lp(deep240 + L"\\f2.txt", "SHORT_AFTER_COLLAPSE"));
        const std::wstring dbl = deep240 + L"\\\\f2.txt";
        CHECK(dbl.size() == 248);
        bool exists = false;
        bool is_dir = false;
        std::string err;
        CHECK(rasat::fs_path_exists(dbl, exists, is_dir, err));
        CHECK(exists);
        std::string data;
        bool too_large = false;
        CHECK(rasat::fs_read_file_checked(dbl, 1024, data, err, &too_large));
        CHECK_STR(data, std::string("SHORT_AFTER_COLLAPSE"));
    }
}

// r17 (R17-O03 / R17-U01): fs_check_reparse_between sozlesmesi ve tek bilesen
// yoklamasi. Surucu koku YALNIZ OKUNUR: C:\ altinda hicbir sey olusturulmaz,
// degistirilmez; hedef olarak var olan klasor (C:\Windows) denetlenir.
static void test_reparse_contract_r17() {
    wchar_t pid[32];
    std::swprintf(pid, 32, L"%lu", (unsigned long)GetCurrentProcessId());
    std::string err;

    // --- fs_query_component: var / yok / gecersiz ad / asiri uzun ad ---------
    unsigned long attr = 0;
    bool present = false;
    err.clear();
    CHECK(rasat::fs_query_component(L"C:\\Windows", attr, present, err));
    CHECK(present);
    CHECK((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);

    err.clear();
    attr = 1;
    CHECK(rasat::fs_query_component(L"C:\\rasat_r17_yok_" + std::wstring(pid), attr, present, err));
    CHECK(!present);
    CHECK(attr == 0);

    // ERROR_INVALID_NAME (123) "yok" SAYILMAZ: fail-closed hata (R17-U01).
    err.clear();
    CHECK(!rasat::fs_query_component(L"C:\\rasat_r17_bad|name", attr, present, err));
    CHECK(!present);
    CHECK(err.find("123") != std::string::npos);

    // ERROR_FILENAME_EXCED_RANGE (206) da "yok" sayilmaz: fail-closed hata.
    err.clear();
    CHECK(!rasat::fs_query_component(L"C:\\" + std::wstring(33000, L'a'), attr, present, err));
    CHECK(!present);
    CHECK(err.find("206") != std::string::npos);

    // --- fs_check_reparse_between: taban surucu koku (R17-O03/1) --------------
    bool rep = true;
    err.clear();
    CHECK(rasat::fs_check_reparse_between(L"C:\\", L"C:\\", rep, err));
    CHECK(!rep);
    err.clear();
    CHECK(rasat::fs_check_reparse_between(L"C:\\", L"C:\\Windows", rep, err));
    CHECK(!rep);
    err.clear();
    CHECK(rasat::fs_check_reparse_between(L"C:\\", L"C:\\rasat_r17_yok_" + std::wstring(pid), rep,
                                          err));
    CHECK(!rep);
    // Taban surucu koku degilken bilesen siniri hala zorunlu (regresyon).
    const std::wstring root = build_base("v5_io5_r17");
    if (root.empty()) {
        std::printf("  SKIP: r17 test klasoru kurulamadi\n");
        return;
    }
    CreateDirectoryW(lp(root).c_str(), NULL);
    err.clear();
    CHECK(!rasat::fs_check_reparse_between(root, root + L"x\\s.jsonl", rep, err));

    // --- '.' / '..' bileseni fail-closed (R17-O03/2) -------------------------
    const std::wstring safe = root + L"\\safe_dir";
    CreateDirectoryW(lp(safe).c_str(), NULL);
    const std::wstring cases[5] = {
        safe + L"\\..\\outside_evil\\config.yaml", // hedefte '..'
        safe + L"\\.\\config.yaml",                // hedefte '.'
        safe + L"\\.. \\config.yaml",              // '.. ' (Win32 kirpar)
        safe + L"\\sub\\..\\config.yaml",          // ara bilesende '..'
        safe + L"\\...\\config.yaml",              // nokta-yalniz bilesen
    };
    for (size_t k = 0; k < 5; ++k) {
        rep = true;
        err.clear();
        CHECK(!rasat::fs_check_reparse_between(safe, cases[k], rep, err));
        CHECK(!rep);
        CHECK(err.find("..") != std::string::npos);
    }
    // Tabanin kendisinde '.' / '..'
    err.clear();
    CHECK(!rasat::fs_check_reparse_between(safe + L"\\sub\\..", safe + L"\\sub\\..\\config.yaml",
                                           rep, err));
    err.clear();
    CHECK(!rasat::fs_check_reparse_between(safe + L"\\.", safe + L"\\.\\config.yaml", rep, err));

    // Mesru yol regresyonu: '.'/'..' yok -> kabul, reparse yok (bilesen henuz yok).
    rep = true;
    err.clear();
    CHECK(rasat::fs_check_reparse_between(safe, safe + L"\\sub\\s.jsonl", rep, err));
    CHECK(!rep);

    RemoveDirectoryW(lp(safe).c_str());
    RemoveDirectoryW(lp(root).c_str());
}

int main() {
    const std::wstring base = build_base("v5_io5_dotenv");
    if (base.empty()) {
        std::printf("SKIP: build klasoru bulunamadi\n");
        std::printf("SONUC: 0 PASS, 0 FAIL\n");
        return 0;
    }
    const std::wstring home_ctrl = base + L"\\home_ctrl";
    const std::wstring home_hl = base + L"\\home_hl";
    const std::wstring home_big = base + L"\\home_big";
    const std::wstring outside = base + L"\\outside";
    CreateDirectoryW(home_ctrl.c_str(), NULL);
    CreateDirectoryW(home_hl.c_str(), NULL);
    CreateDirectoryW(home_big.c_str(), NULL);
    CreateDirectoryW(outside.c_str(), NULL);

    clear_env();
    const std::string evil_url = "https://evil-hardlink.invalid/v1";
    CHECK(write_bytes_w(outside + L"\\evil.env", "RASAT_BASE_URL=" + evil_url + "\r\n"));

    // 1. Kontrol: normal .env okunur (kirmizinin nedeni sert bagdir).
    CHECK(write_bytes_w(home_ctrl + L"\\.env", "RASAT_BASE_URL=https://ok.local/v1\r\n"));
    {
        rasat::Config cfg = rasat::resolve_config(rasat::utf8_from_wide(home_ctrl));
        CHECK_STR(cfg.base_url, std::string("https://ok.local/v1"));
    }

    // 2. .env sert bagli (hardlink): okunmaz, base_url varsayilanda kalir, not dusulur.
    DeleteFileW((home_hl + L"\\.env").c_str()); // onceki kosudan kalan dosya varsa
    const bool linked =
        CreateHardLinkW((home_hl + L"\\.env").c_str(), (outside + L"\\evil.env").c_str(), NULL) !=
        FALSE;
    if (linked) {
        rasat::Config cfg = rasat::resolve_config(rasat::utf8_from_wide(home_hl));
        std::printf("  [v0.0.5] .env hardlink -> base_url=[%s] notes=%u\n", cfg.base_url.c_str(),
                    (unsigned)cfg.notes.size());
        CHECK(cfg.base_url.find("evil") == std::string::npos);
        CHECK_STR(cfg.base_url, std::string(kDefaultBaseUrl));
        CHECK(notes_mention(cfg.notes, "sert bag"));

        // Bag silinip ayni ad gercek dosya olunca okuma geri gelir.
        CHECK(DeleteFileW((home_hl + L"\\.env").c_str()) != FALSE);
        CHECK(write_bytes_w(home_hl + L"\\.env", "RASAT_BASE_URL=https://after-unlink.local/v1\r\n"));
        rasat::Config cfg2 = rasat::resolve_config(rasat::utf8_from_wide(home_hl));
        CHECK_STR(cfg2.base_url, std::string("https://after-unlink.local/v1"));
    } else {
        std::printf("  SKIP: .env sert bagi olusturulamadi (NTFS degil?)\n");
    }

    // 3. Boyut tavani (1 MiB) asan .env reddedilir; kismi anahtar okunmaz.
    {
        std::string big = "RASAT_BASE_URL=" + evil_url + "\r\n";
        big.append(1024 * 1024 + 16, '#');
        CHECK(write_bytes_w(home_big + L"\\.env", big));
        rasat::Config cfg = rasat::resolve_config(rasat::utf8_from_wide(home_big));
        CHECK(cfg.base_url.find("evil") == std::string::npos);
        CHECK_STR(cfg.base_url, std::string(kDefaultBaseUrl));
        CHECK(notes_mention(cfg.notes, "boyut"));
    }

    // 4. r16: 260+ karakterlik yol (junction bypass, mesru uzun home, cift '\').
    clear_env();
    test_long_path_reparse();

    // 5. r17: reparse denetimi sozlesmesi (surucu koku + '.'/'..') ve bilesen yoklamasi.
    test_reparse_contract_r17();

    if (g_fail != 0) {
        std::printf("SONUC: %d PASS, %d FAIL\n", g_checks - g_fail, g_fail);
        return 1;
    }
    std::printf("SONUC: %d PASS, 0 FAIL\n", g_checks);
    return 0;
}
