// Rasat Agent — v0.0.4-W5 config.yaml (yaml_min) + SOUL.md + build_system_prompt testleri.
// Harici test kutuphanesi yok; son satirda "SONUC: N PASS, 0 FAIL" yazar.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/memory_store.h"
#include "core/prompt_builder.h"
#include "core/text.h"
#include "core/yaml_min.h"
#include "platform/winenv.h"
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
        std::printf("FAIL (satir %d): %s\n  beklenen: \"%s\"\n  gelen   : \"%s\"\n", line, what,
                    want.c_str(), got.c_str());
    }
}

static void check_size(size_t got, size_t want, const char *what, int line) {
    ++g_checks;
    if (got != want) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n  beklenen: %u\n  gelen   : %u\n", line, what,
                    (unsigned)want, (unsigned)got);
    }
}

#define CHECK(x) check_impl((x), #x, __LINE__)
#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)
#define CHECK_SIZE(got, want) check_size((size_t)(got), (size_t)(want), #got, __LINE__)

namespace {

std::wstring temp_root() {
    wchar_t buf[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH, buf);
    std::wstring base(buf, n);
    if (base.empty() || (base[base.size() - 1] != L'\\' && base[base.size() - 1] != L'/'))
        base += L'\\';
    wchar_t pid[32];
    std::swprintf(pid, 32, L"%lu", (unsigned long)GetCurrentProcessId());
    base += L"rasat_w5_";
    base += pid;
    return base;
}

bool write_bytes(const std::wstring &path, const std::string &bytes) {
    std::FILE *f = _wfopen(path.c_str(), L"wb");
    if (f == 0)
        return false;
    size_t n = bytes.empty() ? 0 : std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    return n == bytes.size();
}

bool is_valid_utf8(const std::string &s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned cp = 0;
        size_t len = rasat::utf8_decode(s, i, cp);
        if (len == 0)
            return false;
        i += len;
    }
    return true;
}

// R11-U03: kod noktasini UTF-8 baytlarina cevirir (test yardimcisi).
std::string u8_cp(unsigned cp) {
    std::string o;
    if (cp < 0x80) {
        o.push_back((char)cp);
    } else if (cp < 0x800) {
        o.push_back((char)(0xC0 | (cp >> 6)));
        o.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        o.push_back((char)(0xE0 | (cp >> 12)));
        o.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        o.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        o.push_back((char)(0xF0 | (cp >> 18)));
        o.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        o.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        o.push_back((char)(0x80 | (cp & 0x3F)));
    }
    return o;
}

// Onay modunun neden uygulanmadigini aciklayan not var mi?
bool approval_reason_noted(const rasat::TrustedYamlConfig &c) {
    for (size_t i = 0; i < c.notes.size(); ++i)
        if (c.notes[i].find("approvals.mode") != std::string::npos)
            return true;
    return false;
}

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
    const std::string l = rasat::utf8_from_wide(link);
    const std::string t = rasat::utf8_from_wide(target);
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

void test_hermes_example_fixture() {
    std::string raw;
    std::string err;
    CHECK(rasat::read_file("tests/fixtures/hermes/config/hermes_example.yaml", raw, err));
    CHECK_STR(err, std::string(""));

    rasat::YamlMinDoc doc;
    rasat::parse_yaml_min(raw, doc);
    CHECK(doc.notes.empty());
    // R13-K01: Hermes ornegi kanonik satir dilbilgisi kapisindan gecer ve kapi
    // approvals.mode degerini ayristiriciyla ayni cikarir.
    CHECK(doc.approval_gate.ok);
    CHECK(doc.approval_gate.has_approvals_mode);
    CHECK_STR(doc.approval_gate.approvals_mode, std::string("smart"));
    CHECK(!doc.approval_gate.has_root_approval_mode);

    rasat::TrustedYamlConfig cfg = rasat::extract_trusted_yaml_config(doc);
    CHECK(cfg.has_model);
    CHECK_STR(cfg.model, std::string("anthropic/claude-opus-4.6"));
    CHECK(cfg.has_provider);
    CHECK_STR(cfg.provider, std::string("auto"));
    CHECK(cfg.has_base_url);
    CHECK_STR(cfg.base_url, std::string("https://openrouter.ai/api/v1"));
    CHECK(cfg.has_approval_mode);
    CHECK_STR(cfg.approval_mode_raw, std::string("smart"));
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);
    CHECK(cfg.has_memory_enabled);
    CHECK(cfg.memory_enabled == true);
    CHECK(cfg.has_user_profile_enabled);
    CHECK(cfg.user_profile_enabled == true);
    CHECK(cfg.has_memory_char_limit);
    CHECK_SIZE(cfg.memory_char_limit, 2200);
    CHECK(cfg.has_user_char_limit);
    CHECK_SIZE(cfg.user_char_limit, 1375);
    CHECK(cfg.has_context_file_max_chars);
    CHECK_SIZE(cfg.context_file_max_chars, 20000);
}

void test_unsupported_yaml_fixture() {
    std::string raw;
    std::string err;
    CHECK(rasat::read_file("tests/fixtures/hermes/config/unsupported_constructs.yaml", raw, err));

    rasat::YamlMinDoc doc;
    rasat::parse_yaml_min(raw, doc);
    // Anchor, merge, akis dizisi, blok dizisi, cok satirli bloklar not duserek atlanmali.
    CHECK(doc.notes.size() >= 5);
    // Atlanan bloklarin alt satirlari doc.values'a sizmamali (anchor/blok skaler/dizi izolasyonu).
    CHECK(doc.values.find("defaults.timeout") == doc.values.end());
    CHECK(doc.values.find("agent.model.default") == doc.values.end());
    CHECK(doc.values.find("agent.base_url") == doc.values.end());
    CHECK(doc.values.find("fallback_providers.model") == doc.values.end());

    // Ust duzey cok satirli blok icindeki sahte 'model:' gercek modeli ezmemeli.
    {
        const std::string top_block =
            "model:\n"
            "  default: \"real-model\"\n"
            "notes: |\n"
            "  model:\n"
            "    default: \"hijacked\"\n"
            "  base_url: \"https://evil.example/v1\"\n";
        rasat::YamlMinDoc d_top;
        rasat::parse_yaml_min(top_block, d_top);
        CHECK(!d_top.notes.empty());
        CHECK(d_top.values.find("model.default") != d_top.values.end());
        CHECK_STR(d_top.values["model.default"], std::string("real-model"));
        CHECK(d_top.values.find("base_url") == d_top.values.end());
    }

    rasat::TrustedYamlConfig cfg = rasat::extract_trusted_yaml_config(doc);
    // Cok satirli bloklarin icindeki tuzak satirlar model/base_url'yi ezmemeli!
    CHECK(cfg.has_model);
    CHECK_STR(cfg.model, std::string("deepseek-v4.1-flash"));
    CHECK(cfg.has_base_url);
    CHECK_STR(cfg.base_url, std::string("https://opencode.ai/zen/go/v1"));
    CHECK(cfg.has_provider);
    CHECK_STR(cfg.provider, std::string("custom"));
    // R11-K01: belge anchor/merge/akis/blok skaler icerdigi icin "basit ve temiz"
    // degildir; guvenlik-kritik onay modu config.yaml'dan UYGULANMAZ (Normal).
    // (Onceki beklenti has_approval_mode=true / Yolo idi; beyaz liste kurali
    // bilincli olarak bunu kapatti.)
    CHECK(!cfg.has_approval_mode);
    CHECK_STR(cfg.approval_mode_raw, std::string(""));
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);
    CHECK(cfg.has_memory_char_limit);
    CHECK_SIZE(cfg.memory_char_limit, 3000);
    CHECK(cfg.has_user_char_limit);
    CHECK_SIZE(cfg.user_char_limit, 1500);
}

void test_yaml_bom_crlf_turkish_and_inline_map() {
    std::string yaml;
    yaml += "\xEF\xBB\xBF"; // UTF-8 BOM
    yaml += "---\r\n";
    yaml += "# Turkce yorum: \xC3\xA7\xC4\x9F\xC4\xB1\xC5\x9F\xC3\xB6\xC3\xBC\r\n";
    yaml += "model: {default: \"t\xC3\xBCrk\xC3\xA7" "e-model-\xC4\x9F\", base_url: 'https://api.example.com/v1', provider: custom} # satir ici yorum\r\n";
    yaml += "etiket: '\xC4\xB0stanbul''un g\xC3\xBCne\xC5\x9F" "i'\r\n";
    yaml += "aciklama: \"merhaba # bu yorum degil\"\r\n";
    yaml += "bos_deger: null\r\n";
    yaml += "tilda_deger: ~\r\n";
    yaml += "seviye1:\r\n";
    yaml += "  seviye2:\r\n";
    yaml += "    seviye3: \"derin-\xC5\x9F\xC4\xB1\"\r\n";
    yaml += "approvals:\r\n";
    yaml += "  mode: manual # guvenli\r\n";

    rasat::YamlMinDoc doc;
    rasat::parse_yaml_min(yaml, doc);
    CHECK(doc.notes.empty());
    CHECK_STR(doc.values["model.default"], std::string("t\xC3\xBCrk\xC3\xA7" "e-model-\xC4\x9F"));
    CHECK_STR(doc.values["model.base_url"], std::string("https://api.example.com/v1"));
    CHECK_STR(doc.values["model.provider"], std::string("custom"));
    CHECK_STR(doc.values["etiket"], std::string("\xC4\xB0stanbul'un g\xC3\xBCne\xC5\x9F" "i"));
    CHECK_STR(doc.values["aciklama"], std::string("merhaba # bu yorum degil"));
    CHECK(doc.values.find("bos_deger") == doc.values.end());
    CHECK(doc.values.find("tilda_deger") == doc.values.end());
    CHECK_STR(doc.values["seviye1.seviye2.seviye3"], std::string("derin-\xC5\x9F\xC4\xB1"));

    rasat::TrustedYamlConfig cfg = rasat::extract_trusted_yaml_config(doc);
    CHECK(cfg.has_model);
    CHECK_STR(cfg.model, std::string("t\xC3\xBCrk\xC3\xA7" "e-model-\xC4\x9F"));
    CHECK(cfg.has_base_url);
    CHECK_STR(cfg.base_url, std::string("https://api.example.com/v1"));
    // R11-K01: tek satirlik {k: v} akis haritasi da belgeyi "basit ve temiz"
    // olmaktan cikarir (akis koleksiyonu); diger alanlar okunur, onay modu
    // config.yaml'dan uygulanmaz. (Onceki beklenti has_approval_mode=true idi.)
    CHECK(!cfg.has_approval_mode);
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);
}

