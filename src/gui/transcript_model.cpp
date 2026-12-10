// Rasat Agent — saf GUI transcript modeli, kelime kaydirma ve INI tercihleri (v0.1).
// PLATFORMDAN BAGIMSIZ: <windows.h> ICERMEZ.
#include "gui/transcript_model.h"

#include <cstdio>

#include "cJSON.h"
#include "core/i18n.h"
#include "core/text.h"

namespace rasat {
namespace {

const size_t kDetailLineMaxBytes = 200;
const size_t kTitleMaxBytes = 50;

std::string strip_utf8_bom(const std::string &s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
        return s.substr(3);
    }
    return s;
}

std::string normalize_lf(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n')
                ++i;
            out.push_back('\n');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::vector<std::string> split_lines_lf(const std::string &s) {
    std::vector<std::string> lines;
    std::string norm = normalize_lf(s);
    size_t pos = 0;
    for (;;) {
        size_t nl = norm.find('\n', pos);
        if (nl == std::string::npos) {
            lines.push_back(norm.substr(pos));
            break;
        }
        lines.push_back(norm.substr(pos, nl - pos));
        pos = nl + 1;
    }
    return lines;
}

std::string clip_single_line(const std::string &s, size_t max_bytes) {
    std::string clean = sanitize_output(s);
    for (size_t i = 0; i < clean.size(); ++i) {
        if (clean[i] == '\r' || clean[i] == '\n' || clean[i] == '\t')
            clean[i] = ' ';
    }
    clean = trim(clean);
    if (clean.size() <= max_bytes)
        return clean;
    if (max_bytes <= 3)
        return utf8_truncate(clean, max_bytes);
    return utf8_truncate(clean, max_bytes - 3) + "...";
}

// Bir UTF-8 karakterinin bayt uzunlugu (en az 1).
size_t next_utf8_step(const std::string &s, size_t i) {
    unsigned cp = 0;
    size_t n = utf8_decode(s, i, cp);
    return n > 0 ? n : 1;
}

// Tek kelime (bosluk icermeyen ya da max_width'i asan blok) UTF-8 sinirlarinda bolunur.
void wrap_long_token(const std::string &tok, int max_width_px,
                     const std::function<int(const std::string &)> &measure_px,
                     std::vector<std::string> &out) {
    size_t pos = 0;
    const size_t n = tok.size();
    while (pos < n) {
        size_t step = next_utf8_step(tok, pos);
        size_t end = pos + step;
        while (end < n) {
            size_t next_step = next_utf8_step(tok, end);
            size_t cand_end = end + next_step;
            if (measure_px(tok.substr(pos, cand_end - pos)) > max_width_px)
                break;
            end = cand_end;
        }
        out.push_back(tok.substr(pos, end - pos));
        pos = end;
    }
}

std::string json_str(const cJSON *obj, const char *key) {
    if (obj == nullptr || !cJSON_IsObject(obj))
        return std::string();
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(it) && it->valuestring != nullptr)
        return std::string(it->valuestring);
    return std::string();
}

std::string quick_tool_summary_from_args(const std::string &args_json) {
    cJSON *root = cJSON_Parse(args_json.c_str());
    std::string s;
    if (root != nullptr) {
        if (cJSON_IsObject(root)) {
            s = json_str(root, "command");
            if (s.empty())
                s = json_str(root, "path");
            if (s.empty())
                s = json_str(root, "name");
            if (s.empty())
                s = json_str(root, "target");
        }
        cJSON_Delete(root);
    }
    if (s.empty())
        s = args_json;
    return clip_single_line(s, 120);
}

bool quick_tool_ok_from_result(const std::string &result_json, std::string &err_out) {
    err_out.clear();
    cJSON *root = cJSON_Parse(result_json.c_str());
    if (root == nullptr)
        return true;
    const cJSON *jok = cJSON_GetObjectItemCaseSensitive(root, "ok");
    bool ok = true;
    if (cJSON_IsBool(jok))
        ok = cJSON_IsTrue(jok) != 0;
    if (!ok)
        err_out = clip_single_line(json_str(root, "error"), 120);
    cJSON_Delete(root);
    return ok;
}

long long estimate_model_context_tokens(const std::string &model_name) {
    const std::string low = lower_ascii(model_name);
    if (low.find("deepseek") != std::string::npos)
        return 128000;
    if (low.find("claude") != std::string::npos)
        return 200000;
    if (low.find("gemini") != std::string::npos)
        return 256000;
    if (low.find("gpt-4o") != std::string::npos || low.find("gpt-5") != std::string::npos)
        return 128000;
    return 128000;
}

} // namespace

