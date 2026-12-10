// Rasat Agent — saf GUI transcript modeli, kelime kaydirma ve INI tercihleri (v0.1).
// PLATFORMDAN BAGIMSIZ: <windows.h> ICERMEZ. Birim testleriyle dogrudan sinanir.
#ifndef RASAT_GUI_TRANSCRIPT_MODEL_H
#define RASAT_GUI_TRANSCRIPT_MODEL_H

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace rasat {

// ------------------------------------------------------------ UI tercihleri (rasat-ui.ini)

enum class UiTheme {
    Teal = 0, // Win98 masaustu teal RGB(0,128,128) — varsayilan
    Gray = 1  // Klasik gri COLOR_BTNFACE
};

struct UiPrefs {
    UiTheme theme = UiTheme::Teal;
    bool sidebar_visible = true;
    // v0.1: seçili düşünme seviyesi ("low", "high" ...; "" = varsayılan).
    std::string effort;
};

// Yalniz "theme=teal|gray", "sidebar=1|0" ve "effort=<seviye>" anahtarlarini okur.
// Gecersiz satirlar/degerler yok sayilir, varsayilan korunur.
UiPrefs parse_ui_prefs_ini(const std::string &content);

// Deterministik INI metni ("theme=teal\r\nsidebar=1\r\n"; effort bos degilse
// "effort=<seviye>\r\n" satiri da eklenir).
std::string serialize_ui_prefs_ini(const UiPrefs &prefs);

// ------------------------------------------------------------ Transcript veri modeli

enum class TranscriptKind {
    UserMessage = 0,
    AssistantMessage,
    ToolCall,
    ApprovalCard,
    Notice,
    Warning,
    Error
};

enum class ToolStatus {
    Running = 0,
    Success,
    Error
};

enum class ApprovalCardState {
    Pending = 0,
    Approved,
    ApprovedSession,
    Rejected
};

struct TranscriptItem {
    TranscriptKind kind = TranscriptKind::Notice;
    std::string text; // UserMessage / AssistantMessage / Notice / Warning / Error

    // ToolCall alanlari
    std::string tool_name;
    std::string tool_summary;
    std::string tool_args_raw;
    std::string tool_result_raw;
    std::string tool_detail_preview;
    std::string tool_error_brief;
    ToolStatus tool_status = ToolStatus::Running;
    unsigned long start_tick_ms = 0;
    unsigned long end_tick_ms = 0;
    bool expanded = false;

    // ApprovalCard alanlari
    unsigned long approval_gen = 0;
    std::string approval_tool;
    std::string approval_summary; // escape_for_approval
    std::string approval_reason;  // escape_for_approval
    ApprovalCardState approval_state = ApprovalCardState::Pending;
};

class TranscriptModel {
public:
    static const size_t kMaxItems = 2000;

    TranscriptModel();

    void clear();

    size_t size() const { return items_.size(); }
    bool empty() const { return items_.empty(); }
    const TranscriptItem &at(size_t index) const { return items_[index]; }
    const std::vector<TranscriptItem> &items() const { return items_; }

    size_t add_user_message(const std::string &clean_text);
    size_t append_assistant_stream(const std::string &clean_chunk);
    void finalize_assistant_stream();

    size_t add_tool_start(const std::string &name, const std::string &summary,
                          const std::string &args_json, unsigned long now_ms);
    bool finish_tool_call(const std::string &name, const std::string &result_json, bool ok,
                          const std::string &error_brief, unsigned long now_ms);
    bool toggle_tool_expanded(size_t index);

    size_t add_approval_card(unsigned long gen, const std::string &tool,
                             const std::string &summary_escaped,
                             const std::string &reason_escaped);
    // remove_card=true ise kart listeden silinir (onizleme modu); false ise durumu
    // cozuldu olarak isaretlenir ve tam metin transcript'te saklanir.
    bool resolve_approval_card(unsigned long gen, ApprovalCardState state, bool remove_card);

    bool has_pending_approval() const;
    unsigned long pending_approval_gen() const;
    size_t pending_approval_index() const; // yoksa npos

    size_t add_notice(const std::string &clean_text);
    size_t add_warning(const std::string &clean_text);
    size_t add_error(const std::string &clean_text);

    // Kopyalama metinleri (UTF-8, panoya gitmeye hazir)
    std::string item_copy_text(size_t index, unsigned long now_ms = 0) const;
    std::string all_copy_text(unsigned long now_ms = 0) const;

    // Gecmis API mesajlarindan (setup_resumed_session history_out) transcript kurar.
    void populate_from_api_history(const std::vector<std::string> &api_messages);

    // --onizleme modu icin ornek icerik (aga cikmadan)
    void populate_preview();

    // Toplam karakter tahmini (baglam cubugu icin)
    size_t total_chars() const;

    // Ilk kullanici mesajindan oturum basligi (yoksa bos)
    std::string first_user_title() const;

private:
    void enforce_limit();

    std::vector<TranscriptItem> items_;
    bool streaming_assistant_;
};

// ------------------------------------------------------------ Saf bicimleme / kaydirma

// Sure bicimi: "0.4 sn", "12.0 sn" (en az 1 ondalik).
std::string format_duration_sec(unsigned long ms);

// Arac basliginin sol kismi: "▸ <arac> <ozet>" veya "▾ <arac> <ozet>".
std::string format_tool_title(const TranscriptItem &it);

// Arac basliginin sag rozeti: "✓ 0.4 sn" / "✗ 0.4 sn" / "… 1.2 sn".
// NOT: ✓/✗ XP fontlarinda (Tahoma/MS Sans Serif/Lucida Console) yoktur; cizim
// katmani bu metni dogrudan basmaz, glifi tool_badge_glyph ile GDI'da cizer.
std::string format_tool_badge(const TranscriptItem &it, unsigned long now_ms);

// Rozetteki durum glifi (cizim icin; metne bagimli degil).
enum class ToolBadgeGlyph {
    Dot = 0, // calisiyor: kucuk daire
    Check,   // basarili: onay cizgisi
    Cross    // hata: X
};

ToolBadgeGlyph tool_badge_glyph(const TranscriptItem &it);

// Rozetin glifsiz metni ("0.4 sn" / "1.2 sn"); glif ayri cizilir.
std::string format_tool_badge_text(const TranscriptItem &it, unsigned long now_ms);

// Tek satirlik tam arac basligi: "<title>  <badge>".
std::string format_tool_header(const TranscriptItem &it, unsigned long now_ms);

// Arac acildiginda gosterilecek arguman + sonuc ozeti (en cok max_lines satir, sanitize).
std::string format_tool_detail_preview(const std::string &args_json,
                                       const std::string &result_json,
                                       size_t max_lines = 20);

// Onay kartinin cozulmus tek satirlik etiketi.
std::string format_approval_resolved_line(const TranscriptItem &it);

// Enjekte edilen piksel olcumuyle saf kelime kaydirma.
// Cok baytli UTF-8 dizisini asla bolmez; '\n' satir sonlarini ve bos satirlari korur.
std::vector<std::string> wrap_text_measured(
    const std::string &utf8, int max_width_px,
    const std::function<int(const std::string &)> &measure_px);

// Durum cubugu baglam yuzdesi ("Bağlam %12" veya yaklaşık "Bağlam ~%8").
std::string format_context_status(size_t approx_chars, long long known_prompt_tokens,
                                  const std::string &model_name);

// Klasor yolunu gorunum icin kisaltir ("C:\projeler\...\rasat-g-win").
std::string shorten_path_display(const std::string &path_utf8, size_t max_chars);

// Oturum basligi: tek satir, sanitize, en fazla 50 karakter.
std::string make_session_title(const std::string &raw_text);

} // namespace rasat

#endif
