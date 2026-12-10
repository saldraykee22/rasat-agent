// Rasat Agent — v1-i18n birim testleri.
// Kapsam: dil degeri cozumu, oncelik zinciri (--lang > ortam > .env > config
// > OS) ve gecersiz deger dususu, L() iki dil, onay ayristiricisinin iki dil
// tablosu (Invalid listesi dahil), /help iki dilde, LCID -> dil cevrimi.
// Cikis: N/N PASS, basarisizlikta exit 1.
#include <cstdio>
#include <string>
#include <vector>

#include "app/skills_bundle.h"
#include "app/slash.h"
#include "core/approval.h"
#include "core/i18n.h"
#include "core/provider.h"
#include "core/reasoning.h"
#include "core/retry.h"
#include "core/yaml_min.h"
#include "gui/transcript_model.h"
#include "platform/fs_win32.h"
#include "platform/net_text.h"
#include "platform/os_lang.h"

using rasat::Lang;

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (cond) {                                                            \
            ++g_pass;                                                          \
        } else {                                                               \
            ++g_fail;                                                          \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                      \
    } while (0)

static bool contains(const std::string &hay, const std::string &needle) {
    return hay.find(needle) != std::string::npos;
}

static std::string join_lines(const std::vector<std::string> &lines) {
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        out += lines[i];
        out += "\n";
    }
    return out;
}

// Turkce ozel karakter var mi? (EN cikti denetimi)
static bool has_turkish_chars(const std::string &s) {
    static const char *kBad[] = {"\xC3\xA7", "\xC4\x9F", "\xC4\xB1", "\xC3\xB6",
                                 "\xC5\x9F", "\xC3\xBC", "\xC3\x87", "\xC4\x9E",
                                 "\xC4\xB0", "\xC3\x96", "\xC5\x9E", "\xC3\x9C"};
    for (size_t i = 0; i < sizeof(kBad) / sizeof(kBad[0]); ++i)
        if (contains(s, kBad[i]))
            return true;
    return false;
}

static void test_parse_and_L() {
    Lang out = Lang::Tr;
    CHECK(rasat::parse_lang_value("en", out) && out == Lang::En);
    CHECK(rasat::parse_lang_value("EN", out) && out == Lang::En);
    CHECK(rasat::parse_lang_value("  En  ", out) && out == Lang::En);
    CHECK(rasat::parse_lang_value("english", out) && out == Lang::En);
    CHECK(rasat::parse_lang_value("tr", out) && out == Lang::Tr);
    CHECK(rasat::parse_lang_value("TR", out) && out == Lang::Tr);
    CHECK(rasat::parse_lang_value("turkish", out) && out == Lang::Tr);
    CHECK(rasat::parse_lang_value("turkce", out) && out == Lang::Tr);
    CHECK(rasat::parse_lang_value("T\xC3\xBC" "rk\xC3\xA7" "e", out) && out == Lang::Tr);
    out = Lang::En;
    CHECK(!rasat::parse_lang_value("xx", out) && out == Lang::En); // out degismez
    CHECK(!rasat::parse_lang_value("", out));
    CHECK(!rasat::parse_lang_value("   ", out));
    CHECK(!rasat::parse_lang_value("en-US", out));
    CHECK(!rasat::parse_lang_value("e", out));

    rasat::set_lang(Lang::En);
    CHECK(rasat::current_lang() == Lang::En);
    CHECK(std::string(rasat::L("hello", "merhaba")) == "hello");
    CHECK(std::string(rasat::lang_code(Lang::En)) == "en");
    CHECK(std::string(rasat::lang_code(Lang::Tr)) == "tr");
    rasat::set_lang(Lang::Tr);
    CHECK(std::string(rasat::L("hello", "merhaba")) == "merhaba");
}