// ------------------------------------------------------------ INI tercihleri

UiPrefs parse_ui_prefs_ini(const std::string &content) {
    UiPrefs prefs;
    const std::string clean = strip_utf8_bom(content);
    const std::vector<std::string> lines = split_lines_lf(clean);
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string line = trim(lines[i]);
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[')
            continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = lower_ascii(trim(line.substr(0, eq)));
        const std::string val = lower_ascii(trim(line.substr(eq + 1)));
        if (key == "theme") {
            if (val == "teal")
                prefs.theme = UiTheme::Teal;
            else if (val == "gray" || val == "gri")
                prefs.theme = UiTheme::Gray;
        } else if (key == "sidebar") {
            if (val == "1" || val == "true")
                prefs.sidebar_visible = true;
            else if (val == "0" || val == "false")
                prefs.sidebar_visible = false;
        } else if (key == "effort") {
            // Yalniz harf/rakam/-/_ ve en çok 24 karakter: dosyadan gelen metin
            // doğrudan isteğe güvenlik sınırı taşımaz ama yine de dar tutulur.
            bool ok = !val.empty() && val.size() <= 24;
            for (size_t k = 0; ok && k < val.size(); ++k) {
                const char ch = val[k];
                const bool good = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                                  ch == '-' || ch == '_';
                if (!good)
                    ok = false;
            }
            if (ok)
                prefs.effort = val;
        }
    }
    return prefs;
}

std::string serialize_ui_prefs_ini(const UiPrefs &prefs) {
    std::string out;
    out += "theme=";
    out += (prefs.theme == UiTheme::Gray) ? "gray" : "teal";
    out += "\r\nsidebar=";
    out += prefs.sidebar_visible ? "1" : "0";
    out += "\r\n";
    if (!prefs.effort.empty()) {
        out += "effort=";
        out += prefs.effort;
        out += "\r\n";
    }
    return out;
}

// ------------------------------------------------------------ TranscriptModel

TranscriptModel::TranscriptModel() : streaming_assistant_(false) {}

void TranscriptModel::clear() {
    items_.clear();
    streaming_assistant_ = false;
}

void TranscriptModel::enforce_limit() {
    if (items_.size() > kMaxItems) {
        size_t drop = items_.size() - kMaxItems;
        items_.erase(items_.begin(), items_.begin() + static_cast<ptrdiff_t>(drop));
    }
}

size_t TranscriptModel::add_user_message(const std::string &clean_text) {
    finalize_assistant_stream();
    TranscriptItem it;
    it.kind = TranscriptKind::UserMessage;
    it.text = clean_text;
    items_.push_back(it);
    enforce_limit();
    return items_.size() - 1;
}

size_t TranscriptModel::append_assistant_stream(const std::string &clean_chunk) {
    if (clean_chunk.empty())
        return items_.empty() ? 0 : items_.size() - 1;
    if (streaming_assistant_ && !items_.empty() &&
        items_.back().kind == TranscriptKind::AssistantMessage) {
        items_.back().text += clean_chunk;
        return items_.size() - 1;
    }
    TranscriptItem it;
    it.kind = TranscriptKind::AssistantMessage;
    it.text = clean_chunk;
    items_.push_back(it);
    streaming_assistant_ = true;
    enforce_limit();
    return items_.size() - 1;
}

void TranscriptModel::finalize_assistant_stream() { streaming_assistant_ = false; }

size_t TranscriptModel::add_tool_start(const std::string &name, const std::string &summary,
                                       const std::string &args_json, unsigned long now_ms) {
    finalize_assistant_stream();
    TranscriptItem it;
    it.kind = TranscriptKind::ToolCall;
    it.tool_name = clip_single_line(name, 64);
    it.tool_summary = clip_single_line(summary, 140);
    it.tool_args_raw = args_json;
    it.tool_detail_preview = format_tool_detail_preview(args_json, std::string(), 20);
    it.tool_status = ToolStatus::Running;
    it.start_tick_ms = now_ms;
    it.end_tick_ms = now_ms;
    it.expanded = false;
    items_.push_back(it);
    enforce_limit();
    return items_.size() - 1;
}

