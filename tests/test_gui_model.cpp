// Rasat Agent — GUI transcript modeli, kelime kaydirma ve INI birim testleri (v0.1).
// Disk testi yalniz worktree build/verify/gui_ini_test altinda yapilir.
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "core/text.h"
#include "gui/theme.h"
#include "gui/transcript_model.h"
#include "platform/winenv.h"

namespace {

int g_pass = 0;
int g_fail = 0;

void check_impl(const char *file, int line, const char *expr, bool ok) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
    }
}

#define CHECK(cond) check_impl(__FILE__, __LINE__, #cond, (cond))

int fake_measure_8px_per_cp(const std::string &s) {
    int count = 0;
    size_t i = 0;
    while (i < s.size()) {
        unsigned cp = 0;
        size_t n = rasat::utf8_decode(s, i, cp);
        i += (n > 0) ? n : 1;
        ++count;
    }
    return count * 8;
}

bool is_valid_utf8_str(const std::string &s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned cp = 0;
        size_t n = rasat::utf8_decode(s, i, cp);
        if (n == 0)
            return false;
        i += n;
    }
    return true;
}

void test_transcript_basic_and_stream() {
    rasat::TranscriptModel m;
    CHECK(m.empty());

    m.add_user_message("Merhaba Rasat");
    CHECK(m.size() == 1);
    CHECK(m.at(0).kind == rasat::TranscriptKind::UserMessage);
    CHECK(m.first_user_title() == "Merhaba Rasat");

    // Akis birlestirme: ardisik parcalar ayni asistan balonuna eklenir.
    size_t a0 = m.append_assistant_stream("Selam, ");
    size_t a1 = m.append_assistant_stream("nas\xC4\xB1ls\xC4\xB1n?");
    CHECK(a0 == 1);
    CHECK(a1 == 1);
    CHECK(m.size() == 2);
    CHECK(m.at(1).kind == rasat::TranscriptKind::AssistantMessage);
    CHECK(m.at(1).text == "Selam, nas\xC4\xB1ls\xC4\xB1n?");

    // Bos parca yeni balon acmaz.
    m.append_assistant_stream("");
    CHECK(m.size() == 2);

    // Akis kapatilinca yeni parca yeni balon acar.
    m.finalize_assistant_stream();
    size_t a2 = m.append_assistant_stream("Ikinci balon");
    CHECK(a2 == 2);
    CHECK(m.size() == 3);

    m.add_notice("Bilgi satiri");
    m.add_warning("Uyari satiri");
    m.add_error("Hata satiri");
    CHECK(m.size() == 6);
    CHECK(m.at(3).kind == rasat::TranscriptKind::Notice);
    CHECK(m.at(4).kind == rasat::TranscriptKind::Warning);
    CHECK(m.at(5).kind == rasat::TranscriptKind::Error);
    CHECK(m.total_chars() > 40);
}