static void test_priority() {
    std::string inv;
    const Lang En = Lang::En;
    const Lang Tr = Lang::Tr;
    // Oncelik zinciri: cli > ortam > .env > config > OS
    CHECK(rasat::resolve_language_priority("en", "tr", "tr", "tr", Tr, &inv) == En);
    CHECK(inv.empty());
    CHECK(rasat::resolve_language_priority("tr", "en", "en", "en", En, &inv) == Tr);
    CHECK(rasat::resolve_language_priority("", "tr", "en", "en", En, &inv) == Tr);
    CHECK(rasat::resolve_language_priority("", "", "en", "tr", Tr, &inv) == En);
    CHECK(rasat::resolve_language_priority("", "", "", "tr", En, &inv) == Tr);
    CHECK(rasat::resolve_language_priority("", "", "", "", En, &inv) == En);
    CHECK(rasat::resolve_language_priority("", "", "", "", Tr, &inv) == Tr);
    CHECK(inv.empty());
    // Gecersiz deger: kaynak atlanir, ilk gecersiz etiket raporlanir.
    CHECK(rasat::resolve_language_priority("xx", "en", "tr", "tr", Tr, &inv) == En);
    CHECK(inv == "--lang");
    CHECK(rasat::resolve_language_priority("xx", "yy", "tr", "en", En, &inv) == Tr);
    CHECK(inv == "--lang"); // yalniz ilk gecersiz
    CHECK(rasat::resolve_language_priority("", "zz", "tr", "en", En, &inv) == Tr);
    CHECK(inv == "RASAT_LANG");
    CHECK(rasat::resolve_language_priority("", "", "zz", "en", Tr, &inv) == En);
    CHECK(inv == ".env");
    CHECK(rasat::resolve_language_priority("", "", "", "zz", Tr, &inv) == Tr);
    CHECK(inv == "config.yaml");
    CHECK(rasat::resolve_language_priority("xx", "yy", "zz", "ww", En, &inv) == En);
    CHECK(inv == "--lang");
    // Gecerli kaynak onceyse sonraki gecersizler gorulmez (uyari yok).
    CHECK(rasat::resolve_language_priority("en", "zz", "zz", "zz", Tr, &inv) == En);
    CHECK(inv.empty());
    // Bosluk/bos deger kaynak sayilmaz.
    CHECK(rasat::resolve_language_priority("  ", " EN ", "", "", Tr, &inv) == En);
    CHECK(inv.empty());
}

static void test_lcid_and_os() {
    CHECK(rasat::lang_from_windows_lcid(0x041F) == Lang::Tr); // tr-TR
    CHECK(rasat::lang_from_windows_lcid(0x001F) == Lang::Tr); // yalniz birincil
    CHECK(rasat::lang_from_windows_lcid(0x0409) == Lang::En); // en-US
    CHECK(rasat::lang_from_windows_lcid(0x0809) == Lang::En); // en-GB
    CHECK(rasat::lang_from_windows_lcid(0) == Lang::En);
    const Lang os = rasat::os_ui_lang();
    CHECK(os == Lang::En || os == Lang::Tr);
}

static void check_approval_table() {
    using rasat::ApprovalInput;
    const char *yes[] = {"y", "Y", "yes", "YES", "Yes", "e", "E", "evet", "EVET", "  yes  "};
    for (size_t i = 0; i < sizeof(yes) / sizeof(yes[0]); ++i)
        CHECK(rasat::parse_approval_input(yes[i]) == ApprovalInput::Yes);
    const char *sess[] = {"s", "S", "session", "SESSION", "Session", "o", "O", "oturum", "OTURUM"};
    for (size_t i = 0; i < sizeof(sess) / sizeof(sess[0]); ++i)
        CHECK(rasat::parse_approval_input(sess[i]) == ApprovalInput::Session);
    const char *no[] = {"n", "N", "no", "NO", "h", "H", "hayir", "HAYIR", "hay\xC4\xB1r",
                        "HAY\xC4\xB1R", "hay\xC4\xB0r"};
    for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); ++i)
        CHECK(rasat::parse_approval_input(no[i]) == ApprovalInput::No);
    // Invalid: bos, onekler ve rastgele girisler ASLA onay uretmez.
    const char *bad[] = {"",    "   ",  "exit", "echo", "open", "yolo", "ye",  "sess",
                         "1",   "hata", "ev",   "otur",  "yess", "noo",  "sessionn",
                         "onay", "evettt"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
        CHECK(rasat::parse_approval_input(bad[i]) == ApprovalInput::Invalid);
}

static void test_approval_both_languages() {
    rasat::set_lang(Lang::En);
    check_approval_table();
    rasat::set_lang(Lang::Tr);
    check_approval_table();
}