bool TranscriptModel::finish_tool_call(const std::string &name, const std::string &result_json,
                                       bool ok, const std::string &error_brief,
                                       unsigned long now_ms) {
    const std::string clean_name = clip_single_line(name, 64);
    for (size_t i = items_.size(); i > 0; --i) {
        TranscriptItem &it = items_[i - 1];
        if (it.kind == TranscriptKind::ToolCall && it.tool_status == ToolStatus::Running &&
            (clean_name.empty() || it.tool_name == clean_name)) {
            it.tool_status = ok ? ToolStatus::Success : ToolStatus::Error;
            it.end_tick_ms = now_ms;
            it.tool_result_raw = result_json;
            it.tool_error_brief = ok ? std::string() : clip_single_line(error_brief, 140);
            it.tool_detail_preview =
                format_tool_detail_preview(it.tool_args_raw, result_json, 20);
            return true;
        }
    }
    // Eslesen acik cagri yoksa yine de tamamlanmis satir ekle.
    finalize_assistant_stream();
    TranscriptItem it;
    it.kind = TranscriptKind::ToolCall;
    it.tool_name = clean_name;
    it.tool_result_raw = result_json;
    it.tool_error_brief = ok ? std::string() : clip_single_line(error_brief, 140);
    it.tool_detail_preview = format_tool_detail_preview(std::string(), result_json, 20);
    it.tool_status = ok ? ToolStatus::Success : ToolStatus::Error;
    it.start_tick_ms = now_ms;
    it.end_tick_ms = now_ms;
    items_.push_back(it);
    enforce_limit();
    return false;
}

bool TranscriptModel::toggle_tool_expanded(size_t index) {
    if (index >= items_.size())
        return false;
    if (items_[index].kind != TranscriptKind::ToolCall)
        return false;
    items_[index].expanded = !items_[index].expanded;
    return true;
}

size_t TranscriptModel::add_approval_card(unsigned long gen, const std::string &tool,
                                          const std::string &summary_escaped,
                                          const std::string &reason_escaped) {
    finalize_assistant_stream();
    TranscriptItem it;
    it.kind = TranscriptKind::ApprovalCard;
    it.approval_gen = gen;
    it.approval_tool = tool;
    it.approval_summary = summary_escaped;
    it.approval_reason = reason_escaped;
    it.approval_state = ApprovalCardState::Pending;
    items_.push_back(it);
    enforce_limit();
    return items_.size() - 1;
}

bool TranscriptModel::resolve_approval_card(unsigned long gen, ApprovalCardState state,
                                            bool remove_card) {
    for (size_t i = items_.size(); i > 0; --i) {
        size_t idx = i - 1;
        TranscriptItem &it = items_[idx];
        if (it.kind == TranscriptKind::ApprovalCard &&
            it.approval_state == ApprovalCardState::Pending &&
            (gen == 0 || it.approval_gen == gen)) {
            if (remove_card) {
                items_.erase(items_.begin() + static_cast<ptrdiff_t>(idx));
            } else {
                it.approval_state = state;
            }
            return true;
        }
    }
    return false;
}

bool TranscriptModel::has_pending_approval() const {
    return pending_approval_index() != std::string::npos;
}

unsigned long TranscriptModel::pending_approval_gen() const {
    size_t idx = pending_approval_index();
    return idx == std::string::npos ? 0 : items_[idx].approval_gen;
}

size_t TranscriptModel::pending_approval_index() const {
    for (size_t i = items_.size(); i > 0; --i) {
        const TranscriptItem &it = items_[i - 1];
        if (it.kind == TranscriptKind::ApprovalCard &&
            it.approval_state == ApprovalCardState::Pending) {
            return i - 1;
        }
    }
    return std::string::npos;
}

size_t TranscriptModel::add_notice(const std::string &clean_text) {
    finalize_assistant_stream();
    TranscriptItem it;
    it.kind = TranscriptKind::Notice;
    it.text = clean_text;
    items_.push_back(it);
    enforce_limit();
    return items_.size() - 1;
}