void test_tool_call_lifecycle_and_toggle() {
    rasat::TranscriptModel m;
    m.add_user_message("dosyayi oku");
    size_t idx = m.add_tool_start("read_file", "src/main.cpp", "{\"path\":\"src/main.cpp\"}", 1000);
    CHECK(idx == 1);
    CHECK(m.at(idx).kind == rasat::TranscriptKind::ToolCall);
    CHECK(m.at(idx).tool_status == rasat::ToolStatus::Running);
    CHECK(!m.at(idx).expanded);

    // Calisirken gecen sure formati
    std::string running_hdr = rasat::format_tool_header(m.at(idx), 2200);
    CHECK(running_hdr.find("\xE2\x96\xB8 read_file src/main.cpp") != std::string::npos);
    CHECK(running_hdr.find("\xE2\x80\xA6 1.2 sn") != std::string::npos);

    // Glif cizim katmaninda GDI ile cizilir; sure metni ASCII kalir (XP fontu guvenli).
    CHECK(rasat::tool_badge_glyph(m.at(idx)) == rasat::ToolBadgeGlyph::Dot);
    CHECK(rasat::format_tool_badge_text(m.at(idx), 2200) == "1.2 sn");

    // Tamamlama (ok=true, 400 ms)
    bool matched = m.finish_tool_call("read_file", "{\"ok\":true,\"content\":\"satir1\\nsatir2\"}",
                                      true, std::string(), 1400);
    CHECK(matched);
    CHECK(m.at(idx).tool_status == rasat::ToolStatus::Success);
    std::string done_hdr = rasat::format_tool_header(m.at(idx), 5000);
    CHECK(done_hdr.find("\xE2\x9C\x93 0.4 sn") != std::string::npos);
    CHECK(rasat::tool_badge_glyph(m.at(idx)) == rasat::ToolBadgeGlyph::Check);
    CHECK(rasat::format_tool_badge_text(m.at(idx), 5000) == "0.4 sn");

    // Arac satiri ac / kapa
    CHECK(m.toggle_tool_expanded(idx));
    CHECK(m.at(idx).expanded);
    CHECK(rasat::format_tool_title(m.at(idx)).find("\xE2\x96\xBE ") == 0);
    CHECK(m.toggle_tool_expanded(idx));
    CHECK(!m.at(idx).expanded);
    CHECK(rasat::format_tool_title(m.at(idx)).find("\xE2\x96\xB8 ") == 0);

    // Arac olmayan ogede toggle false doner
    CHECK(!m.toggle_tool_expanded(0));
    CHECK(!m.toggle_tool_expanded(999));

    // Hatali arac cagrisi
    size_t err_idx = m.add_tool_start("write_file", "C:\\x.txt", "{}", 2000);
    CHECK(m.finish_tool_call("write_file", "{\"ok\":false,\"error\":\"izinsiz\"}", false,
                             "izinsiz", 2300));
    CHECK(m.at(err_idx).tool_status == rasat::ToolStatus::Error);
    std::string err_hdr = rasat::format_tool_header(m.at(err_idx), 3000);
    CHECK(err_hdr.find("\xE2\x9C\x97 0.3 sn") != std::string::npos);
    CHECK(rasat::tool_badge_glyph(m.at(err_idx)) == rasat::ToolBadgeGlyph::Cross);
    CHECK(rasat::format_tool_badge_text(m.at(err_idx), 3000) == "0.3 sn");

    // Sure metninde ASCII disi bayt yok: XP fontlarinda kutu cikmaz.
    std::string badges = rasat::format_tool_badge_text(m.at(idx), 2200) +
                         rasat::format_tool_badge_text(m.at(idx), 5000) +
                         rasat::format_tool_badge_text(m.at(err_idx), 3000);
    bool ascii_only = true;
    for (size_t i = 0; i < badges.size(); ++i) {
        if (static_cast<unsigned char>(badges[i]) > 0x7F)
            ascii_only = false;
    }
    CHECK(ascii_only);

    // Detay onizleme: 30 satirlik cikti max 20 satirda kesilir ve ANSI temizlenir
    std::string big;
    for (int i = 1; i <= 30; ++i)
        big += "\x1B[31msatir-" + std::to_string(i) + "\x1B[0m\n";
    std::string detail = rasat::format_tool_detail_preview("{\"cmd\":\"echo\"}", big, 20);
    CHECK(detail.find("\x1B") == std::string::npos);
    size_t nl_count = 0;
    for (size_t i = 0; i < detail.size(); ++i) {
        if (detail[i] == '\n')
            ++nl_count;
    }
    CHECK(nl_count + 1 <= 20);
    CHECK(detail.find("daha)") != std::string::npos);
}