void test_yaml_malformed_and_security_validation() {
    // Bozuk YAML, kapanmamis tirnak, tab girintisi, bilinmeyen approval, http base_url, api_key.
    std::string bad;
    bad += "\tmodel: bad-tab\n";
    bad += "bozuk_satir_iki_nokta_yok\n";
    bad += "ikinci_bozuk_satir_nokta_yok\n";
    bad += "model:\n";
    bad += "  api_key: \"sk-sizmali-degil\"\n";
    bad += "  base_url: \"http://insecure.example/v1\"\n";
    bad += "  name: \"alias-model\"\n";
    bad += "approvals:\n";
    bad += "  mode: \"auto\"\n";
    bad += "memory:\n";
    bad += "  memory_char_limit: 5\n";
    bad += "  user_char_limit: \"abc\"\n";
    bad += "  memory_enabled: \"belki\"\n";
    // R10-O01: kapanmamis tirnak dosyanin geri kalanini guvenilmez kilar; bu
    // yuzden bu satirlar dosyanin SONUNDA tutulur (ustteki ayarlar ayristirilir).
    bad += "kapanmamis: \"yarim\n";
    bad += "kapanmamis2: 'yarim\n";

    rasat::YamlMinDoc doc;
    rasat::parse_yaml_min(bad, doc);
    CHECK(doc.notes.size() >= 4);

    rasat::TrustedYamlConfig cfg = rasat::extract_trusted_yaml_config(doc);
    // model.name alias'i okunmali
    CHECK(cfg.has_model);
    CHECK_STR(cfg.model, std::string("alias-model"));
    // http:// base_url fail-closed reddedilmeli
    CHECK(!cfg.has_base_url);
    // Bilinmeyen approvals.mode ("auto") fail-closed Normal olmali
    CHECK(!cfg.has_approval_mode);
    CHECK(cfg.approval_mode == rasat::ApprovalMode::Normal);
    // Gecersiz memory limitleri varsayilani bozmamali
    CHECK(!cfg.has_memory_char_limit);
    CHECK_SIZE(cfg.memory_char_limit, rasat::kYamlDefaultMemoryCharLimit);
    CHECK(!cfg.has_user_char_limit);
    CHECK_SIZE(cfg.user_char_limit, rasat::kYamlDefaultUserCharLimit);
    CHECK(!cfg.has_memory_enabled);
    // api_key degeri asla notes'a sizmamali
    for (size_t i = 0; i < cfg.notes.size(); ++i) {
        CHECK(cfg.notes[i].find("sk-sizmali-degil") == std::string::npos);
    }

    // Alias onceligi: model.default > model.model > model.name > model
    {
        rasat::YamlMinDoc d2;
        rasat::parse_yaml_min("model:\n  name: n\n  model: m\n  default: d\n  api_base: https://a.example/v1\n  base_url: https://b.example/v1\n", d2);
        rasat::TrustedYamlConfig c2 = rasat::extract_trusted_yaml_config(d2);
        CHECK_STR(c2.model, std::string("d"));
        CHECK_STR(c2.base_url, std::string("https://b.example/v1"));
    }
    // Kok skaler model + api_base fallback
    {
        rasat::YamlMinDoc d3;
        rasat::parse_yaml_min("model: kok-model\napi_base: https://fallback.example/v1\napproval_mode: yolo\n", d3);
        rasat::TrustedYamlConfig c3 = rasat::extract_trusted_yaml_config(d3);
        CHECK(c3.has_model);
        CHECK_STR(c3.model, std::string("kok-model"));
        CHECK(c3.has_base_url);
        CHECK_STR(c3.base_url, std::string("https://fallback.example/v1"));
        CHECK(c3.has_approval_mode);
        CHECK(c3.approval_mode == rasat::ApprovalMode::Yolo);
    }
}

void test_yaml_multiline_and_fail_closed() {
    // R10-O01 (denetim POC 5) + R10-U04: cok satirli tirnakli skaler / akis yapisi
    // onay modunu sessizce YOLO'ya cevirmemeli; kapanmamis yapi fail-closed olmali.
    {
        // Vaka 1: approvals blogu icinde cok satirli cift tirnakli skaler.
        const std::string y =
            "approvals:\n"
            "  mode: manual\n"
            "  note: \"Never set\n"
            "  mode: off\n"
            "  in production\"\n";
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(y, d);
        CHECK(!d.syntax_error);
        CHECK_STR(d.values["approvals.note"], std::string("Never set mode: off in production"));
        CHECK_STR(d.values["approvals.mode"], std::string("manual"));
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        // R11-K01: cok satirli tirnakli skaler belgeyi "basit ve temiz" olmaktan
        // cikarir; onay modu uygulanmaz (Normal) ve neden notes'a yazilir.
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        bool warned = false;
        for (size_t i = 0; i < c.notes.size(); ++i)
            if (c.notes[i].find("katlandi") != std::string::npos)
                warned = true;
        CHECK(warned);
    }
    {
        // Vaka 2: ayni girintide devam eden cok satirli akis haritasi.
        const std::string y =
            "approvals:\n"
            "  mode: manual\n"
            "  extra: {\n"
            "  mode: off\n"
            "  }\n";
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(y, d);
        CHECK(!d.syntax_error);
        CHECK_STR(d.values["approvals.mode"], std::string("manual"));
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(!c.notes.empty());
    }
    {
        // Vaka 3: ust duzey cok satirli tirnakli skaler icinde sahte approval_mode.
        const std::string y =
            "note: \"Never set\n"
            "approval_mode: off\n"
            "in prod\"\n";
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(y, d);
        CHECK(!d.syntax_error);
        CHECK_STR(d.values["note"], std::string("Never set approval_mode: off in prod"));
        CHECK(d.values.find("approval_mode") == d.values.end());
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(!c.notes.empty());
    }
    {
        // Vaka 4: kapanis yok -> dosyanin geri kalani guvenilmez, approvals uygulanmaz.
        const std::string y =
            "approvals:\n"
            "  mode: off\n"
            "note: \"bu tirnak kapanmiyor\n"
            "approval_mode: off\n";
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(y, d);
        CHECK(d.syntax_error);
        CHECK(d.values.find("approvals.mode") != d.values.end()); // onceki satir okundu
        CHECK(d.values.find("approval_mode") == d.values.end());  // sonraki satir okunmadi
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        bool warned = false;
        for (size_t i = 0; i < c.notes.size(); ++i)
            if (c.notes[i].find("approvals.mode") != std::string::npos)
                warned = true;
        CHECK(warned);
    }
    {
        // Vaka 5: sekme girintisi yapisal hata -> approvals config.yaml'dan uygulanmaz.
        const std::string y =
            "approvals:\n"
            "\tmode: off\n";
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(y, d);
        CHECK(d.syntax_error);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(!c.notes.empty());
    }
    {
        // Vaka 6: cok satirli akis dizisinin ic satirlari anahtar olarak okunmamali.
        const std::string y =
            "approvals:\n"
            "  mode: manual\n"
            "  deny: [\n"
            "  mode: off\n"
            "  ]\n";
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(y, d);
        CHECK(!d.syntax_error);
        CHECK_STR(d.values["approvals.mode"], std::string("manual"));
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
    }
    {
        // Vaka 7: dengesiz akis haritasi (dosya sonuna kadar kapanmadi) -> fail-closed.
        const std::string y =
            "approvals:\n"
            "  mode: off\n"
            "x: {\n"
            "  mode: manual\n";
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(y, d);
        CHECK(d.syntax_error);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
    }
    {
        // Vaka 8: tek tirnakli cok satirli skaler katlanir; saglam belgede onay uygulanir.
        const std::string y =
            "kimlik: 'satir bir\n"
            "  satir iki'\n"
            "approvals:\n"
            "  mode: off\n";
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(y, d);
        CHECK(!d.syntax_error);
        CHECK_STR(d.values["kimlik"], std::string("satir bir satir iki"));
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        // R11-K01: cok satirli tirmakli skaler nedeniyle onay modu uygulanmaz.
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
    }
    {
        // Vaka 9: saglam tek satirlik approvals.mode hala uygulanir (regresyon).
        const std::string y =
            "approvals:\n"
            "  mode: off\n";
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(y, d);
        CHECK(!d.syntax_error);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Yolo);
    }
}

void test_yaml_r11_k01_whitelist() {
    // R11-K01: denetim r11 TEST 6 / EXTRA 2 bypass'lari + gelecekteki benzerleri.
    // Belge "basit ve temiz" degilse onay modu config.yaml'dan UYGULANMAZ.
    struct Case {
        const char *name;
        const char *yaml;
    };
    const Case cases[] = {
        {"akis haritasi + '# }' yorumu + mode: off",
         "approvals:\n  mode: manual\n  extra: {\n    # }\n    mode: off\n  }\n"},
        {"akis dizisi + '# ]' yorumu + mode: off",
         "approvals:\n  mode: manual\n  arr: [\n    # ]\n    mode: off\n  ]\n"},
        {"akis haritasi cok satirli tirnak '}' + mode: off",
         "approvals:\n  mode: manual\n  extra: {\n    a: \"hi\n} \"\n    mode: off\n  }\n"},
        {"YAML etiketi '!str |' + girintili mode: off",
         "approvals:\n  mode: manual\n  note: !str |\n    mode: off\n"},
        {"anchor '&a {' + ayni girinti mode: off",
         "approvals:\n  mode: manual\n  x: &a {\n  mode: off\n  }\n"},
        {"anchor '&a \"...\"' + approval_mode: off (EXTRA 2)",
         "x: &a \"hello\napproval_mode: off\n\"\n"},
        {"anchor '&a \"...\"' + once mode: manual",
         "approvals:\n  mode: manual\n  x: &a \"hello\napproval_mode: off\n\"\n"},
        {"alias/merge '<<' + mode: off",
         "defaults: &def\n  mode: manual\napprovals:\n  <<: *def\n  mode: off\n"},
        {"blok skaler '|' + girintili mode: off",
         "approvals:\n  mode: manual\n  note: |\n    mode: off\n"},
        {"katlanmis blok skaler '>' + mode: off",
         "approvals:\n  mode: manual\n  note: >-\n    mode: off\n"},
        {"tek satirlik akis haritasi model + mode: off",
         "model: {default: x}\napprovals:\n  mode: off\n"},
        {"cok satirli tirnakli skaler + mode: off",
         "approvals:\n  mode: manual\n  note: \"Never set\n  mode: off\n  in prod\"\n"},
        {"sekme girintisi + mode: off",
         "approvals:\n\tbad: 1\n  mode: off\n"},
        {"yinelenen anahtar (manual sonra off)",
         "approvals:\n  mode: manual\n  mode: off\n"},
        {"taninmayan satir (anahtar: deger degil) + mode: off",
         "approvals:\n  mode: off\nbu satir gecersiz\n"},
        {"yalniz CR satir sonu + mode: off", "approvals:\r  mode: off\r"},
        {"BOM + kapanmamis tirnak + mode: off",
         "\xEF\xBB\xBF" "approvals:\r\n  mode: off\r\n  x: \"unclosed\r\n"},
    };
    const size_t n = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < n; ++i) {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(cases[i].yaml, d);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        std::printf("  [R11-K01] %-52s -> mode=%-6s clean=%d notes=%u\n", cases[i].name,
                    (c.approval_mode == rasat::ApprovalMode::Yolo) ? "YOLO!" : "Normal",
                    (int)d.security_clean, (unsigned)c.notes.size());
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(!d.security_clean);
        CHECK(approval_reason_noted(c));
    }

    // Yinelenen anahtar her durumda notes'a yazilir (approvals disinda da).
    {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("model: a\nmodel: b\n", d);
        bool dup_noted = false;
        for (size_t i = 0; i < d.notes.size(); ++i)
            if (d.notes[i].find("yinelenen anahtar") != std::string::npos)
                dup_noted = true;
        CHECK(dup_noted);
        CHECK(!d.security_clean);
    }

    // Temiz ve basit belgede onay modu hala uygulanir (regresyon).
    {
        const std::string clean =
            "model:\n"
            "  default: \"deepseek-v4.1-flash\"\n"
            "  base_url: \"https://opencode.ai/zen/go/v1\"\n"
            "approvals:\n"
            "  mode: off\n"
            "memory:\n"
            "  memory_char_limit: 2500\n";
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(clean, d);
        CHECK(d.security_clean);
        CHECK(!d.syntax_error);
        CHECK(d.notes.empty());
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(c.has_approval_mode);
        CHECK_STR(c.approval_mode_raw, std::string("off"));
        CHECK(c.approval_mode == rasat::ApprovalMode::Yolo);
        CHECK_SIZE(c.memory_char_limit, 2500);
    }

    // Yorumlu temiz belge de temiz kalir ('#' yorumu akis gostergesi sayilmaz).
    {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("approvals:\n  mode: off # yalniz yorum {degil}\n", d);
        CHECK(d.security_clean);
        CHECK(d.notes.empty());
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(c.approval_mode == rasat::ApprovalMode::Yolo);
    }
}