size_t TranscriptModel::add_warning(const std::string &clean_text) {
    finalize_assistant_stream();
    TranscriptItem it;
    it.kind = TranscriptKind::Warning;
    it.text = clean_text;
    items_.push_back(it);
    enforce_limit();
    return items_.size() - 1;
}

size_t TranscriptModel::add_error(const std::string &clean_text) {
    finalize_assistant_stream();
    TranscriptItem it;
    it.kind = TranscriptKind::Error;
    it.text = clean_text;
    items_.push_back(it);
    enforce_limit();
    return items_.size() - 1;
}

std::string TranscriptModel::item_copy_text(size_t index, unsigned long now_ms) const {
    if (index >= items_.size())
        return std::string();
    const TranscriptItem &it = items_[index];
    switch (it.kind) {
    case TranscriptKind::UserMessage:
    case TranscriptKind::AssistantMessage:
    case TranscriptKind::Notice:
    case TranscriptKind::Warning:
    case TranscriptKind::Error:
        return it.text;
    case TranscriptKind::ToolCall: {
        std::string s = format_tool_header(it, now_ms);
        if (!it.tool_detail_preview.empty()) {
            s += "\n";
            s += it.tool_detail_preview;
        }
        return s;
    }
    case TranscriptKind::ApprovalCard: {
        std::string s = std::string(L("Approval needed \xE2\x80\x94 ", "Onay gerekiyor \xE2\x80\x94 ")) + it.approval_tool;
        if (!it.approval_summary.empty())
            s += "\n" + it.approval_summary;
        if (!it.approval_reason.empty())
            s += "\nNeden: " + it.approval_reason;
        return s;
    }
    }
    return std::string();
}

std::string TranscriptModel::all_copy_text(unsigned long now_ms) const {
    std::string out;
    for (size_t i = 0; i < items_.size(); ++i) {
        if (!out.empty())
            out += "\n\n";
        const TranscriptItem &it = items_[i];
        if (it.kind == TranscriptKind::UserMessage)
            out += "Sen:\n";
        else if (it.kind == TranscriptKind::AssistantMessage)
            out += "Rasat:\n";
        out += item_copy_text(i, now_ms);
    }
    return out;
}