void test_approval_card_lifecycle() {
    rasat::TranscriptModel m;
    CHECK(!m.has_pending_approval());
    CHECK(m.pending_approval_gen() == 0);

    size_t idx = m.add_approval_card(42, "terminal", "del foo.tmp", "dosya silebilir");
    CHECK(idx == 0);
    CHECK(m.has_pending_approval());
    CHECK(m.pending_approval_gen() == 42);
    CHECK(m.pending_approval_index() == 0);

    // Yanlis nesil reddedilir
    CHECK(!m.resolve_approval_card(99, rasat::ApprovalCardState::Approved, false));
    CHECK(m.has_pending_approval());

    // Normal oturum cozumu: kart kapatilir ama kayit transcript'te kalir
    CHECK(m.resolve_approval_card(42, rasat::ApprovalCardState::Approved, false));
    CHECK(!m.has_pending_approval());
    CHECK(m.size() == 1);
    std::string resolved = rasat::format_approval_resolved_line(m.at(0));
    CHECK(resolved.find("Onayland\xC4\xB1") != std::string::npos);
    CHECK(resolved.find("del foo.tmp") != std::string::npos);

    // Onizleme cozumu: remove_card=true karti kaldirir
    m.add_approval_card(7, "terminal", "dir", "ornek");
    CHECK(m.size() == 2);
    CHECK(m.has_pending_approval());
    CHECK(m.resolve_approval_card(7, rasat::ApprovalCardState::Rejected, true));
    CHECK(!m.has_pending_approval());
    CHECK(m.size() == 1);
}

void test_wrap_text_measured_injected() {
    std::function<int(const std::string &)> meas = fake_measure_8px_per_cp;

    // 1. Kelime sinirinda kirilma (max 80px = 10 karakter)
    std::vector<std::string> w1 = rasat::wrap_text_measured("merhaba dunya test", 80, meas);
    CHECK(w1.size() == 2);
    if (w1.size() == 2) {
        CHECK(w1[0] == "merhaba");
        CHECK(w1[1] == "dunya test");
    }

    // 2. Cok uzun Turkce + 4 bayt emoji tek kelime: UTF-8 sinirini asla bozmaz
    std::string long_word = "\xC3\xA7\xC4\x9F\xC4\xB1\xC3\xB6\xC5\x9F\xC3\xBC"
                            "\xF0\x9F\x9A\x80"
                            "\xC3\x87\xC4\x9E\xC4\xB0\xC3\x96\xC5\x9E\xC3\x9C";
    std::vector<std::string> w2 = rasat::wrap_text_measured(long_word, 32, meas); // 4 cp/satir
    CHECK(w2.size() == 4);
    std::string rejoined;
    for (size_t i = 0; i < w2.size(); ++i) {
        CHECK(is_valid_utf8_str(w2[i]));
        CHECK(meas(w2[i]) <= 32);
        rejoined += w2[i];
    }
    CHECK(rejoined == long_word);

    // 3. Paragraf ve bos satir korumasi (\r\n dahil)
    std::vector<std::string> w3 = rasat::wrap_text_measured("bir\r\n\r\niki", 200, meas);
    CHECK(w3.size() == 3);
    if (w3.size() == 3) {
        CHECK(w3[0] == "bir");
        CHECK(w3[1].empty());
        CHECK(w3[2] == "iki");
    }
}