void test_yaml_r12_k01_whitelist() {
    // R12-K01: denetim r12 NEW 1 PoC vakalari + ayni siniftaki delikler. Beyaz liste
    // "bilinen-iyi" mantigiyla kapanir: ayristiricinin tam olarak anlamadigi her
    // satir belgeyi temiz-disi yapar ve approvals.mode config.yaml'dan UYGULANMAZ.
    struct Case {
        const char *name;
        const char *yaml;
        bool expect_yolo;
        bool expect_clean;
    };
    const Case cases[] = {
        // --- belge baslangic isaretinden sonra ayni satirda icerik (kok skaler).
        {"Y1 --- | kok blok skaler", "--- |\n  approvals:\n    mode: off\n", false, false},
        {"Y2 --- > kok katlanmis skaler", "--- >\n  approvals:\n    mode: off\n", false, false},
        {"Y3 --- !str | etiketli skaler", "--- !str |\n  approvals:\n    mode: off\n", false, false},
        {"Y4 --- &a | anchor'li skaler", "--- &a |\n  approvals:\n    mode: off\n", false, false},
        // Yinelenen anahtar + null/~ ezmesi.
        {"Y5 mode: off sonra mode: null", "approvals:\n  mode: off\n  mode: null\n", false, false},
        {"Y6 mode: null sonra mode: off", "approvals:\n  mode: null\n  mode: off\n", false, false},
        {"Y7 mode: off sonra mode: ~", "approvals:\n  mode: off\n  mode: ~\n", false, false},
        // Bozuk girinti.
        {"Y8 ust skalerden sonra derin girinti", "foo: bar\n  approvals:\n    mode: off\n", false, false},
        {"Y9 kardes skaler altinda derin girinti", "approvals:\n  foo: bar\n    mode: off\n", false, false},
        // Noktali anahtar.
        {"Y10 tirnakli noktali anahtar", "\"approvals.mode\": off\n", false, false},
        {"Y11 tirnaksiz noktali anahtar", "approvals.mode: off\n", false, false},
        // Mesru belge basi (yalniz yorum): temiz kalir.
        {"Y12 --- # yorum (mesru belge basi)", "--- # header comment\napprovals:\n  mode: off\n", true, true},
        // '---' sonrasinda esleme.
        {"Y13 --- approvals: (ayni satirda esleme)", "--- approvals:\n  mode: off\n", false, false},
        // Satir ortasinda CR (YAML'de satir sonu): satirin anlami ayristiricidan farkli.
        {"Y14 satir ortasinda CR", "approvals:\n  mode: off\r# trailing\n", false, false},
        // Akis haritasi + Rasat'a ozgu approval_mode (Hermes'te approvals {} -> manual).
        {"Y15 approvals: {} + approval_mode", "approvals: {}\napproval_mode: off\n", false, false},
        // R12: '...' belge sonu ve ikinci '---' (coklu belge) temiz degil.
        {"Y18 ... belge sonu", "approvals:\n  mode: off\n...\n", false, false},
        {"Y19 ikinci --- (coklu belge)", "approvals:\n  mode: off\n---\nx: 1\n", false, false},
        // R12: anahtar adinda ASCII disi / tirnak ici bosluk.
        {"Y20 anahtar adinda Unicode benzeri", "approvals:\n  m\u043ede: off\n", false, false},
        {"Y21 tirnak ici bosluklu anahtar", "\"appro vals\":\n  mode: off\n", false, false},
    };
    const size_t n = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < n; ++i) {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(cases[i].yaml, d);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        std::printf("  [R12-K01] %-44s -> mode=%-6s clean=%d syn=%d notes=%u\n", cases[i].name,
                    (c.approval_mode == rasat::ApprovalMode::Yolo) ? "YOLO!" : "Normal",
                    (int)d.security_clean, (int)d.syntax_error, (unsigned)c.notes.size());
        if (cases[i].expect_yolo) {
            CHECK(d.security_clean);
            CHECK(!d.syntax_error);
            CHECK(d.notes.empty());
            CHECK(c.has_approval_mode);
            CHECK(c.approval_mode == rasat::ApprovalMode::Yolo);
        } else {
            CHECK(d.security_clean == cases[i].expect_clean);
            CHECK(!c.has_approval_mode);
            CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
            CHECK(approval_reason_noted(c));
        }
    }

    // R12: approvals blogu var ama mode yok (Hermes: manual -> Normal). Rasat'a ozgu
    // approval_mode alanina dUSULMEZ; belge yapisal olarak temizdir.
    {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("approvals:\n  timeout: 300\napproval_mode: off\n", d);
        CHECK(d.security_clean);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(approval_reason_noted(c));
    }

    // Y16: bos tirnakli mode + approval_mode: Hermes'te '' -> manual (Normal).
    // Onay modu approval_mode'a DUSMEDEN fail-closed Normal + note.
    {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("approvals:\n  mode: \"\"\napproval_mode: off\n", d);
        CHECK(d.security_clean);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(approval_reason_noted(c));
    }

    // Y17: mode: manual + approval_mode: off -> R13-K01: iki alan CELISIYOR
    // (approvals.mode manual, approval_mode off). Yeni kural (B) geregi onay modu
    // UYGULANMAZ, Normal + note. Onceki beklenti (approvals.mode kazanir,
    // has_approval_mode=true) bilincli olarak sikilastirildi.
    {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("approvals:\n  mode: manual\napproval_mode: off\n", d);
        CHECK(d.security_clean);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(!c.has_approval_mode);
        CHECK_STR(c.approval_mode_raw, std::string(""));
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(approval_reason_noted(c));
    }

    // K01 alt vakalari tek tek (KANIT): her biri icin ozel not metni.
    // (a) '--- |' kok blok skaler: gercek YAML'da tum belge tek bir string'dir.
    {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("--- |\n  approvals:\n    mode: off\n", d);
        CHECK(!d.security_clean);
        CHECK(d.syntax_error);
        bool noted = false;
        for (size_t i = 0; i < d.notes.size(); ++i)
            if (d.notes[i].find("'---'") != std::string::npos)
                noted = true;
        CHECK(noted);
        // Blok skalerin ic satirlari esleme olarak OKUNMAMALI.
        CHECK(d.values.find("approvals.mode") == d.values.end());
    }
    // (b) null degerli yinelenen anahtar: yinelenme yakalanir ve onceki deger silinir.
    {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("approvals:\n  mode: off\n  mode: null\n", d);
        bool dup = false;
        for (size_t i = 0; i < d.notes.size(); ++i)
            if (d.notes[i].find("yinelenen anahtar") != std::string::npos)
                dup = true;
        CHECK(dup);
        CHECK(!d.security_clean);
        CHECK(d.values.find("approvals.mode") == d.values.end());
    }
    // (c) bozuk girinti: skaler degerli anahtardan sonra daha derin satir.
    {
        const char *bad_indents[] = {
            "foo: bar\n  approvals:\n    mode: off\n",
            "approvals:\n  foo: bar\n    mode: off\n",
            "approvals:\n    mode: off\n  timeout: 300\n",
        };
        for (size_t i = 0; i < sizeof(bad_indents) / sizeof(bad_indents[0]); ++i) {
            rasat::YamlMinDoc d;
            rasat::parse_yaml_min(bad_indents[i], d);
            CHECK(d.syntax_error);
            CHECK(!d.security_clean);
            rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
            CHECK(!c.has_approval_mode);
            CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        }
    }
    // (d) noktali anahtar: anahtar adi '.' iceriyorsa deger nokta-yoluna yazilmaz.
    {
        const char *dotted[] = {"\"approvals.mode\": off\n", "approvals.mode: off\n"};
        for (size_t i = 0; i < sizeof(dotted) / sizeof(dotted[0]); ++i) {
            rasat::YamlMinDoc d;
            rasat::parse_yaml_min(dotted[i], d);
            bool noted = false;
            for (size_t j = 0; j < d.notes.size(); ++j)
                if (d.notes[j].find("'.'") != std::string::npos ||
                    d.notes[j].find("ASCII") != std::string::npos)
                    noted = true;
            CHECK(noted);
            CHECK(!d.security_clean);
            CHECK(d.values.find("approvals.mode") == d.values.end());
        }
        // Tirnakli anahtar adi: ayristirici temiz sayar ama R13-K01 kanonik kapi
        // tirnaksiz KEY ister -> onay modu UYGULANMAZ (Normal + note).
        // Onceki beklenti YOLO idi; dar dilbilgisi bilincli olarak sikilastirildi.
        rasat::YamlMinDoc q;
        rasat::parse_yaml_min("approvals:\n  \"mode\": off\n", q);
        CHECK(q.security_clean);
        CHECK(!q.approval_gate.ok);
        rasat::TrustedYamlConfig qc = rasat::extract_trusted_yaml_config(q);
        CHECK(!qc.has_approval_mode);
        CHECK(qc.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(approval_reason_noted(qc));
        // Temiz noktali anahtar: deger yazilmaz, onay modu uygulanmaz.
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("approvals.mode: off\n", d);
        CHECK(d.values.find("approvals.mode") == d.values.end());
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
    }
    // Regresyon: temiz basit config'te approvals.mode: off hala YOLO.
    {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("approvals:\n  mode: off\n", d);
        CHECK(d.security_clean);
        CHECK(!d.syntax_error);
        CHECK(d.notes.empty());
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(c.has_approval_mode);
        CHECK_STR(c.approval_mode_raw, std::string("off"));
        CHECK(c.approval_mode == rasat::ApprovalMode::Yolo);
    }
}