void TranscriptModel::populate_from_api_history(const std::vector<std::string> &api_messages) {
    clear();
    // r19-O04: enforce_limit() sınır aşılınca BAŞTAN öğe siler; öğe indeksleri kayar.
    // Eski kod pending_calls içinde ham indeks tuttuğu için >kMaxItems geçmişte bir
    // araç sonucu ilgisiz (ör. UserMessage) öğenin üstüne yazılıyordu. Burada üretilen
    // öğe sayısı ayrıca sayılır ve eşleşmede silinen öğe payı düşülür: indeks kaymaz.
    std::vector<std::pair<std::string, size_t> > pending_calls; // (id, HAM öğe indeksi)
    size_t raw_count = 0; // şimdiye kadar üretilen öğe sayısı (kırpma öncesi)
    for (size_t i = 0; i < api_messages.size(); ++i) {
        cJSON *msg = cJSON_Parse(api_messages[i].c_str());
        if (msg == nullptr || !cJSON_IsObject(msg)) {
            if (msg != nullptr)
                cJSON_Delete(msg);
            continue;
        }
        const std::string role = json_str(msg, "role");
        const std::string content = json_str(msg, "content");
        if (role == "user") {
            if (!content.empty()) {
                add_user_message(sanitize_output(content));
                ++raw_count;
            }
        } else if (role == "assistant") {
            if (!content.empty()) {
                append_assistant_stream(sanitize_output(content));
                finalize_assistant_stream();
                ++raw_count;
            }
            const cJSON *tcs = cJSON_GetObjectItemCaseSensitive(msg, "tool_calls");
            if (cJSON_IsArray(tcs)) {
                const int n = cJSON_GetArraySize(tcs);
                for (int k = 0; k < n; ++k) {
                    const cJSON *tc = cJSON_GetArrayItem(tcs, k);
                    if (!cJSON_IsObject(tc))
                        continue;
                    const std::string cid = json_str(tc, "id");
                    const cJSON *fn = cJSON_GetObjectItemCaseSensitive(tc, "function");
                    const std::string fname = json_str(fn, "name");
                    const std::string fargs = json_str(fn, "arguments");
                    add_tool_start(fname, quick_tool_summary_from_args(fargs), fargs, 0);
                    ++raw_count;
                    // Durum Running kalır: yalnız eşleşen sonuç Success/Error yapar.
                    // (Eski kod burada Success işaretliyordu; kırpılmış çağrı ✓ görünürdü.)
                    if (!cid.empty())
                        pending_calls.push_back(std::make_pair(cid, raw_count - 1));
                }
            }
        } else if (role == "tool") {
            const std::string cid = json_str(msg, "tool_call_id");
            std::string err_brief;
            const bool ok = quick_tool_ok_from_result(content, err_brief);
            const size_t dropped = (raw_count > kMaxItems) ? raw_count - kMaxItems : 0;
            bool matched = false;
            for (size_t k = 0; k < pending_calls.size(); ++k) {
                if (pending_calls[k].first != cid)
                    continue;
                const size_t raw_idx = pending_calls[k].second;
                if (raw_idx < dropped)
                    continue; // bu çağrı kırpıldı: eşleştirilecek öğe kalmadı
                const size_t idx = raw_idx - dropped;
                if (idx >= items_.size() || items_[idx].kind != TranscriptKind::ToolCall)
                    continue;
                TranscriptItem &it = items_[idx];
                it.tool_status = ok ? ToolStatus::Success : ToolStatus::Error;
                it.tool_result_raw = content;
                it.tool_error_brief = err_brief;
                it.tool_detail_preview = format_tool_detail_preview(it.tool_args_raw, content, 20);
                matched = true;
                break;
            }
            if (!matched) {
                // Eşleşmeyen (yetim/kırpılmış) sonuç: kendi satırı olarak eklenir.
                const std::string tname = json_str(msg, "name");
                const size_t idx = add_tool_start(tname, std::string(), std::string(), 0);
                ++raw_count;
                items_[idx].tool_status = ok ? ToolStatus::Success : ToolStatus::Error;
                items_[idx].tool_result_raw = content;
                items_[idx].tool_error_brief = err_brief;
                items_[idx].tool_detail_preview =
                    format_tool_detail_preview(std::string(), content, 20);
            }
        }
        cJSON_Delete(msg);
    }
    finalize_assistant_stream();
    // Sonucu gelmeyen (kırpılmış) araç çağrıları başarı gösterilmez.
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].kind == TranscriptKind::ToolCall && items_[i].tool_status == ToolStatus::Running) {
            items_[i].tool_status = ToolStatus::Error;
            items_[i].tool_error_brief = L("no result (truncated)", "sonuç yok (kırpılmış)");
        }
    }
}