void test_history_preview_and_helpers() {
    // Gecmis JSON'dan transcript yukleme
    std::vector<std::string> hist;
    hist.push_back("{\"role\":\"user\",\"content\":\"Selam\"}");
    hist.push_back(
        "{\"role\":\"assistant\",\"content\":\"Bakayim\",\"tool_calls\":["
        "{\"id\":\"c1\",\"type\":\"function\",\"function\":{\"name\":\"read_file\",\"arguments\":\"{\\\"path\\\":\\\"a.txt\\\"}\"}}]}");
    hist.push_back("{\"role\":\"tool\",\"tool_call_id\":\"c1\",\"content\":\"{\\\"ok\\\":true,\\\"content\\\":\\\"merhaba\\\"}\"}");
    hist.push_back("{\"role\":\"assistant\",\"content\":\"Tamamdir.\"}");

    rasat::TranscriptModel m;
    m.populate_from_api_history(hist);
    CHECK(m.size() == 4);
    if (m.size() == 4) {
        CHECK(m.at(0).kind == rasat::TranscriptKind::UserMessage);
        CHECK(m.at(1).kind == rasat::TranscriptKind::AssistantMessage);
        CHECK(m.at(2).kind == rasat::TranscriptKind::ToolCall);
        CHECK(m.at(2).tool_name == "read_file");
        CHECK(m.at(2).tool_summary == "a.txt");
        CHECK(m.at(2).tool_status == rasat::ToolStatus::Success);
        CHECK(m.at(3).kind == rasat::TranscriptKind::AssistantMessage);
    }

    // Onizleme icerigi denetimi
    rasat::TranscriptModel pv;
    pv.populate_preview();
    CHECK(pv.size() >= 6);
    CHECK(pv.has_pending_approval());
    bool found_expanded = false;
    bool found_err = false;
    for (size_t i = 0; i < pv.size(); ++i) {
        if (pv.at(i).kind == rasat::TranscriptKind::ToolCall && pv.at(i).expanded)
            found_expanded = true;
        if (pv.at(i).kind == rasat::TranscriptKind::Error)
            found_err = true;
    }
    CHECK(found_expanded);
    CHECK(found_err);
    CHECK(!pv.all_copy_text(2000).empty());

    // Baglam durumu ve yol kisaltma
    CHECK(rasat::format_context_status(0, 64000, "deepseek-v4.1-flash") == "Ba\xC4\x9Flam %50");
    CHECK(rasat::format_context_status(51200, 0, "deepseek-v4.1-flash") == "Ba\xC4\x9Flam ~%10");
    CHECK(rasat::format_context_status(0, 999999, "deepseek-v4.1-flash") == "Ba\xC4\x9Flam %100");

    std::string sp = rasat::shorten_path_display("C:\\projeler\\cok\\uzun\\bir\\klasor\\rasat", 22);
    CHECK(sp.size() <= 22);
    CHECK(sp.find("...") != std::string::npos);
    CHECK(rasat::shorten_path_display("C:\\kisa", 22) == "C:\\kisa");

    CHECK(rasat::make_session_title("satir1\nsatir2") == "satir1 satir2");
    CHECK(rasat::make_session_title("   ") == "Yeni sohbet");
}