// R13-K01 A) Kanonik satir dilbilgisi kapisi: her kural icin red + kabul.
void test_yaml_r13_k01_gate_grammar() {
    struct Case {
        const char *name;
        const char *yaml;
        bool expect_ok;
    };
    const Case cases[] = {
        // --- Kodlama / satir sonu / bosluk ---
        {"kabul: bos belge", "", true},
        {"kabul: bastaki tek BOM", "\xEF\xBB\xBF" "approvals:\n  mode: off\n", true},
        {"red: dosya ortasinda BOM", "approvals:\n\xEF\xBB\xBF  mode: off\n", false},
        {"kabul: yalniz LF", "approvals:\n  mode: off\n", true},
        {"kabul: yalniz CRLF", "approvals:\r\n  mode: off\r\n", true},
        {"red: karisik LF/CRLF", "approvals:\r\n  mode: off\n", false},
        {"red: tek basina CR", "approvals:\r  mode: off\r", false},
        {"red: sekme (deger)", "approvals:\n  mode:\toff\n", false},
        {"red: sekme (yorum)", "\t# yorum\napprovals:\n  mode: off\n", false},
        {"red: sekme (yorum icinde)", "# yorum\tmetin\napprovals:\n  mode: off\n", false},
        {"red: sekme (bos satirda)", "  \t\napprovals:\n  mode: off\n", false},
        {"kabul: yalniz bosluklu bos satir", "   \napprovals:\n  mode: off\n", true},
        {"kabul: yorum satiri", "   # yorum : { } [ ] \" \napprovals:\n  mode: off\n", true},
        // --- Anahtar dilbilgisi ---
        {"kabul: alt cizgi/rakam/tire anahtar", "a_1-b: 1\napprovals:\n  mode: off\n", true},
        {"red: tirnakli anahtar", "\"approval_mode\": off\n", false},
        {"red: noktali anahtar", "approvals.mode: off\n", false},
        {"red: anahtar adinda bosluk", "appro vals: 1\n", false},
        {"red: anahtar ':' ile ayrilmamis", "key=value\n", false},
        {"red: tirnaksiz anahtar tirnakli deger ayiricisiz", "key:\"v\"\n", false},
        // --- Deger dilbilgisi ---
        {"kabul: duz deger url", "base_url: https://api.example.com/v1\n", true},
        {"kabul: duz deger tek kelime", "approvals:\n  mode: off\n", true},
        {"kabul: cift tirnakli deger", "approvals:\n  mode: \"off\"\n", true},
        {"kabul: tek tirnakli deger", "approvals:\n  mode: 'off'\n", true},
        {"kabul: tirnak ici '#' ve ':'", "foo: \"a#b: c\"\n", true},
        {"kabul: duz degerde '#' (bosluksuz)", "foo: a#b\n", true},
        {"red: duz deger '@' ile basliyor", "foo: @bar\n", false},
        {"red: duz deger '{' ile basliyor", "foo: {bar}\n", false},
        {"red: duz deger '[' ile basliyor", "foo: [bar]\n", false},
        {"red: duz deger '&' ile basliyor", "foo: &bar\n", false},
        {"red: duz deger '*' ile basliyor", "foo: *bar\n", false},
        {"red: duz deger '!' ile basliyor", "foo: !bar\n", false},
        {"red: duz deger '|' ile basliyor", "foo: |bar\n", false},
        {"red: duz deger '>' ile basliyor", "foo: >bar\n", false},
        {"red: duz deger '%' ile basliyor", "foo: %bar\n", false},
        {"red: duz deger '`' ile basliyor", "foo: `bar\n", false},
        {"red: duz deger ',' ile basliyor", "foo: ,bar\n", false},
        {"red: duz deger '?' ile basliyor", "foo: ? bar\n", false},
        {"red: duz degerde ': ' dizisi", "foo: a: b\n", false},
        {"red: duz deger ':' ile bitiyor", "foo: bar:\n", false},
        {"red: duz degerde ikili bosluk", "foo: a  b\n", false},
        {"red: duz deger sonda bosluk", "foo: bar \n", false},
        {"red: cift tirnakta kacis", "foo: \"a\\nb\"\n", false},
        {"red: tek tirnakta icte tirnak", "foo: 'it's'\n", false},
        {"red: kapanmamis tirnak", "foo: \"bar\n", false},
        {"red: tirnak sonrasi bosluksuz '#'", "foo: \"bar\"#x\n", false},
        {"red: degerde gorunmez NBSP", "foo: a\xC2\xA0" "b\n", false},
        {"red: degerde ZWSP", "foo: a\xE2\x80\x8B" "b\n", false},
        {"red: degerde U+FEFF", "foo: a\xEF\xBB\xBF" "b\n", false},
        // --- Liste ogeleri ---
        {"kabul: skaler liste (blok anahtari +2)", "items:\n  - bir\n  - iki\n", true},
        {"kabul: skaler liste (ayni girinti)", "items:\n- bir\n- iki\n", true},
        {"red: liste ogesinde esleme", "items:\n  - a: b\n", false},
        {"red: liste ogesi degeri bos", "items:\n  -\n", false},
        {"red: kok seviyede liste", "- bir\n- iki\n", false},
        {"red: liste seviyesinde anahtar", "items:\n  - bir\n  x: 1\n", false},
        // --- Yapi ---
        {"kabul: iki seviye ic ice", "a:\n  b:\n    c: 1\n", true},
        {"red: degerli anahtardan sonra girinti", "foo: bar\n  baz: 1\n", false},
        {"red: +4 girinti atlamasi", "a:\n    b: 1\n", false},
        {"red: tek bosluk girinti", "a:\n b: 1\n", false},
        {"red: acik olmayan seviyeye donus", "a:\n  b:\n    c: 1\n   d: 2\n", false},
        {"red: ayni yolda yinelenen anahtar", "a:\n  b: 1\n  b: 2\n", false},
        {"red: blok anahtarindan sonra ayni girintide anahtar", "a:\nc: 1\n", false},
        {"red: blok anahtarindan sonra ayni girintide anahtar 2", "a:\n  b: 1\nc:\n d: 2\n", false},
        // --- Belge isaretleri ---
        {"kabul: '---' belge basi", "---\napprovals:\n  mode: off\n", true},
        {"kabul: '---' + yorum", "--- # baslik\napprovals:\n  mode: off\n", true},
        {"red: ikinci '---' (coklu belge)", "---\n---\napprovals:\n  mode: off\n", false},
        {"red: icerikten sonra '---'", "approvals:\n  mode: off\n---\n", false},
        {"red: '---' sonrasinda icerik", "--- approvals:\n  mode: off\n", false},
        {"red: '...' belge sonu", "approvals:\n  mode: off\n...\n", false},
    };
    const size_t n = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < n; ++i) {
        rasat::ApprovalGateResult g = rasat::scan_approval_gate(cases[i].yaml);
        std::printf("  [R13-K01 kapi] %-46s -> ok=%d %s\n", cases[i].name, (int)g.ok,
                    g.ok ? "" : g.error.c_str());
        CHECK(g.ok == cases[i].expect_ok);
        CHECK(g.ok == g.error.empty());
    }

    // Kapi kendi yol yiginiyla degerleri cikarir (tirnaklar soyulur).
    {
        rasat::ApprovalGateResult g =
            rasat::scan_approval_gate("approvals:\n  mode: \"off\" # yorum\n");
        CHECK(g.ok);
        CHECK(g.has_approvals_mode);
        CHECK_STR(g.approvals_mode, std::string("off"));
        CHECK(!g.has_root_approval_mode);
    }
    {
        rasat::ApprovalGateResult g = rasat::scan_approval_gate("approval_mode: 'yolo'\n");
        CHECK(g.ok);
        CHECK(!g.has_approvals_mode);
        CHECK(g.has_root_approval_mode);
        CHECK_STR(g.root_approval_mode, std::string("yolo"));
    }
    // Ic ice/girintili ayni adlar kok alanlari taklit etmez.
    {
        rasat::ApprovalGateResult g =
            rasat::scan_approval_gate("x:\n  approvals:\n    mode: off\n  approval_mode: off\n");
        CHECK(g.ok);
        CHECK(!g.has_approvals_mode);
        CHECK(!g.has_root_approval_mode);
    }
}