static void test_approval_reasons_localized() {
    rasat::set_lang(Lang::En);
    const rasat::ApprovalResult blocked = rasat::classify_command("format c:");
    CHECK(blocked.verdict == rasat::Verdict::Block);
    CHECK(contains(blocked.reason, "disk formatting"));
    CHECK(!has_turkish_chars(blocked.reason));
    const rasat::ApprovalResult allow = rasat::classify_command("dir");
    CHECK(allow.reason == "no rule matched (safe list)");
    const rasat::ApprovalResult ask = rasat::classify_command("del dosya.txt");
    CHECK(contains(ask.reason, "not in the safe list: del"));
    const rasat::ApprovalResult unparsed = rasat::classify_command("dir \"bozuk");
    CHECK(contains(unparsed.reason, "command could not be parsed:"));
    CHECK(!has_turkish_chars(unparsed.reason));

    rasat::set_lang(Lang::Tr);
    const rasat::ApprovalResult blocked_tr = rasat::classify_command("format c:");
    CHECK(contains(blocked_tr.reason, "bi\xC3\xA7imlendirme"));
    const rasat::ApprovalResult allow_tr = rasat::classify_command("dir");
    CHECK(allow_tr.reason == "kural e\xC5\x9Fle\xC5\x9Fmedi (g\xC3\xBCvenli liste)");
}

static void test_slash_help_both_languages() {
    rasat::SlashHooks hooks;

    rasat::set_lang(Lang::En);
    {
        const std::vector<rasat::SlashCommandInfo> cmds = rasat::slash_commands();
        CHECK(!cmds.empty());
        CHECK(cmds[0].name == "/help"); // birincil ad Ingilizce dilde Ingilizce
        const rasat::SlashResult r = rasat::execute_slash_command("/yard\xC4\xB1m", hooks);
        CHECK(r.handled);
        const std::string text = join_lines(r.lines);
        CHECK(!text.empty());
        CHECK(contains(text, "/help"));
        CHECK(contains(text, "/new"));
        CHECK(contains(text, "/stop"));
        CHECK(contains(text, "/memory"));
        CHECK(contains(text, "/exit"));
        CHECK(contains(text, "commands:"));
        CHECK(contains(text, "show the command list"));
        {
            // Takma adlar (TR komut adlari) bilerek listede kalir; denetim
            // aciklama/baslik metinlerine uygulanir (adlar ozel isimdir).
            std::string scrubbed = text;
            const char *aliases[] = {"/yard\xC4\xB1m", "/yeni", "/dur",
                                     "/haf\xC4\xB1za", "/\xC3\xA7\xC4\xB1k\xC4\xB1\xC5\x9F"};
            for (size_t a = 0; a < sizeof(aliases) / sizeof(aliases[0]); ++a) {
                size_t at = 0;
                while ((at = scrubbed.find(aliases[a], at)) != std::string::npos)
                    scrubbed.erase(at, std::string(aliases[a]).size());
            }
            CHECK(!has_turkish_chars(scrubbed));
        }
        const rasat::SlashResult n = rasat::execute_slash_command("/new", hooks);
        CHECK(n.action == rasat::SlashAction::NewSession);
        CHECK(contains(join_lines(n.lines), "New session."));
        const rasat::SlashResult x = rasat::execute_slash_command("/bilinmeyenxyz", hooks);
        CHECK(contains(join_lines(x.lines), "Unknown command:"));
        // Turkce takma adlar EN dilde de calisir.
        const rasat::SlashResult y = rasat::execute_slash_command("/yeni", hooks);
        CHECK(y.action == rasat::SlashAction::NewSession);
        const rasat::SlashResult d = rasat::execute_slash_command("/dur", hooks);
        CHECK(d.action == rasat::SlashAction::StopTurn);
    }

    rasat::set_lang(Lang::Tr);
    {
        const std::vector<rasat::SlashCommandInfo> cmds = rasat::slash_commands();
        CHECK(!cmds.empty());
        CHECK(cmds[0].name == "/yard\xC4\xB1m"); // birincil ad Turkce dilde Turkce
        CHECK(cmds[0].description == "komut listesini yaz");
        const rasat::SlashResult r = rasat::execute_slash_command("/help", hooks);
        CHECK(r.handled);
        const std::string text = join_lines(r.lines);
        CHECK(contains(text, "/yard\xC4\xB1m"));
        CHECK(contains(text, "komutlar:"));
        CHECK(contains(text, "komut listesini yaz"));
        // Ingilizce takma adlar TR dilde de calisir.
        const rasat::SlashResult n = rasat::execute_slash_command("/new", hooks);
        CHECK(n.action == rasat::SlashAction::NewSession);
        CHECK(contains(join_lines(n.lines), "Yeni oturum"));
        const rasat::SlashResult x = rasat::execute_slash_command("/xxyz", hooks);
        CHECK(contains(join_lines(x.lines), "Bilinmeyen komut:"));
    }
}