void TranscriptModel::populate_preview() {
    clear();
    add_user_message(L(
        "Check the GUI layout, list the build folder and ask for approval before deleting the "
        "temporary cache file.",
        "GUI yerle\xC5\x9F" "imini kontrol et, build klas\xC3\xB6r\xC3\xBCn\xC3\xBC listele ve "
        "ge\xC3\xA7ici \xC3\xB6nbellek dosyas\xC4\xB1n\xC4\xB1 silmeden \xC3\xB6nce onay iste."));

    append_assistant_stream(L(
        "OK, I first read the theme settings and listed the build folder. The classic Win32 "
        "components and the single-.exe structure are preserved.",
        "Tamam, \xC3\xB6nce tema ayarlar\xC4\xB1n\xC4\xB1 okuyup build klas\xC3\xB6r\xC3\xBCn\xC3\xBC "
        "listeledim. Klasik Win32 bile\xC5\x9F" "enleri ve tek .exe yap\xC4\xB1s\xC4\xB1 korunuyor."));
    finalize_assistant_stream();

    // 1. Tamamlanmis kapali arac satiri
    add_tool_start("read_file", "src/gui/theme.cpp",
                   "{\"path\":\"src/gui/theme.cpp\",\"offset\":1,\"limit\":40}", 1000);
    finish_tool_call("read_file",
                     L("{\"ok\":true,\"content\":\"1|// theme and rasat-ui.ini\\n2|ThemeColors theme_colors(UiTheme t)\"}",
                       "{\"ok\":true,\"content\":\"1|// tema ve rasat-ui.ini\\n2|ThemeColors theme_colors(UiTheme t)\"}"),
                     true, std::string(), 1200);

    // 2. Tamamlanmis ve ACILMIS arac satiri
    size_t open_idx = add_tool_start("terminal", "dir /b build",
                                     "{\"command\":\"dir /b build\"}", 1300);
    finish_tool_call("terminal",
                     "{\"ok\":true,\"stdout\":\"rasat.exe\\nobj\\nobj-app\\nverify\\ngui-home\"}",
                     true, std::string(), 1700);
    toggle_tool_expanded(open_idx);

    // 3. Hatali arac satiri + hata satiri
    add_tool_start("write_file", "C:\\Windows\\system.ini",
                   "{\"path\":\"C:\\\\Windows\\\\system.ini\",\"content\":\"test\"}", 1800);
    finish_tool_call("write_file",
                     L("{\"ok\":false,\"error\":\"access denied: system folder\"}",
                       "{\"ok\":false,\"error\":\"eri\xC5\x9Fim reddedildi: sistem klas\xC3\xB6r\xC3\xBC\"}"),
                     false,
                     L("access denied: system folder",
                       "eri\xC5\x9Fim reddedildi: sistem klas\xC3\xB6r\xC3\xBC"),
                     1900);
    add_error(L("Error: C:\\Windows\\system.ini could not be written \xE2\x80\x94 protected path "
                "rejected.",
                "Hata: C:\\Windows\\system.ini yaz\xC4\xB1lamad\xC4\xB1 \xE2\x80\x94 korumal\xC4\xB1 yol reddedildi."));

    // 4. Bekleyen onay karti (dugmeler onizleme modunda yalniz karti kapatir)
    add_approval_card(1, "terminal",
                      L("del /q build\\old-cache.tmp", "del /q build\\eski-onbellek.tmp"),
                      L("The command can delete a local file; user approval is required.",
                        "Komut yerel dosya silebilir; kullan\xC4\xB1" "c\xC4\xB1 onay\xC4\xB1 gerekiyor."));
}

size_t TranscriptModel::total_chars() const {
    size_t total = 0;
    for (size_t i = 0; i < items_.size(); ++i) {
        const TranscriptItem &it = items_[i];
        total += it.text.size();
        total += it.tool_args_raw.size();
        total += it.tool_result_raw.size();
        total += it.approval_summary.size();
    }
    return total;
}

std::string TranscriptModel::first_user_title() const {
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].kind == TranscriptKind::UserMessage && !items_[i].text.empty())
            return make_session_title(items_[i].text);
    }
    return std::string();
}

// ------------------------------------------------------------ Saf bicimleme

std::string format_duration_sec(unsigned long ms) {
    const unsigned long tenths = (ms + 50UL) / 100UL;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lu.%lu %s", tenths / 10UL, tenths % 10UL, L("s", "sn"));
    return std::string(buf);
}

std::string format_tool_title(const TranscriptItem &it) {
    // ▸ (U+25B8 = E2 96 B8), ▾ (U+25BE = E2 96 BE)
    std::string s = it.expanded ? "\xE2\x96\xBE " : "\xE2\x96\xB8 ";
    s += it.tool_name;
    if (!it.tool_summary.empty()) {
        s += " ";
        s += it.tool_summary;
    }
    return s;
}

std::string format_tool_badge(const TranscriptItem &it, unsigned long now_ms) {
    std::string glyph;
    switch (tool_badge_glyph(it)) {
    case ToolBadgeGlyph::Check:
        // ✓ (U+2713 = E2 9C 93) — yalniz kopyalama/erisilebilirlik metni icin
        glyph = "\xE2\x9C\x93 ";
        break;
    case ToolBadgeGlyph::Cross:
        // ✗ (U+2717 = E2 9C 97)
        glyph = "\xE2\x9C\x97 ";
        break;
    case ToolBadgeGlyph::Dot:
    default:
        // … (U+2026 = E2 80 A6)
        glyph = "\xE2\x80\xA6 ";
        break;
    }
    return glyph + format_tool_badge_text(it, now_ms);
}

ToolBadgeGlyph tool_badge_glyph(const TranscriptItem &it) {
    if (it.tool_status == ToolStatus::Running)
        return ToolBadgeGlyph::Dot;
    if (it.tool_status == ToolStatus::Success)
        return ToolBadgeGlyph::Check;
    return ToolBadgeGlyph::Cross;
}