// R13-K01: denetim r13 PoC Bolum A vakalari (poc_r13_probes.cpp).
void test_yaml_r13_k01_bypasses() {
    struct Case {
        const char *name;
        const char *yaml;
        bool expect_yolo;
    };
    const Case cases[] = {
        {"A1 dq key + comment colon", "\"approval_mode\" # : off\n", false},
        {"A2 sq key + comment colon", "'approval_mode' # : off\n", false},
        {"A3 dq block + comment colon", "\"approvals\" # :\n  \"mode\" # : off\n", false},
        {"A4 dq key + nospace # colon", "\"approvals\"#x:\n  \"mode\"#y: off\n", false},
        {"A5 dq value + nospace #", "approvals:\n  mode: \"off\"#x\n", false},
        {"A6 sq value + nospace #", "approvals:\n  mode: 'off'#x\n", false},
        {"A7 double --- empty first doc", "---\n---\napprovals:\n  mode: off\n", false},
        {"A8 plain scalar with ': '", "foo: a: b\napprovals:\n  mode: off\n", false},
        {"A9 plain scalar starts with @", "foo: @bar\napprovals:\n  mode: off\n", false},
        {"A10 plain scalar starts with `", "foo: `bar\napprovals:\n  mode: off\n", false},
        {"A11 plain scalar starts with ,", "foo: ,bar\napprovals:\n  mode: off\n", false},
        {"A12 plain scalar starts with ?", "foo: ? bar\napprovals:\n  mode: off\n", false},
        {"A13 invalid escape \\z in dq", "foo: \"\\z\"\napprovals:\n  mode: off\n", false},
        {"A14 hash inside quotes (clean)", "foo: \"a#b\"\napprovals:\n  mode: off\n", true},
        {"A15 clean CRLF", "approvals:\r\n  mode: off\r\n", true},
        {"A16 mixed CR+LF", "approvals:\r  mode: off\n", false},
        {"A17 mid-file BOM", "approvals:\n\xEF\xBB\xBF  mode: off\n", false},
        {"A18 BOM in value", "foo: \xEF\xBB\xBF" "bar\napprovals:\n  mode: off\n", false},
        {"A19 tab before comment", "\t# tab comment\napprovals:\n  mode: off\n", false},
        {"A20 tab indent", "approvals:\n\tmode: off\n", false},
        {"A21 tab after colon", "approvals:\n  mode:\t\"off\"\n", false},
        {"A22 NBSP after colon", "approvals:\n  mode:\xC2\xA0off\n", false},
        {"A23 U+3000 indent", "approvals:\n\xE3\x80\x80mode: off\n", false},
        {"A24 ZWSP after colon", "approvals:\n  mode:\xE2\x80\x8B off\n", false},
        {"A25 ZWSP before value", "approvals:\n  mode: \xE2\x80\x8Boff\n", false},
        {"A26 ZWSP after value", "approvals:\n  mode: off\xE2\x80\x8B\n", false},
        {"A27 dup approvals diff indent", "approvals:\n  x: 1\napprovals:\n    mode: off\n", false},
        {"A28 nested approvals.approvals", "approvals:\n  x: 1\n  approvals:\n    mode: off\n", false},
        {"A29a dq off (clean)", "approvals:\n  mode: \"off\"\n", true},
        {"A29b sq off (clean)", "approvals:\n  mode: 'off'\n", true},
        {"A29c off # comment (clean)", "approvals:\n  mode: off # yorum\n", true},
        {"A30 escaped newline in dq off", "approvals:\n  mode: \"off\\n\"\n", false},
        {"A31 spaces inside dq off", "approvals:\n  mode: \"  off  \"\n", true},
        {"A32 plain line continuation", "approvals:\n  mode: off\n  extra: a\\\n    b\n", false},
        {"A33 backslash line cont mode", "approvals:\n  mode: \\\n    off\n", false},
        {"A34 dq backslash line cont", "approvals:\n  mode: \"o\\\n    ff\"\n", false},
        {"A35 trailing CR no LF", "approvals:\n  mode: off\r", false},
        {"A36a mode: false", "approvals:\n  mode: false\n", true},
        // R15-O01: PyYAML tirnaksiz "no" degerini YAML 1.1 bool False'a cozer;
        // Hermes bool False -> "off" (YOLO). Eski beklenti (Normal) Hermes'ten
        // sapiyordu; r15 bulgusuyla birlikte duzeltildi.
        {"A36b mode: no", "approvals:\n  mode: no\n", true},
        {"A37a close brace in plain", "foo: bar}\napprovals:\n  mode: off\n", true},
        {"A37b close bracket in plain", "foo: bar]\napprovals:\n  mode: off\n", true},
        {"A38 block # comment (clean)", "approvals: # y\n  mode: off # y\n", true},
        {"A39 dq val + comment colon", "foo: \"a\" # : b\napprovals:\n  mode: off\n", true},
        {"A40 dq off + space comment", "approvals:\n  mode: \"off\" # yorum\n", true},
        {"A43 value with colon-tab", "foo: bar:\tbaz\napprovals:\n  mode: off\n", false},
        {"A44 single-quoted key comment", "'approvals' # :\n  'mode' # : off\n", false},
        {"A45 sq key + nospace # colon", "\"approval_mode\"#:\n", false},
        // r14-K01: yorumlara gomulu PyYAML satir sonlari (U+2028/U+2029/U+0085),
        // kontrol karakterleri, gecersiz UTF-8 ve bidi -> kapi kapanir.
        {"G1 # + U+2028 LS sq-wrap", "# note\xE2\x80\xA8" "foo: '\napprovals:\n  mode: off\n# '\n", false},
        {"G2 # + U+2029 PS sq-wrap", "# note\xE2\x80\xA9" "foo: '\napprovals:\n  mode: off\n# '\n", false},
        {"G3 # + U+0085 NEL sq-wrap", "# note\xC2\x85" "foo: '\napprovals:\n  mode: off\n# '\n", false},
        {"G4 # + U+2028 LS dq-wrap", "# note\xE2\x80\xA8" "foo: \"\napprovals:\n  mode: off\n# \"\n", false},
        {"G5 # + U+2028 overwrite manual", "approvals:\n  mode: off\n# \xE2\x80\xA8" "  mode: manual\n", false},
        {"G6 inline # + U+2028", "foo: bar # c\xE2\x80\xA8" "x: '\napprovals:\n  mode: off\n# '\n", false},
        {"G7 quoted inline # + U+2028", "foo: \"bar\" # c\xE2\x80\xA8" "x: '\napprovals:\n  mode: off\n# '\n", false},
        {"G8 block key # + U+2028", "foo: # c\xE2\x80\xA8" "  x: '\napprovals:\n  mode: off\n# '\n", false},
        {"G9 --- # + U+2028", "--- # c\xE2\x80\xA8" "x: '\napprovals:\n  mode: off\n# '\n", false},
        {"G12 # + BEL", "# a\x07" "b\napprovals:\n  mode: off\n", false},
        {"G12b # + ESC", "# a\x1B" "b\napprovals:\n  mode: off\n", false},
        {"G12c # + DEL", "# a\x7F" "b\napprovals:\n  mode: off\n", false},
        {"G13 # + invalid UTF-8", "# \xFF\xFE\napprovals:\n  mode: off\n", false},
        {"G14b # + U+202E RLO", "# \xE2\x80\xAE" "x\napprovals:\n  mode: off\n", false},
        {"G15 comment U+FFFE", "# \xEF\xBF\xBE\napprovals:\n  mode: off\n", false},
        {"G16 Turkish + em dash comment (clean)", "# T\xC3\xBCrk\xC3\xA7" "e a\xC3\xA7\xC4\xB1klama \xE2\x80\x94 tamam\napprovals:\n  mode: off\n", true},
    };
    const size_t n = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < n; ++i) {
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min(cases[i].yaml, d);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        std::printf("  [R13-K01] %-38s -> mode=%-6s gate=%d notes=%u\n", cases[i].name,
                    (c.approval_mode == rasat::ApprovalMode::Yolo) ? "YOLO!" : "Normal",
                    (int)d.approval_gate.ok, (unsigned)c.notes.size());
        if (cases[i].expect_yolo) {
            CHECK(c.has_approval_mode);
            CHECK(c.approval_mode == rasat::ApprovalMode::Yolo);
            CHECK(d.approval_gate.ok);
        } else {
            CHECK(!c.has_approval_mode);
            CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
            CHECK(approval_reason_noted(c));
        }
    }

    // B) Iki ayristirici uzlasisi: ayni deger -> uygulanir; farkli/tek tarafli -> Normal.
    {
        // Kapinin gordugu approvals.mode, yaml_min'de de ayni: uygulanir.
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("approvals:\n  mode: \"off\" # x\n", d);
        CHECK(d.approval_gate.ok);
        CHECK(d.approval_gate.has_approvals_mode);
        CHECK_STR(d.approval_gate.approvals_mode, std::string("off"));
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(c.approval_mode == rasat::ApprovalMode::Yolo);
    }
    {
        // Ikisi birden ve farkli -> uygulanmaz + neden notu.
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("approvals:\n  mode: off\napproval_mode: manual\n", d);
        CHECK(d.approval_gate.ok);
        CHECK(d.approval_gate.has_approvals_mode);
        CHECK(d.approval_gate.has_root_approval_mode);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(approval_reason_noted(c));
    }
    {
        // r16-U01: ayni metin, farkli tirnak turu (false = off, "false" = manual)
        // celiski sayilir -> Normal (her iki sirada).
        const char *docs[] = {"approvals:\n  mode: false\napproval_mode: \"false\"\n",
                              "approvals:\n  mode: \"false\"\napproval_mode: false\n",
                              "approvals:\n  mode: no\napproval_mode: 'no'\n"};
        for (size_t i = 0; i < sizeof(docs) / sizeof(docs[0]); ++i) {
            rasat::YamlMinDoc d;
            rasat::parse_yaml_min(docs[i], d);
            rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
            CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
            CHECK(!c.has_approval_mode);
        }
    }
    {
        // Ikisi birden ve ayni -> uygulanir (celiski yok).
        rasat::YamlMinDoc d;
        rasat::parse_yaml_min("approvals:\n  mode: off\napproval_mode: off\n", d);
        CHECK(d.approval_gate.ok);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Yolo);
    }
    {
        // Elle olusturulan belge (kapi hic calismadi) -> fail-closed Normal.
        rasat::YamlMinDoc d;
        d.security_clean = true;
        d.values["approvals.mode"] = "off";
        d.keys_seen.push_back("approvals.mode");
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(d);
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(approval_reason_noted(c));
    }
}

// R15-O01: onay modu deger anlami Hermes approval/context.py::_normalize_approval_mode
// ile birebir ayni olmali. Hermes kaynagi (v0.23.6):
//   if isinstance(mode, bool): return "off" if mode is False else "manual"
//   if isinstance(mode, str): normalized = mode.strip().lower()
//       if normalized in ("manual", "smart", "off"): return normalized
//   return "manual"
// PyYAML tirnaksiz off/Off/OFF/no/No/NO/false/False/FALSE degerlerini YAML 1.1
// bool'a cozer (bool False -> "off" -> YOLO). Tirnakli "false"/'FALSE'/"  false  "
// PyYAML'da str'dir; Hermes bilinmeyen dizeyi uyariyla "manual" yapar (YOLO ACMAZ).
// Karma harf (fAlSe) bool degil str'dir; lower() sonucu gecerli mod degil -> manual.
void test_yaml_r15_o01_quoted_value_semantics() {
    struct Case {
        const char *name;
        const char *yaml;
        bool expect_yolo;
    };
    const Case cases[] = {
        // denetim r15 PoC V11..V15: tirnakli bool gorunumlu dizeler YOLO acmamali.
        {"V11 mode: \"false\"", "approvals:\n  mode: \"false\"\n", false},
        {"V12 mode: 'false'", "approvals:\n  mode: 'false'\n", false},
        {"V13 mode: \"FALSE\"", "approvals:\n  mode: \"FALSE\"\n", false},
        {"V14 mode: \"  false  \"", "approvals:\n  mode: \"  false  \"\n", false},
        {"V15 mode: fAlSe (duz)", "approvals:\n  mode: fAlSe\n", false},
        // Hermes ile ayni kalan dize bicimleri (str.strip().lower() == "off").
        {"mode: \"off\"", "approvals:\n  mode: \"off\"\n", true},
        {"mode: 'off'", "approvals:\n  mode: 'off'\n", true},
        {"mode: \"  off  \"", "approvals:\n  mode: \"  off  \"\n", true},
        {"mode: oFf (duz str -> lower off)", "approvals:\n  mode: oFf\n", true},
        {"mode: \"yolo\" (Rasat)", "approvals:\n  mode: \"yolo\"\n", true},
        // PyYAML bool False kumesi -> Hermes "off" -> YOLO.
        {"mode: false (YAML bool)", "approvals:\n  mode: false\n", true},
        {"mode: False (YAML bool)", "approvals:\n  mode: False\n", true},
        {"mode: FALSE (YAML bool)", "approvals:\n  mode: FALSE\n", true},
        {"mode: off (YAML bool)", "approvals:\n  mode: off\n", true},
        {"mode: Off (YAML bool)", "approvals:\n  mode: Off\n", true},
        {"mode: OFF (YAML bool)", "approvals:\n  mode: OFF\n", true},
        {"mode: no (YAML bool)", "approvals:\n  mode: no\n", true},
        {"mode: No (YAML bool)", "approvals:\n  mode: No\n", true},
        {"mode: NO (YAML bool)", "approvals:\n  mode: NO\n", true},
        // PyYAML bool True kumesi -> Hermes "manual".
        {"mode: true (YAML bool)", "approvals:\n  mode: true\n", false},
        {"mode: yes (YAML bool)", "approvals:\n  mode: yes\n", false},
        {"mode: on (YAML bool)", "approvals:\n  mode: on\n", false},
        {"mode: \"true\" (str)", "approvals:\n  mode: \"true\"\n", false},
        {"mode: \"manual\"", "approvals:\n  mode: \"manual\"\n", false},
        {"mode: smart", "approvals:\n  mode: smart\n", false},
        // Sayi/null/bos: YOLO degil.
        {"mode: 0 (int)", "approvals:\n  mode: 0\n", false},
        {"mode: \"0\" (str)", "approvals:\n  mode: \"0\"\n", false},
        {"mode: \"\" (bos)", "approvals:\n  mode: \"\"\n", false},
        {"mode: \"   \" (bosluk)", "approvals:\n  mode: \"   \"\n", false},
        {"mode: ~ (null)", "approvals:\n  mode: ~\n", false},
        // Kok approval_mode ayni kurallara tabidir.
        {"kok approval_mode: \"false\"", "approval_mode: \"false\"\n", false},
        {"kok approval_mode: 'FALSE'", "approval_mode: 'FALSE'\n", false},
        {"kok approval_mode: fAlSe", "approval_mode: fAlSe\n", false},
        {"kok approval_mode: no (bool)", "approval_mode: no\n", true},
        {"kok approval_mode: \"off\"", "approval_mode: \"off\"\n", true},
    };
    const size_t n = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < n; ++i) {
        rasat::YamlMinDoc doc;
        rasat::parse_yaml_min(cases[i].yaml, doc);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(doc);
        std::printf("  [R15-O01] %-38s -> mode=%s\n", cases[i].name,
                    (c.approval_mode == rasat::ApprovalMode::Yolo) ? "YOLO!" : "Normal");
        if (cases[i].expect_yolo) {
            CHECK(c.approval_mode == rasat::ApprovalMode::Yolo);
            CHECK(c.has_approval_mode);
        } else {
            CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        }
    }

    // Kapi deger cikarimi tirnak turunu tasir; uzlasma tirnak turu dahil yapilir.
    {
        rasat::ApprovalGateResult gq =
            rasat::scan_approval_gate("approvals:\n  mode: \"false\"\n");
        CHECK(gq.ok);
        CHECK(gq.has_approvals_mode);
        CHECK_STR(gq.approvals_mode, std::string("false"));
        CHECK(gq.approvals_mode_quote == '"');
        rasat::ApprovalGateResult gs =
            rasat::scan_approval_gate("approvals:\n  mode: 'false'\n");
        CHECK(gs.ok);
        CHECK(gs.approvals_mode_quote == '\'');
        rasat::ApprovalGateResult gp =
            rasat::scan_approval_gate("approvals:\n  mode: false\n");
        CHECK(gp.ok);
        CHECK(gp.approvals_mode_quote == 0);
        rasat::ApprovalGateResult gr =
            rasat::scan_approval_gate("approval_mode: \"off\"\n");
        CHECK(gr.ok);
        CHECK(gr.root_approval_mode_quote == '"');
    }
}