static void test_net_text_both_languages() {
    rasat::set_lang(Lang::En);
    CHECK(std::string(rasat::net_stage_text("wsa_startup")) == "WSAStartup failed");
    CHECK(std::string(rasat::net_stage_text("dns_failed")) == "DNS failed");
    CHECK(std::string(rasat::net_stage_text("cancelled")) == "cancelled");
    CHECK(std::string(rasat::net_stage_text("tls_failed")) == "TLS failed");
    CHECK(contains(rasat::net_stage_text("tls_x509_expired"), "certificate"));
    CHECK(contains(rasat::net_stage_text("resp_timeout"), "timed out"));
    CHECK(contains(rasat::net_stage_text("ssl_reset"), "failed"));
    const char *keys[] = {"wsa",        "tcp_failed",  "connect_timeout", "connect_select",
                          "plain_http", "tls_io",      "tls_bad_mac",     "resp_incomplete",
                          "read_error", "write_error", "server_closed_handshake"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i)
        CHECK(!has_turkish_chars(rasat::net_stage_text(keys[i])));
    CHECK(std::string(rasat::net_stage_text("yokboylekey")) == "unknown");

    rasat::set_lang(Lang::Tr);
    CHECK(std::string(rasat::net_stage_text("wsa_startup")) == "WSAStartup basarisiz");
    CHECK(std::string(rasat::net_stage_text("cancelled")) == "iptal edildi");
    CHECK(std::string(rasat::net_stage_text("tls_io")) == "G/C hatasi");
    CHECK(std::string(rasat::net_stage_text("yokboylekey")) == "bilinmiyor");
}

static void test_yaml_notes_both_languages() {
    // TR modda notlar Turkce aynen uretilir (parse aninda secili dil).
    rasat::set_lang(Lang::Tr);
    rasat::YamlMinDoc doc_tr;
    rasat::parse_yaml_min("model: a\nmodel: b\n", doc_tr);
    bool tr_ok = false;
    for (size_t i = 0; i < doc_tr.notes.size(); ++i)
        tr_ok = tr_ok || contains(doc_tr.notes[i], "yinelenen anahtar");
    CHECK(tr_ok);

    rasat::set_lang(Lang::En);
    rasat::YamlMinDoc doc_en;
    rasat::parse_yaml_min("model: a\nmodel: b\n", doc_en);
    bool en_ok = false;
    for (size_t i = 0; i < doc_en.notes.size(); ++i) {
        en_ok = en_ok || contains(doc_en.notes[i], "duplicate key");
        CHECK(!has_turkish_chars(doc_en.notes[i]));
    }
    CHECK(en_ok);

    // extract notlari: gecersiz aralik.
    rasat::YamlMinDoc doc2;
    rasat::parse_yaml_min("memory:\n  memory_char_limit: 5\n", doc2);
    const rasat::TrustedYamlConfig cfg_en = rasat::extract_trusted_yaml_config(doc2);
    bool en_range = false;
    for (size_t i = 0; i < cfg_en.notes.size(); ++i)
        en_range = en_range || contains(cfg_en.notes[i], "out of range");
    CHECK(en_range);

    rasat::set_lang(Lang::Tr);
    const rasat::TrustedYamlConfig cfg_tr = rasat::extract_trusted_yaml_config(doc2);
    bool tr_range = false;
    for (size_t i = 0; i < cfg_tr.notes.size(); ++i)
        tr_range = tr_range || contains(cfg_tr.notes[i], "gecersiz aralik");
    CHECK(tr_range);

    // Onay modu onceligi notu.
    rasat::TrustedYamlConfig empty_cfg;
    std::vector<std::string> notes;
    rasat::set_lang(Lang::En);
    rasat::resolve_approval_precedence("gecersizmod", empty_cfg, rasat::ApprovalMode::Normal,
                                       notes);
    bool en_note = false;
    for (size_t i = 0; i < notes.size(); ++i)
        en_note = en_note || contains(notes[i], "environment variable is invalid");
    CHECK(en_note);
}