std::string format_tool_badge_text(const TranscriptItem &it, unsigned long now_ms) {
    if (it.tool_status == ToolStatus::Running) {
        unsigned long elapsed = (now_ms >= it.start_tick_ms) ? (now_ms - it.start_tick_ms) : 0UL;
        return format_duration_sec(elapsed);
    }
    unsigned long dur =
        (it.end_tick_ms >= it.start_tick_ms) ? (it.end_tick_ms - it.start_tick_ms) : 0UL;
    return format_duration_sec(dur);
}

std::string format_tool_header(const TranscriptItem &it, unsigned long now_ms) {
    return format_tool_title(it) + "  " + format_tool_badge(it, now_ms);
}

std::string format_tool_detail_preview(const std::string &args_json,
                                       const std::string &result_json, size_t max_lines) {
    if (max_lines == 0)
        return std::string();

    std::vector<std::string> lines;
    auto push_section = [&](const char *label, const std::string &raw, size_t section_cap) {
        if (raw.empty() || lines.size() >= max_lines)
            return;
        // JSON icerigindeki okunabilir alanlari cikar (stdout/content/error varsa oncelikli).
        std::string body = raw;
        cJSON *root = cJSON_Parse(raw.c_str());
        if (root != nullptr && cJSON_IsObject(root)) {
            std::string extracted = json_str(root, "stdout");
            std::string stderr_s = json_str(root, "stderr");
            if (!stderr_s.empty()) {
                if (!extracted.empty())
                    extracted += "\n";
                extracted += "[stderr] " + stderr_s;
            }
            if (extracted.empty())
                extracted = json_str(root, "content");
            if (extracted.empty())
                extracted = json_str(root, "error");
            if (!extracted.empty())
                body = extracted;
        }
        if (root != nullptr)
            cJSON_Delete(root);

        std::string clean = sanitize_output(body);
        std::vector<std::string> raw_lines = split_lines_lf(clean);
        if (raw_lines.empty())
            return;

        size_t added = 0;
        for (size_t i = 0; i < raw_lines.size(); ++i) {
            if (added >= section_cap || lines.size() >= max_lines) {
                size_t rem = raw_lines.size() - i;
                if (rem > 0 && !lines.empty()) {
                    std::string note = "... (+" + std::to_string(rem) +
                                       L(" more lines)", " sat\xC4\xB1r daha)");
                    if (lines.size() < max_lines)
                        lines.push_back(note);
                    else
                        lines.back() = note;
                }
                break;
            }
            std::string ln = raw_lines[i];
            if (ln.size() > kDetailLineMaxBytes)
                ln = utf8_truncate(ln, kDetailLineMaxBytes - 3) + "...";
            if (i == 0 && label != nullptr && label[0] != '\0')
                lines.push_back(std::string(label) + ": " + ln);
            else
                lines.push_back(std::string("  ") + ln);
            ++added;
        }
    };

    const size_t args_cap = (max_lines > 6) ? 4 : (max_lines / 2);
    push_section("arg", args_json, args_cap);
    size_t res_cap = (lines.size() < max_lines) ? (max_lines - lines.size()) : 0;
    push_section(L("result", "sonu\xC3\xA7"), result_json, res_cap);

    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0)
            out.push_back('\n');
        out += lines[i];
    }
    return out;
}

std::string format_approval_resolved_line(const TranscriptItem &it) {
    std::string status;
    switch (it.approval_state) {
    case ApprovalCardState::Approved:
        status = L("Approved", "Onayland\xC4\xB1");
        break;
    case ApprovalCardState::ApprovedSession:
        status = L("Approved for this session", "Bu oturumda onayland\xC4\xB1");
        break;
    case ApprovalCardState::Rejected:
        status = L("Rejected", "Reddedildi");
        break;
    case ApprovalCardState::Pending:
        status = L("Awaiting approval", "Onay bekliyor");
        break;
    }
    std::string line = status + " \xE2\x80\x94 " + it.approval_tool;
    if (!it.approval_summary.empty())
        line += ": " + it.approval_summary;
    return line;
}