void test_ini_parse_serialize_and_disk_io() {
    // Saf parse / serialize
    rasat::UiPrefs def = rasat::parse_ui_prefs_ini("");
    CHECK(def.theme == rasat::UiTheme::Teal);
    CHECK(def.sidebar_visible == true);

    rasat::UiPrefs p1 = rasat::parse_ui_prefs_ini("\xEF\xBB\xBF# yorum\r\ntheme = gray\r\nsidebar = 0\r\n");
    CHECK(p1.theme == rasat::UiTheme::Gray);
    CHECK(p1.sidebar_visible == false);

    // Gecersiz degerler varsayilani bozmaz
    rasat::UiPrefs p2 = rasat::parse_ui_prefs_ini("theme=mor\nsidebar=belki\n");
    CHECK(p2.theme == rasat::UiTheme::Teal);
    CHECK(p2.sidebar_visible == true);

    std::string ser = rasat::serialize_ui_prefs_ini(p1);
    CHECK(ser == "theme=gray\r\nsidebar=0\r\n");
    rasat::UiPrefs rt = rasat::parse_ui_prefs_ini(ser);
    CHECK(rt.theme == rasat::UiTheme::Gray);
    CHECK(rt.sidebar_visible == false);

    // v0.1: düşünme seviyesi INI'de saklanır; boşken eski deterministik metin korunur.
    rasat::UiPrefs pe;
    pe.effort = "high";
    const std::string ser_e = rasat::serialize_ui_prefs_ini(pe);
    CHECK(ser_e == "theme=teal\r\nsidebar=1\r\neffort=high\r\n");
    rasat::UiPrefs re = rasat::parse_ui_prefs_ini(ser_e);
    CHECK(re.effort == "high");
    CHECK(re.theme == rasat::UiTheme::Teal);
    // Geçersiz effort değerleri yok sayılır (varsayılan boş kalır).
    CHECK(rasat::parse_ui_prefs_ini("effort=../../evil\n").effort.empty());
    CHECK(rasat::parse_ui_prefs_ini("effort=HIGH\n").effort == "high");

    // Worktree build/verify/gui_ini_test altinda gercek atomik yazma/okuma
    wchar_t cwd_w[MAX_PATH];
    DWORD n = GetCurrentDirectoryW(MAX_PATH, cwd_w);
    CHECK(n > 0 && n < MAX_PATH);
    std::wstring dir_w = std::wstring(cwd_w) + L"\\build\\verify\\gui_ini_test";
    CreateDirectoryW((std::wstring(cwd_w) + L"\\build").c_str(), NULL);
    CreateDirectoryW((std::wstring(cwd_w) + L"\\build\\verify").c_str(), NULL);
    CreateDirectoryW(dir_w.c_str(), NULL);
    std::wstring ini_w = dir_w + L"\\rasat-ui.ini";
    DeleteFileW(ini_w.c_str());

    std::string home_utf8 = rasat::utf8_from_wide(dir_w);
    rasat::UiPrefs loaded;
    CHECK(rasat::load_ui_prefs(home_utf8, loaded));
    CHECK(loaded.theme == rasat::UiTheme::Teal);
    CHECK(loaded.sidebar_visible == true);

    rasat::UiPrefs want_gray;
    want_gray.theme = rasat::UiTheme::Gray;
    want_gray.sidebar_visible = false;
    std::string err;
    CHECK(rasat::save_ui_prefs(home_utf8, want_gray, err));
    CHECK(err.empty());

    rasat::UiPrefs loaded2;
    CHECK(rasat::load_ui_prefs(home_utf8, loaded2));
    CHECK(loaded2.theme == rasat::UiTheme::Gray);
    CHECK(loaded2.sidebar_visible == false);

    rasat::UiPrefs want_teal;
    want_teal.theme = rasat::UiTheme::Teal;
    want_teal.sidebar_visible = true;
    CHECK(rasat::save_ui_prefs(home_utf8, want_teal, err));
    rasat::UiPrefs loaded3;
    CHECK(rasat::load_ui_prefs(home_utf8, loaded3));
    CHECK(loaded3.theme == rasat::UiTheme::Teal);
    CHECK(loaded3.sidebar_visible == true);

    DeleteFileW(ini_w.c_str());
}