static void test_low_level_texts_both_languages() {
    // reasoning: gecersiz seviye hatasi
    const rasat::ProviderInfo *prov = rasat::find_provider("opencode-go");
    CHECK(prov != 0);
    if (prov != 0) {
        std::string out, err;
        rasat::set_lang(Lang::En);
        CHECK(!rasat::normalize_effort(*prov, "deepseek-v4.1-flash", "cok-supheli-seviye", out, err));
        CHECK(contains(err, "invalid reasoning level") || contains(err, "unsupported reasoning level") ||
              contains(err, "does not support"));
        CHECK(!has_turkish_chars(err));
        rasat::set_lang(Lang::Tr);
        CHECK(!rasat::normalize_effort(*prov, "deepseek-v4.1-flash", "cok-supheli-seviye", out, err));
        CHECK(contains(err, "düşünme seviyesi"));
    }
    // retry baglanti ipucu
    rasat::set_lang(Lang::En);
    CHECK(contains(rasat::connect_error_hint(10061), "connection refused"));
    rasat::set_lang(Lang::Tr);
    CHECK(contains(rasat::connect_error_hint(10061), "bağlantı reddedildi"));
    // fs ev klasoru hatasi (goreli yol reddi)
    std::string home_out, ferr;
    rasat::set_lang(Lang::En);
    CHECK(!rasat::fs_resolve_home("goreli/yol", home_out, ferr));
    CHECK(contains(ferr, "absolute local drive path") || contains(ferr, "could not be determined"));
    CHECK(!has_turkish_chars(ferr));
    rasat::set_lang(Lang::Tr);
    CHECK(!rasat::fs_resolve_home("goreli/yol", home_out, ferr));
    CHECK(contains(ferr, "mutlak yerel surucu yolu olmali"));
    // skills_bundle bos paket hatasi
    rasat::set_lang(Lang::En);
    const rasat::SkillsBundleResult r_en =
        rasat::skills_bundle_sync_from("", "C:\\rasat-test-home", true);
    CHECK(contains(r_en.error, "no bundled skill folder was specified"));
    rasat::set_lang(Lang::Tr);
    const rasat::SkillsBundleResult r_tr =
        rasat::skills_bundle_sync_from("", "C:\\rasat-test-home", true);
    CHECK(r_tr.error == "hazir beceri klasoru belirtilmedi");
}

static void test_preview_both_languages() {
    rasat::set_lang(Lang::En);
    rasat::TranscriptModel model_en;
    model_en.populate_preview();
    const std::string text_en = model_en.all_copy_text(2000);
    CHECK(contains(text_en, "Check the GUI layout"));
    CHECK(contains(text_en, "access denied: system folder"));
    CHECK(!has_turkish_chars(text_en));
    // Onay karti ornek komutu da secili dile gore (dosya adi dahil).
    bool en_card_found = false;
    for (size_t i = 0; i < model_en.size(); ++i) {
        const rasat::TranscriptItem &it = model_en.at(i);
        if (contains(it.approval_summary, "old-cache.tmp"))
            en_card_found = true;
        CHECK(!contains(it.approval_summary, "eski-onbellek"));
        CHECK(!contains(it.tool_summary, "eski-onbellek"));
    }
    CHECK(en_card_found);

    rasat::set_lang(Lang::Tr);
    rasat::TranscriptModel model_tr;
    model_tr.populate_preview();
    const std::string text_tr = model_tr.all_copy_text(2000);
    CHECK(contains(text_tr, "GUI yerle\xC5\x9F"));
    CHECK(contains(text_tr, "eri\xC5\x9Fim reddedildi"));
    bool tr_card_found = false;
    for (size_t i = 0; i < model_tr.size(); ++i) {
        if (contains(model_tr.at(i).approval_summary, "eski-onbellek.tmp"))
            tr_card_found = true;
    }
    CHECK(tr_card_found);
}

static void test_context_percent_both_languages() {
    rasat::set_lang(Lang::En);
    CHECK(rasat::format_context_status(51200, 0, "deepseek-v4.1-flash") == "Context ~10%");
    CHECK(rasat::format_context_status(1, 1000, "deepseek-v4.1-flash").find("Context ") == 0);
    rasat::set_lang(Lang::Tr);
    CHECK(rasat::format_context_status(51200, 0, "deepseek-v4.1-flash") == "Bağlam ~%10");
}

int main() {
    test_parse_and_L();
    test_priority();
    test_lcid_and_os();
    test_approval_both_languages();
    test_approval_reasons_localized();
    test_slash_help_both_languages();
    test_net_text_both_languages();
    test_yaml_notes_both_languages();
    test_low_level_texts_both_languages();
    test_preview_both_languages();
    test_context_percent_both_languages();
    rasat::set_lang(Lang::Tr);
    std::printf("%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