std::vector<std::string> wrap_text_measured(
    const std::string &utf8, int max_width_px,
    const std::function<int(const std::string &)> &measure_px) {
    std::vector<std::string> result;
    const std::vector<std::string> paragraphs = split_lines_lf(utf8);
    if (max_width_px <= 0 || !measure_px)
        return paragraphs;

    for (size_t p = 0; p < paragraphs.size(); ++p) {
        const std::string &para = paragraphs[p];
        if (para.empty()) {
            result.push_back(std::string());
            continue;
        }
        if (measure_px(para) <= max_width_px) {
            result.push_back(para);
            continue;
        }

        // Paragrafi bosluk/kelime parcalarina ayirip satir satir yerlestir.
        std::string cur;
        size_t i = 0;
        const size_t n = para.size();
        while (i < n) {
            // Bosluk oneki + kelime parcasi
            size_t ws_start = i;
            while (i < n && (para[i] == ' ' || para[i] == '\t'))
                ++i;
            size_t word_start = i;
            while (i < n && para[i] != ' ' && para[i] != '\t')
                ++i;

            std::string spaces = para.substr(ws_start, word_start - ws_start);
            std::string word = para.substr(word_start, i - word_start);

            if (cur.empty()) {
                std::string piece = spaces + word;
                if (measure_px(piece) <= max_width_px) {
                    cur = piece;
                } else {
                    std::vector<std::string> broken;
                    wrap_long_token(piece, max_width_px, measure_px, broken);
                    for (size_t k = 0; k + 1 < broken.size(); ++k)
                        result.push_back(broken[k]);
                    if (!broken.empty())
                        cur = broken.back();
                }
            } else {
                std::string cand = cur + spaces + word;
                if (measure_px(cand) <= max_width_px) {
                    cur = cand;
                } else {
                    result.push_back(cur);
                    cur.clear();
                    if (word.empty())
                        continue;
                    if (measure_px(word) <= max_width_px) {
                        cur = word;
                    } else {
                        std::vector<std::string> broken;
                        wrap_long_token(word, max_width_px, measure_px, broken);
                        for (size_t k = 0; k + 1 < broken.size(); ++k)
                            result.push_back(broken[k]);
                        if (!broken.empty())
                            cur = broken.back();
                    }
                }
            }
        }
        if (!cur.empty())
            result.push_back(cur);
    }
    return result;
}

std::string format_context_status(size_t approx_chars, long long known_prompt_tokens,
                                  const std::string &model_name) {
    const long long limit = estimate_model_context_tokens(model_name);
    if (limit <= 0)
        return L("Context ~0%", "Ba\xC4\x9Flam ~%0");
    bool approx = (known_prompt_tokens <= 0);
    long long tokens = approx ? static_cast<long long>((approx_chars + 3) / 4) : known_prompt_tokens;
    long long pct = (tokens * 100LL) / limit;
    if (pct < 0)
        pct = 0;
    if (pct > 100)
        pct = 100;
    char buf[48];
    // Yuzde isareti dile gore: Turkce "%10", Ingilizce "10%".
    if (current_lang() == Lang::En)
        std::snprintf(buf, sizeof(buf), approx ? "Context ~%lld%%" : "Context %lld%%", pct);
    else if (approx)
        std::snprintf(buf, sizeof(buf), "Ba\xC4\x9Flam ~%%%lld", pct);
    else
        std::snprintf(buf, sizeof(buf), "Ba\xC4\x9Flam %%%lld", pct);
    return std::string(buf);
}

std::string shorten_path_display(const std::string &path_utf8, size_t max_chars) {
    std::string s = sanitize_output(path_utf8);
    if (max_chars < 10 || s.size() <= max_chars)
        return s;
    // Surucu koku + "..." + son bilesen(ler)
    size_t last_sep = s.find_last_of("\\/");
    if (last_sep != std::string::npos && last_sep + 1 < s.size()) {
        std::string tail = s.substr(last_sep); // "\klasor"
        std::string head;
        if (s.size() >= 3 && s[1] == ':' && (s[2] == '\\' || s[2] == '/'))
            head = s.substr(0, 3);
        if (!head.empty() && head.size() + 3 + tail.size() <= max_chars)
            return head + "..." + tail;
        if (3 + tail.size() <= max_chars)
            return "..." + tail;
    }
    return utf8_truncate(s, max_chars - 3) + "...";
}

std::string make_session_title(const std::string &raw_text) {
    std::string t = clip_single_line(raw_text, kTitleMaxBytes);
    if (t.empty())
        return L("New chat", "Yeni sohbet");
    return t;
}

} // namespace rasat