// r19-O04: kMaxItems sınırında indeks kayması ve cevapsız araç çağrısının ✓ görünmesi.
void test_history_item_limit_and_unclosed() {
    const size_t kMax = rasat::TranscriptModel::kMaxItems;

    // 1) Sınır aşılıyor: eski kod pending_calls ham indekslerini kaydırdığı için araç
    // sonucu bir UserMessage'ın üstüne yazılıyordu (denetim PoC 1C).
    std::vector<std::string> hist;
    for (int i = 0; i < 50; ++i)
        hist.push_back("{\"role\":\"user\",\"content\":\"pad_before\"}");
    hist.push_back("{\"role\":\"assistant\",\"content\":null,\"tool_calls\":[{\"id\":"
                   "\"old_call\",\"type\":\"function\",\"function\":{\"name\":"
                   "\"read_file\",\"arguments\":\"{}\"}}]}");
    for (int i = 0; i < 2005; ++i)
        hist.push_back("{\"role\":\"user\",\"content\":\"USER_MSG_" +
                       std::to_string(i) + "\"}");
    hist.push_back("{\"role\":\"tool\",\"tool_call_id\":\"old_call\",\"content\":"
                   "\"{\\\"ok\\\":false,\\\"error\\\":\\\"CORRUPTED_TARGET\\\"}\"}");

    rasat::TranscriptModel m;
    m.populate_from_api_history(hist);
    CHECK(m.size() <= kMax);
    bool corrupted = false;
    for (size_t i = 0; i < m.size(); ++i) {
        const rasat::TranscriptItem &it = m.at(i);
        if (it.kind == rasat::TranscriptKind::UserMessage &&
            it.text.find("CORRUPTED_TARGET") != std::string::npos)
            corrupted = true;
        if (it.kind == rasat::TranscriptKind::UserMessage && !it.tool_result_raw.empty())
            corrupted = true;
    }
    CHECK(!corrupted);
    // Kırpılan çağrının sonucu kendi satırı olarak eklenir ve ✓ DEĞİL ✗ gösterir.
    CHECK(m.size() > 0);
    if (m.size() > 0) {
        const rasat::TranscriptItem &last = m.at(m.size() - 1);
        CHECK(last.kind == rasat::TranscriptKind::ToolCall);
        CHECK(last.tool_status == rasat::ToolStatus::Error);
        const std::string badge = rasat::format_tool_badge(last, 5000);
        CHECK(badge.find("\xE2\x9C\x93") == std::string::npos); // ✓ yok
        CHECK(badge.find("\xE2\x9C\x97") != std::string::npos); // ✗ var
    }

    // 2) Sınır içinde kalan çağrı doğru sonuçla eşleşir (kayma yok).
    std::vector<std::string> h2;
    for (int i = 0; i < 1995; ++i)
        h2.push_back("{\"role\":\"user\",\"content\":\"pad\"}");
    h2.push_back("{\"role\":\"assistant\",\"content\":null,\"tool_calls\":[{\"id\":"
                 "\"c_end\",\"type\":\"function\",\"function\":{\"name\":"
                 "\"read_file\",\"arguments\":\"{}\"}}]}");
    h2.push_back("{\"role\":\"tool\",\"tool_call_id\":\"c_end\",\"content\":"
                 "\"{\\\"ok\\\":true,\\\"content\\\":\\\"OK_PAYLOAD\\\"}\"}");
    rasat::TranscriptModel m2;
    m2.populate_from_api_history(h2);
    CHECK(m2.size() <= kMax);
    CHECK(m2.size() > 0);
    bool found_ok = false;
    for (size_t i = 0; i < m2.size(); ++i) {
        const rasat::TranscriptItem &it = m2.at(i);
        if (it.kind == rasat::TranscriptKind::ToolCall &&
            it.tool_status == rasat::ToolStatus::Success &&
            it.tool_result_raw.find("OK_PAYLOAD") != std::string::npos)
            found_ok = true;
    }
    CHECK(found_ok);

    // 3) Yanıtı gelmemiş (kırpılmış) araç çağrısı başarı gösterilmez.
    std::vector<std::string> h3;
    h3.push_back("{\"role\":\"user\",\"content\":\"sil\"}");
    h3.push_back("{\"role\":\"assistant\",\"content\":null,\"tool_calls\":[{\"id\":"
                 "\"c_drop\",\"type\":\"function\",\"function\":{\"name\":"
                 "\"terminal\",\"arguments\":\"{}\"}}]}");
    rasat::TranscriptModel m3;
    m3.populate_from_api_history(h3);
    CHECK(m3.size() == 2);
    if (m3.size() == 2) {
        CHECK(m3.at(1).kind == rasat::TranscriptKind::ToolCall);
        CHECK(m3.at(1).tool_status == rasat::ToolStatus::Error);
        const std::string badge = rasat::format_tool_badge(m3.at(1), 5000);
        CHECK(badge.find("\xE2\x9C\x93") == std::string::npos);
        CHECK(!m3.at(1).tool_error_brief.empty());
    }
}

} // namespace

int main() {
    test_transcript_basic_and_stream();
    test_tool_call_lifecycle_and_toggle();
    test_approval_card_lifecycle();
    test_wrap_text_measured_injected();
    test_history_preview_and_helpers();
    test_history_item_limit_and_unclosed();
    test_ini_parse_serialize_and_disk_io();

    std::printf("%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