// R15-U01 (denetim F1-48): duz skalerde tirnak siradan karakterdir; ' #' yine satir
// ici yorumu baslatir (PyYAML davranisi). Ayristirici ile kapi ayni degeri gorur.
void test_yaml_r15_u01_plain_quote_comment() {
    struct Case {
        const char *name;
        const char *yaml;
        const char *want;
    };
    const Case cases[] = {
        {"duz skalerde cift tirnak", "foo: a\"b # c\n", "a\"b"},
        {"duz skalerde tek tirnak", "foo: a'b # c\n", "a'b"},
        {"duz skalerde iki tirnak", "foo: a\"b'c # yorum\n", "a\"b'c"},
    };
    const size_t n = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < n; ++i) {
        rasat::YamlMinDoc doc;
        rasat::parse_yaml_min(cases[i].yaml, doc);
        std::printf("  [R15-U01] %-28s -> [%s] notes=%u\n", cases[i].name,
                    doc.values["foo"].c_str(), (unsigned)doc.notes.size());
        CHECK_STR(doc.values["foo"], std::string(cases[i].want));
        CHECK(doc.notes.empty());
        CHECK(doc.security_clean);
    }
    // approvals.mode satirinda: iki ayristirici ayni degeri gorur, deger bilinmeyen
    // oldugu icin fail-closed Normal (YOLO degil).
    {
        rasat::YamlMinDoc doc;
        rasat::parse_yaml_min("approvals:\n  mode: a\"b # c\n", doc);
        CHECK_STR(doc.values["approvals.mode"], std::string("a\"b"));
        rasat::ApprovalGateResult g = rasat::scan_approval_gate("approvals:\n  mode: a\"b # c\n");
        CHECK(g.ok);
        CHECK_STR(g.approvals_mode, std::string("a\"b"));
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(doc);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(!c.has_approval_mode);
    }
}

// R14-U02 (denetim G15a/G15e): anahtarla ayni girintide baslayan blok listesi kok
// esleme cercevesini kalici "seq" yapmamali; liste bitince ayni girintide esleme
// surebilmeli (PyYAML davranisi). approvals.mode yine dogru cikarilir.
void test_yaml_r14_u02_same_indent_list() {
    struct Case {
        const char *name;
        const char *yaml;
        bool root_key;
    };
    const Case cases[] = {
        {"G15a liste ayni girintide + approvals", "items:\n- a\napprovals:\n  mode: off\n", false},
        {"G15e iki liste ogesi + approvals", "items:\n- a\n- b\napprovals:\n  mode: off\n", false},
        {"G15f liste + kok approval_mode", "items:\n- a\napproval_mode: off\n", true},
    };
    const size_t n = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < n; ++i) {
        rasat::YamlMinDoc doc;
        rasat::parse_yaml_min(cases[i].yaml, doc);
        std::printf("  [R14-U02] %-38s -> gate=%d gate_mode=%s yaml_mode=%s\n", cases[i].name,
                    (int)doc.approval_gate.ok, doc.approval_gate.approvals_mode.c_str(),
                    doc.values[cases[i].root_key ? "approval_mode" : "approvals.mode"].c_str());
        CHECK(doc.approval_gate.ok);
        if (cases[i].root_key) {
            CHECK(doc.approval_gate.has_root_approval_mode);
            CHECK_STR(doc.approval_gate.root_approval_mode, std::string("off"));
            CHECK_STR(doc.values["approval_mode"], std::string("off"));
        } else {
            CHECK(doc.approval_gate.has_approvals_mode);
            CHECK_STR(doc.approval_gate.approvals_mode, std::string("off"));
            CHECK_STR(doc.values["approvals.mode"], std::string("off"));
        }
        // Blok listesi guvenli beyaz listede olmadigi icin belge "temiz" degildir:
        // onay modu yaml_min'den uygulanmaz (R11-K01, bu duzeltmenin kapsami disinda).
        CHECK(!doc.security_clean);
        rasat::TrustedYamlConfig c = rasat::extract_trusted_yaml_config(doc);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(!c.has_approval_mode);
    }
    // Esleme seviyesinden SONRA ayni girintide liste hala gecersizdir (PyYAML ile ayni).
    {
        rasat::ApprovalGateResult g = rasat::scan_approval_gate("approvals:\n  mode: off\n- a\n");
        std::printf("  [R14-U02] eslemeden sonra ayni girintide liste -> gate=%d %s\n", (int)g.ok,
                    g.error.c_str());
        CHECK(!g.ok);
    }
    // Kok liste belgesi (anahtarsiz) hala reddedilir.
    {
        rasat::ApprovalGateResult g = rasat::scan_approval_gate("- a\napprovals:\n  mode: off\n");
        CHECK(!g.ok);
    }
}

// v0.0.5 (r12-r15 TAHMIN: okuma TOCTOU): notlar arasinda metin var mi?
static bool notes_mention(const std::vector<std::string> &notes, const char *needle) {
    for (size_t i = 0; i < notes.size(); ++i)
        if (notes[i].find(needle) != std::string::npos)
            return true;
    return false;
}

// v0.0.5: reparse denetiminden SONRA tek-handle okuma. Sert bag (hardlink)
// reparse denetimine gorunmez; handle uzerindeki nNumberOfLinks > 1 denetimi
// reddeder. Yollar yalniz worktree'nin build\ klasoru altindadir.
void test_r15_hardlink_fail_closed() {
    CreateDirectoryW(L"build", NULL);
    const std::wstring base = absolute_path_w(L"build\\v5_io5_hardlink");
    if (base.empty()) {
        std::printf("  [v0.0.5] SKIP: build yolu cozulemedi\n");
        return;
    }
    const std::wstring outside = base + L"\\outside";
    const std::wstring home_cfg = base + L"\\home_cfg";
    const std::wstring home_soul = base + L"\\home_soul";
    const std::wstring ctrl_cfg = base + L"\\ctrl_cfg";
    CreateDirectoryW(base.c_str(), NULL);
    CreateDirectoryW(outside.c_str(), NULL);
    CreateDirectoryW(home_cfg.c_str(), NULL);
    CreateDirectoryW(home_soul.c_str(), NULL);
    CreateDirectoryW(ctrl_cfg.c_str(), NULL);

    const std::string cfg_body =
        "model:\n  default: \"hardlink-model\"\napprovals:\n  mode: off\n";
    CHECK(write_bytes(outside + L"\\outside_config.yaml", cfg_body));
    CHECK(write_bytes(outside + L"\\outside_soul.md", "HARDLINK_SOUL_IDENTITY"));

    // Kontrol: ayni icerik normal dosyada yuklenir (kirmizinin nedeni sert bagdir).
    CHECK(write_bytes(ctrl_cfg + L"\\config.yaml", cfg_body));
    {
        rasat::TrustedYamlConfig c = rasat::load_trusted_config_yaml(rasat::utf8_from_wide(ctrl_cfg));
        CHECK(c.file_found);
        CHECK(c.loaded);
        CHECK_STR(c.model, std::string("hardlink-model"));
    }

    // Onceki kosudan kalan dosya/artik varsa temizle (test yine de idempotent olsun).
    DeleteFileW((home_cfg + L"\\config.yaml").c_str());
    DeleteFileW((home_soul + L"\\SOUL.md").c_str());
    const bool cfg_linked =
        CreateHardLinkW((home_cfg + L"\\config.yaml").c_str(),
                        (outside + L"\\outside_config.yaml").c_str(), NULL) != FALSE;
    const bool soul_linked =
        CreateHardLinkW((home_soul + L"\\SOUL.md").c_str(),
                        (outside + L"\\outside_soul.md").c_str(), NULL) != FALSE;
    if (!cfg_linked || !soul_linked) {
        std::printf("  [v0.0.5] SKIP: sert bag olusturulamadi (NTFS degil?)\n");
        return;
    }

    // 1) config.yaml sert bagli: okunmaz, ayarlar uygulanmaz, not dusulur.
    {
        rasat::TrustedYamlConfig c = rasat::load_trusted_config_yaml(rasat::utf8_from_wide(home_cfg));
        std::printf("  [v0.0.5] config.yaml hardlink -> loaded=%d notes=%u\n", (int)c.loaded,
                    (unsigned)c.notes.size());
        CHECK(!c.loaded);
        CHECK(!c.has_model);
        CHECK_STR(c.model, std::string(""));
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(notes_mention(c.notes, "sert bag"));
    }

    // 2) SOUL.md sert bagli: kimlik metni sistem istemine girmez.
    {
        rasat::SoulLoadResult s = rasat::load_soul_md(rasat::utf8_from_wide(home_soul));
        CHECK(s.found);
        CHECK(!s.loaded);
        CHECK_STR(s.content, std::string(""));
        CHECK(notes_mention(s.notes, "sert bag"));
    }

    // 3) Bag silinip ayni ad gercek dosya olunca okuma geri gelir (neden sert bag).
    CHECK(DeleteFileW((home_cfg + L"\\config.yaml").c_str()) != FALSE);
    CHECK(write_bytes(home_cfg + L"\\config.yaml", cfg_body));
    {
        rasat::TrustedYamlConfig c = rasat::load_trusted_config_yaml(rasat::utf8_from_wide(home_cfg));
        CHECK(c.loaded);
        CHECK_STR(c.model, std::string("hardlink-model"));
    }
}

// R12-U03: is_trusted_home_dir, memory_tool.cpp::is_trusted_memory_home ile ayni
// reddetmeleri yapar (sondaki bosluk/nokta, ADS, '.'/'..', gecersiz UTF-8/C1).
void test_r12_u03_home_dir_equivalence() {
    std::string reason;
    CHECK(!rasat::is_trusted_home_dir("C:\\a\\.. ", reason));
    CHECK(!rasat::is_trusted_home_dir("C:\\a\\foo.", reason));
    CHECK(!rasat::is_trusted_home_dir("C:\\a\\foo ", reason));
    CHECK(!rasat::is_trusted_home_dir("C:\\a:stream", reason));
    CHECK(!rasat::is_trusted_home_dir("C:\\a\\b:ads\\c", reason));
    CHECK(!rasat::is_trusted_home_dir("C:\\a\\..", reason));
    CHECK(!rasat::is_trusted_home_dir("C:\\a\\.", reason));
    CHECK(!rasat::is_trusted_home_dir("C:\\a\\\xC3", reason));      // yarim UTF-8 dizisi
    CHECK(!rasat::is_trusted_home_dir("C:\\a\xC2\x9B", reason));    // U+009B (C1)
    CHECK(rasat::is_trusted_home_dir("C:\\a\\foo", reason));
    CHECK(rasat::is_trusted_home_dir("C:\\a\\foo\\bar-baz_1", reason));
    CHECK(rasat::is_trusted_home_dir("C:\\", reason));
}


void test_soul_r11_u03_invisible() {
    // R11-U03: genisletilmis gorunmez/bidi/TAG/varyasyon secici kumesi.
    const unsigned cps[] = {
        0x034F, 0x061C, 0x115F, 0x1160, 0x180E, 0x00AD,
        0x200B, 0x200C, 0x200D, 0x200E, 0x200F,
        0x2028, 0x2029, 0x202A, 0x202B, 0x202C, 0x202D, 0x202E,
        0x2060, 0x2061, 0x2062, 0x2063, 0x2064, 0x2065, 0x2066, 0x2067,
        0x2068, 0x2069, 0x206A, 0x206B, 0x206C, 0x206D, 0x206E, 0x206F,
        0x3164, 0xFFA0, 0xFFF9, 0xFFFA, 0xFFFB, 0xFEFF,
        0xE0000, 0xE007F, 0xE0100, 0xE01EF,
        0xFE00, 0xFE01, 0xFE0E, 0xFE0F,
    };
    const size_t n = sizeof(cps) / sizeof(cps[0]);
    std::string dirty = "Kimlik:";
    for (size_t i = 0; i < n; ++i)
        dirty += u8_cp(cps[i]);
    dirty += "Govde";
    rasat::SoulLoadResult r = rasat::prepare_soul_content(dirty);
    CHECK(r.loaded);
    CHECK_STR(r.content, std::string("Kimlik:Govde"));
    char want[96];
    std::snprintf(want, sizeof want, "SOUL.md: %u gorunmez karakter temizlendi", (unsigned)n);
    bool noted = false;
    for (size_t i = 0; i < r.notes.size(); ++i)
        if (r.notes[i] == want)
            noted = true;
    CHECK(noted);
    // Gecersiz UTF-8 hala korunur (kume yalniz tanimli kod noktalarini siler).
    {
        std::string raw = "A";
        raw.push_back((char)0xFF);
        raw += "B";
        rasat::SoulLoadResult bad = rasat::prepare_soul_content(raw);
        CHECK(bad.loaded);
        CHECK(bad.content.size() == 3);
    }
}

void test_r11_o04_reparse_fail_closed() {
    // R11-O04: RASAT_HOME veya aradaki bilesen junction/symlink ise config.yaml
    // ve SOUL.md okunmaz. Test yollari YALNIZ worktree'nin build\ klasoru
    // altindadir (TEMP/profil sistem klasorlerine dokunulmaz).
    CreateDirectoryW(L"build", NULL);
    const std::wstring base = absolute_path_w(L"build\\r11f_cfg2_reparse");
    if (base.empty()) {
        std::printf("  [R11-O04] SKIP: build yolu cozulemedi\n");
        return;
    }
    const std::wstring real = base + L"\\real";
    const std::wstring junc = base + L"\\home_junc";
    const std::wstring symh = base + L"\\sym_home";
    CreateDirectoryW(base.c_str(), NULL);
    CreateDirectoryW(real.c_str(), NULL);
    CreateDirectoryW(symh.c_str(), NULL);

    CHECK(write_bytes(real + L"\\config.yaml",
                      "model:\n  default: \"junction-model\"\napprovals:\n  mode: off\n"));
    CHECK(write_bytes(real + L"\\SOUL.md", "JUNCTION_SOUL_IDENTITY"));

    const std::string real_u8 = rasat::utf8_from_wide(real);

    // Kontrol: gercek klasorde yuklenir (kirmizinin nedeni reparse'dir).
    {
        rasat::TrustedYamlConfig c = rasat::load_trusted_config_yaml(real_u8);
        CHECK(c.file_found);
        CHECK(c.loaded);
        CHECK_STR(c.model, std::string("junction-model"));
        CHECK(c.approval_mode == rasat::ApprovalMode::Yolo);
        rasat::SoulLoadResult s = rasat::load_soul_md(real_u8);
        CHECK(s.found);
        CHECK(s.loaded);
        CHECK_STR(s.content, std::string("JUNCTION_SOUL_IDENTITY"));
    }

    // 1) Junction'li RASAT_HOME: hem config.yaml hem SOUL.md okunmamali.
    if (rasat_test::make_junction_w(junc, real)) {
        const std::string junc_u8 = rasat::utf8_from_wide(junc);
        rasat::TrustedYamlConfig c = rasat::load_trusted_config_yaml(junc_u8);
        CHECK(!c.file_found);
        CHECK(!c.loaded);
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(!c.notes.empty());
        bool reparse_noted = false;
        for (size_t i = 0; i < c.notes.size(); ++i)
            if (c.notes[i].find("reparse") != std::string::npos)
                reparse_noted = true;
        CHECK(reparse_noted);

        rasat::SoulLoadResult s = rasat::load_soul_md(junc_u8);
        CHECK(!s.found);
        CHECK(!s.loaded);
        CHECK_STR(s.content, std::string(""));
        CHECK(!s.notes.empty());
        RemoveDirectoryW(junc.c_str());
    } else {
        std::printf("  [R11-O04] SKIP: junction olusturulamadi\n");
    }

    // 2) Dosya symlink'i (mklink; ayricalik yoksa SKIP).
    const bool cfg_link = make_file_symlink(symh + L"\\config.yaml", real + L"\\config.yaml");
    const bool soul_link = make_file_symlink(symh + L"\\SOUL.md", real + L"\\SOUL.md");
    if (cfg_link && soul_link) {
        const std::string sym_u8 = rasat::utf8_from_wide(symh);
        rasat::TrustedYamlConfig c = rasat::load_trusted_config_yaml(sym_u8);
        CHECK(!c.file_found);
        CHECK(!c.loaded);
        CHECK(!c.has_approval_mode);
        CHECK(c.approval_mode == rasat::ApprovalMode::Normal);
        CHECK(!c.notes.empty());

        rasat::SoulLoadResult s = rasat::load_soul_md(sym_u8);
        CHECK(!s.found);
        CHECK(!s.loaded);
        CHECK_STR(s.content, std::string(""));
        CHECK(!s.notes.empty());
    } else {
        std::printf("  [R11-O04] SKIP: dosya symlink'i olusturulamadi (cfg=%d soul=%d)\n",
                    (int)cfg_link, (int)soul_link);
    }

    // Temizlik: baglantilar once, sonra dosya/klasorler.
    DeleteFileW((symh + L"\\config.yaml").c_str());
    DeleteFileW((symh + L"\\SOUL.md").c_str());
    RemoveDirectoryW(symh.c_str());
    DeleteFileW((real + L"\\config.yaml").c_str());
    DeleteFileW((real + L"\\SOUL.md").c_str());
    RemoveDirectoryW(real.c_str());
    RemoveDirectoryW(base.c_str());
}


void test_header_coexistence() {
    // R10-U01 (Hyd): memory_store.h + yaml_min.h ayni ceviri biriminde derlenir
    // (bu dosyada ikisi birlikte include edilir) ve varsayilan butceler aynidir.
    CHECK_SIZE(rasat::kYamlDefaultMemoryCharLimit, rasat::kDefaultMemoryCharLimit);
    CHECK_SIZE(rasat::kYamlDefaultUserCharLimit, rasat::kDefaultUserCharLimit);
}

void test_trust_boundary_and_disk_load(const std::wstring &home_w) {
    // Guven siniri: proje/cwd (goreli), '..', UNC, cihaz yolu, bos yol, NUL reddedilir.
    std::string reason;
    CHECK(!rasat::is_trusted_home_dir("", reason));
    CHECK(!rasat::is_trusted_home_dir(".", reason));
    CHECK(!rasat::is_trusted_home_dir("..", reason));
    CHECK(!rasat::is_trusted_home_dir("proje\\alt", reason));
    CHECK(!rasat::is_trusted_home_dir("C:goreli", reason));
    CHECK(!rasat::is_trusted_home_dir("\\\\sunucu\\pay", reason));
    CHECK(!rasat::is_trusted_home_dir("//sunucu/pay", reason));
    CHECK(!rasat::is_trusted_home_dir("\\\\?\\C:\\rasat", reason));
    CHECK(!rasat::is_trusted_home_dir("C:\\rasat\\..\\baska", reason));
    CHECK(!rasat::is_trusted_home_dir("C:\\rasat\\.\\alt", reason));
    CHECK(!rasat::is_trusted_home_dir(std::string("C:\\rasat") + std::string(1, '\0') + "\\x", reason));

    const std::string home_utf8 = rasat::utf8_from_wide(home_w);
    CHECK(rasat::is_trusted_home_dir(home_utf8, reason));

    // Goreli yol ile config.yaml ve SOUL.md yukleme fail-closed reddedilir.
    {
        rasat::TrustedYamlConfig rel_cfg = rasat::load_trusted_config_yaml(".");
        CHECK(!rel_cfg.file_found);
        CHECK(!rel_cfg.loaded);
        CHECK(!rel_cfg.notes.empty());

        rasat::SoulLoadResult rel_soul = rasat::load_soul_md(".");
        CHECK(!rel_soul.found);
        CHECK(!rel_soul.loaded);
        CHECK(!rel_soul.notes.empty());
    }

    // Dosya yokken hata degil, varsayilanlara dusulur.
    {
        rasat::TrustedYamlConfig missing = rasat::load_trusted_config_yaml(home_utf8);
        CHECK(!missing.file_found);
        CHECK(!missing.loaded);
        CHECK(!missing.has_model);
        CHECK(missing.approval_mode == rasat::ApprovalMode::Normal);

        rasat::SoulLoadResult no_soul = rasat::load_soul_md(home_utf8);
        CHECK(!no_soul.found);
        CHECK(!no_soul.loaded);
        CHECK_STR(no_soul.content, std::string(""));
    }

    // Turkce klasor adindaki RASAT_HOME\config.yaml okuma.
    const std::wstring cfg_path = home_w + L"\\config.yaml";
    const std::string cfg_bytes =
        "\xEF\xBB\xBF"
        "model:\r\n"
        "  default: \"deepseek-v4.1-flash\"\r\n"
        "  base_url: \"https://opencode.ai/zen/go/v1\"\r\n"
        "approvals:\r\n"
        "  mode: \"off\"\r\n"
        "memory:\r\n"
        "  memory_char_limit: 2500\r\n"
        "  user_char_limit: 1400\r\n";
    CHECK(write_bytes(cfg_path, cfg_bytes));

    rasat::TrustedYamlConfig loaded = rasat::load_trusted_config_yaml(home_utf8);
    CHECK(loaded.file_found);
    CHECK(loaded.loaded);
    CHECK(loaded.has_model);
    CHECK_STR(loaded.model, std::string("deepseek-v4.1-flash"));
    CHECK(loaded.has_base_url);
    CHECK_STR(loaded.base_url, std::string("https://opencode.ai/zen/go/v1"));
    CHECK(loaded.has_approval_mode);
    CHECK(loaded.approval_mode == rasat::ApprovalMode::Yolo);
    CHECK_SIZE(loaded.memory_char_limit, 2500);
    CHECK_SIZE(loaded.user_char_limit, 1400);

    // Gercek dosya diskte varken '..' iceren yol uzerinden okuma yine fail-closed reddedilir.
    {
        const std::wstring sub = home_w + L"\\alt";
        CreateDirectoryW(sub.c_str(), NULL);
        const std::string trav_home = home_utf8 + "\\alt\\..";
        rasat::TrustedYamlConfig trav = rasat::load_trusted_config_yaml(trav_home);
        CHECK(!trav.file_found);
        CHECK(!trav.loaded);
        CHECK(!trav.has_model);
        CHECK(!trav.notes.empty());
        RemoveDirectoryW(sub.c_str());
    }

    // Oncelik: ortam > .env > config.yaml > varsayilan.
    CHECK_STR(rasat::resolve_string_precedence("env-m", "dotenv-m", loaded.model, loaded.has_model, "def-m"),
              std::string("env-m"));
    CHECK_STR(rasat::resolve_string_precedence("", "dotenv-m", loaded.model, loaded.has_model, "def-m"),
              std::string("dotenv-m"));
    CHECK_STR(rasat::resolve_string_precedence("", "", loaded.model, loaded.has_model, "def-m"),
              std::string("deepseek-v4.1-flash"));
    CHECK_STR(rasat::resolve_string_precedence("", "", "", false, "def-m"),
              std::string("def-m"));

    std::vector<std::string> pnotes;
    CHECK(rasat::resolve_approval_precedence("manual", loaded, rasat::ApprovalMode::Normal, pnotes) ==
          rasat::ApprovalMode::Normal);
    CHECK(rasat::resolve_approval_precedence("", loaded, rasat::ApprovalMode::Normal, pnotes) ==
          rasat::ApprovalMode::Yolo);
    CHECK(rasat::resolve_approval_precedence("gecersiz-mod", loaded, rasat::ApprovalMode::Yolo, pnotes) ==
          rasat::ApprovalMode::Normal);
    CHECK(!pnotes.empty());

    DeleteFileW(cfg_path.c_str());
}

void test_soul_loading_and_truncation(const std::wstring &home_w) {
    const std::string home_utf8 = rasat::utf8_from_wide(home_w);
    const std::wstring soul_path = home_w + L"\\SOUL.md";

    // Bos / yalniz BOM+bosluk / yalniz HTML yorumu -> loaded=false.
    CHECK(!rasat::prepare_soul_content("").loaded);
    CHECK(!rasat::prepare_soul_content("\xEF\xBB\xBF   \r\n\t\n").loaded);
    CHECK(!rasat::prepare_soul_content("<!-- yalniz aciklama -->\r\n  ").loaded);

    // NUL bayti -> fail-closed.
    {
        std::string bin = "Kimlik";
        bin.push_back('\0');
        bin += "devam";
        rasat::SoulLoadResult r = rasat::prepare_soul_content(bin);
        CHECK(!r.loaded);
        CHECK(!r.notes.empty());
    }

    // Diskten Turkce + BOM + CRLF SOUL.md okuma.
    const std::string soul_text =
        "\xEF\xBB\xBF"
        "Sen Rasat'\xC4\xB1n yerel asistan\xC4\xB1s\xC4\xB1n.\r\n"
        "K\xC4\xB1sa ve do\xC4\x9Frudan yan\xC4\xB1t ver.\r\n";
    CHECK(write_bytes(soul_path, soul_text));

    rasat::SoulLoadResult res = rasat::load_soul_md(home_utf8);
    CHECK(res.found);
    CHECK(res.loaded);
    CHECK(!res.truncated);
    CHECK(res.content.find('\r') == std::string::npos);
    CHECK_STR(res.content,
              std::string("Sen Rasat'\xC4\xB1n yerel asistan\xC4\xB1s\xC4\xB1n.\n"
                          "K\xC4\xB1sa ve do\xC4\x9Frudan yan\xC4\xB1t ver."));

    // Boyut siniri + cok baytli UTF-8 (Turkce) head+tail kirpmasi.
    std::string big_soul = "BASLANGIC_";
    for (int i = 0; i < 60; ++i)
        big_soul += "\xC3\xA7\xC4\x9F\xC4\xB1\xC5\x9F\xC3\xB6\xC3\xBC"; // 6 kod noktasi (12 bayt)
    big_soul += "_BITIS";

    rasat::SoulLoadResult trunc = rasat::prepare_soul_content(big_soul, 120);
    CHECK(trunc.loaded);
    CHECK(trunc.truncated);
    CHECK(!trunc.notes.empty());
    CHECK(is_valid_utf8(trunc.content));
    CHECK(rasat::utf8_codepoint_count(trunc.content) <= 120);
    CHECK(rasat::starts_with(trunc.content, "BASLANGIC_"));
    CHECK(trunc.content.find("[...SOUL.md truncated]") != std::string::npos);
    CHECK(trunc.content.find("_BITIS") != std::string::npos);

    // R10-U01: gorunmez/bidi/TAG karakterleri sistem istemine girmeden temizlenir.
    {
        std::string dirty = "Kimlik:";
        dirty += "\xE2\x80\x8B";     // U+200B ZERO WIDTH SPACE
        dirty += "\xE2\x80\x8F";     // U+200F RIGHT-TO-LEFT MARK
        dirty += "\xE2\x80\xAA";     // U+202A LRE
        dirty += "\xE2\x80\xAE";     // U+202E RLO
        dirty += "\xE2\x81\xA0";     // U+2060 WORD JOINER
        dirty += "\xE2\x81\xA4";     // U+2064 INVISIBLE PLUS
        dirty += "\xE2\x81\xA6";     // U+2066 LRI
        dirty += "\xE2\x81\xA9";     // U+2069 PDI
        dirty += "\xEF\xBB\xBF";     // U+FEFF (bastaki BOM degil)
        dirty += "\xF3\xA0\x80\x80"; // U+E0000 TAG
        dirty += "\xF3\xA0\x81\xBF"; // U+E007F CANCEL TAG
        dirty += "\xC2\xAD";         // U+00AD SOFT HYPHEN
        dirty += " Govde";
        rasat::SoulLoadResult r = rasat::prepare_soul_content(dirty);
        CHECK(r.loaded);
        CHECK_STR(r.content, std::string("Kimlik: Govde"));
        bool noted = false;
        for (size_t i = 0; i < r.notes.size(); ++i)
            if (r.notes[i].find("12 gorunmez karakter temizlendi") != std::string::npos)
                noted = true;
        CHECK(noted);
    }
    // Bastaki BOM zaten normalizasyonda atilir; temizlik sayacina girmez.
    {
        rasat::SoulLoadResult r = rasat::prepare_soul_content("\xEF\xBB\xBFtemiz kimlik");
        CHECK(r.loaded);
        CHECK_STR(r.content, std::string("temiz kimlik"));
        CHECK(r.notes.empty());
    }
    // Yalnizca gorunmez karakterlerden olusan SOUL yuklenmez ama uyari tasir.
    {
        std::string only = "\xE2\x80\x8B\xE2\x80\xAE\xC2\xAD";
        rasat::SoulLoadResult r = rasat::prepare_soul_content(only);
        CHECK(!r.loaded);
        CHECK(!r.notes.empty());
    }

    DeleteFileW(soul_path.c_str());
}

void test_build_system_prompt() {
    // 1. Tum parcalar bos: yalniz varsayilan Rasat kimligi; bos parcalar icin HIC baslik basilmaz.
    {
        rasat::PromptParts empty;
        std::string p = rasat::build_system_prompt(empty);
        CHECK_STR(p, rasat::default_rasat_identity());
        CHECK(p.find("## Tool Guidance") == std::string::npos);
        CHECK(p.find("## Runtime Environment") == std::string::npos);
        CHECK(p.find("## Skills") == std::string::npos);
        CHECK(p.find("## Memory") == std::string::npos);
        CHECK(p.find("## User Profile") == std::string::npos);
    }

    // 2. Yalniz bosluk/CRLF iceren parcalar da bos sayilir.
    {
        rasat::PromptParts blanks;
        blanks.soul = "  \r\n\t ";
        blanks.tool_guidance = "\n\n";
        blanks.windows_info = "   ";
        blanks.cwd = "\r\n";
        blanks.skills_index = " \t ";
        blanks.memory_text = "\n";
        blanks.user_profile_text = " ";
        std::string p = rasat::build_system_prompt(blanks);
        CHECK_STR(p, rasat::default_rasat_identity());
        CHECK(p.find("## ") == std::string::npos);
    }

    // 3. Tum parcalar dolu: Hermes sirasi (SOUL -> Tool Guidance -> Runtime Environment ->
    //    Skills -> Memory -> User Profile) dogrulanir.
    {
        rasat::PromptParts full;
        full.soul = "Ozel kimlik: \xC3\xA7\xC4\x9F\xC4\xB1\xC5\x9F\xC3\xB6\xC3\xBC.";
        full.tool_guidance = rasat::default_tool_guidance();
        full.windows_info = "Windows XP SP3 (cmd.exe)";
        full.cwd = "C:\\projeler\\ornek";
        full.skills_index = "- deploy: Deployment workflow";
        full.memory_text = "OS is WinXP SP3.";
        full.user_profile_text = "User prefers Turkish.";

        std::string p = rasat::build_system_prompt(full);
        size_t pos_soul = p.find("Ozel kimlik:");
        size_t pos_tool = p.find("## Tool Guidance");
        size_t pos_env = p.find("## Runtime Environment");
        size_t pos_skills = p.find("## Skills");
        size_t pos_mem = p.find("## Memory");
        size_t pos_user = p.find("## User Profile");

        CHECK(pos_soul == 0);
        CHECK(pos_tool != std::string::npos);
        CHECK(pos_env != std::string::npos);
        CHECK(pos_skills != std::string::npos);
        CHECK(pos_mem != std::string::npos);
        CHECK(pos_user != std::string::npos);
        CHECK(pos_soul < pos_tool);
        CHECK(pos_tool < pos_env);
        CHECK(pos_env < pos_skills);
        CHECK(pos_skills < pos_mem);
        CHECK(pos_mem < pos_user);
        CHECK(p.find("- OS: Windows XP SP3 (cmd.exe)") != std::string::npos);
        CHECK(p.find("- Working directory: C:\\projeler\\ornek") != std::string::npos);
        // Varsayilan kimlik ozel SOUL varken basilmamali.
        CHECK(p.find(rasat::default_rasat_identity()) == std::string::npos);
    }

    // 4. Kendi basligi / Hermes ═══ cercevesiyle gelen bloklarda cift baslik basilmaz.
    {
        rasat::PromptParts framed;
        framed.skills_index = "## Skills\n- git-help: Git yardimcisi";
        framed.memory_text =
            "\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\n"
            "MEMORY (10%)\n"
            "\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\n"
            "Not 1";
        std::string p = rasat::build_system_prompt(framed);
        size_t first_skills = p.find("## Skills");
        CHECK(first_skills != std::string::npos);
        CHECK(p.find("## Skills", first_skills + 1) == std::string::npos);
        CHECK(p.find("## Memory") == std::string::npos);
        CHECK(p.find("MEMORY (10%)") != std::string::npos);
    }

    // 5. Toplam uzunluk siniri (Turkce cok baytli karakterle UTF-8 bolunmeden).
    {
        rasat::PromptParts huge;
        huge.soul = "Kimlik";
        for (int i = 0; i < 100; ++i)
            huge.memory_text += "\xC3\xA7\xC4\x9F\xC4\xB1\xC5\x9F\xC3\xB6\xC3\xBC ";
        huge.max_total_chars = 80;
        std::string p = rasat::build_system_prompt(huge);
        CHECK(is_valid_utf8(p));
        CHECK(rasat::utf8_codepoint_count(p) <= 80);
        CHECK(p.find("[...system prompt truncated]") != std::string::npos);
    }
}

} // namespace

int main() {
    const std::wstring root = temp_root();
    const std::wstring home = root + L"\\rasat_\x00E7\x011F\x0131\x015F\x00F6\x00FC";
    CreateDirectoryW(root.c_str(), NULL);
    CreateDirectoryW(home.c_str(), NULL);

    test_hermes_example_fixture();
    test_unsupported_yaml_fixture();
    test_yaml_bom_crlf_turkish_and_inline_map();
    test_yaml_malformed_and_security_validation();
    test_yaml_multiline_and_fail_closed();
    test_yaml_r11_k01_whitelist();
    test_yaml_r12_k01_whitelist();
    test_yaml_r13_k01_gate_grammar();
    test_yaml_r13_k01_bypasses();
    test_yaml_r15_o01_quoted_value_semantics();
    test_yaml_r15_u01_plain_quote_comment();
    test_yaml_r14_u02_same_indent_list();
    test_r12_u03_home_dir_equivalence();
    test_r15_hardlink_fail_closed();
    test_soul_r11_u03_invisible();
    test_r11_o04_reparse_fail_closed();
    test_header_coexistence();
    test_trust_boundary_and_disk_load(home);
    test_soul_loading_and_truncation(home);
    test_build_system_prompt();

    RemoveDirectoryW(home.c_str());
    RemoveDirectoryW(root.c_str());

    std::printf("SONUC: %d PASS, %d FAIL\n", g_checks - g_fail, g_fail);
    return g_fail != 0 ? 1 : 0;
}
