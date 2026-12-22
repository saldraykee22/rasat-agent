// Rasat Agent — slash komutlari (v0.1) uygulamasi.
// Saf mantik: <windows.h> yok, ag yok (tasima enjekte edilir), saat cagirana ait.
#include "app/slash.h"

#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

#include "cJSON.h"
#include "core/chat.h"
#include "core/i18n.h"
#include "core/redact.h"
#include "core/text.h"
#include "platform/fs_win32.h"

namespace rasat {
namespace {

const size_t kMemoryPreviewEntries = 3;
const size_t kMemoryPreviewBytes = 120;
const size_t kPingBodyLimit = 1024 * 1024;  // /test yaniti en cok 1 MiB toplanir
const size_t kPingDetailBytes = 160;

bool slash_ascii_alpha(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool slash_ascii_digit(char c) { return c >= '0' && c <= '9'; }

// "C:\..." ya da "C:/..." bicimi. UNC (\\server), surucu-goreli (C:foo) ve
// goreli yollar reddedilir: /cwd yalniz mutlak klasor kabul eder.
bool is_absolute_drive_path(const std::string &p) {
    return p.size() >= 3 && slash_ascii_alpha(p[0]) && p[1] == ':' &&
           (p[2] == '\\' || p[2] == '/');
}

std::string thousands(size_t n) {
    const std::string raw = std::to_string((unsigned long long)n);
    if (raw.size() <= 3)
        return raw;
    std::string out;
    const size_t rem = raw.size() % 3;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (i > 0 && (i % 3) == rem)
            out.push_back(',');
        out.push_back(raw[i]);
    }
    return out;
}

std::string percent_of(size_t used, size_t limit) {
    if (limit == 0)
        return std::string();
    size_t pct = (used * 100) / limit;
    if (pct > 100)
        pct = 100;
    return std::to_string((unsigned long long)pct) + "%";
}

// Komut sozcugu ile argumani ayirir (ilk bosluk/sekme).
void split_command(const std::string &line, std::string &cmd, std::string &arg) {
    const size_t sp = line.find_first_of(" \t");
    if (sp == std::string::npos) {
        cmd = line;
        arg.clear();
        return;
    }
    cmd = line.substr(0, sp);
    arg = trim(line.substr(sp + 1));
}

void memory_view_lines(std::vector<std::string> &lines, const char *label,
                       const MemoryTargetView &v, const std::string &api_key) {
    std::string head = std::string(label) + ": ";
    if (!v.enabled) {
        head += L("disabled (memory config)", "kapalı (memory config)");
        lines.push_back(redact_secrets(head, api_key));
        return;
    }
    head += std::to_string((unsigned long long)v.entry_count) +
            L(" entries · ", " girdi · ") + thousands(v.used_chars) + "/" +
            thousands(v.limit_chars) + L(" characters", " karakter");
    const std::string pct = percent_of(v.used_chars, v.limit_chars);
    if (!pct.empty())
        head += " (" + pct + ")";
    lines.push_back(redact_secrets(sanitize_output(head), api_key));

    size_t shown = 0;
    for (size_t i = 0; i < v.entries.size() && shown < kMemoryPreviewEntries; ++i) {
        std::string one = display_preview(v.entries[i], kMemoryPreviewBytes);
        one = sanitize_output(one);
        lines.push_back(redact_secrets("  [" + std::to_string((unsigned long long)(shown + 1)) +
                                           "] " + one,
                                       api_key));
        ++shown;
    }
    if (v.entries.size() > shown)
        lines.push_back("  … +" + std::to_string((unsigned long long)(v.entries.size() - shown)) +
                        L(" entries", " girdi"));
}

// /cwd argumanini dogrular. Basarida abs ve utf8_out dolar; aksi halde hata
// satiri lines'a eklenir.
bool resolve_cwd_argument(const std::string &arg, const SlashHooks &hooks, std::wstring &abs,
                          std::string &utf8_out, std::vector<std::string> &lines) {
    const std::string shown = sanitize_output(arg);
    if (!is_absolute_drive_path(arg)) {
        lines.push_back(std::string(L("invalid working folder (an absolute drive path is required): ",
                                      "geçersiz çalışma klasörü (mutlak sürücü yolu gerekli): ")) +
                        shown);
        return false;
    }
    const std::string base = hooks.get_cwd ? hooks.get_cwd() : std::string();
    std::string err;
    if (!fs_resolve_path(base, arg, abs, err)) {
        lines.push_back(std::string(L("invalid working folder: ", "geçersiz çalışma klasörü: ")) +
                        sanitize_output(err));
        return false;
    }
    bool exists = false;
    bool is_dir = false;
    if (!fs_path_exists(abs, exists, is_dir, err)) {
        lines.push_back(std::string(L("working folder could not be checked: ",
                                      "çalışma klasörü denetlenemedi: ")) +
                        sanitize_output(err));
        return false;
    }
    if (!exists) {
        lines.push_back(std::string(L("folder not found: ", "klasör bulunamadı: ")) + shown);
        return false;
    }
    if (!is_dir) {
        lines.push_back(std::string(L("not a folder: ", "klasör değil: ")) + shown);
        return false;
    }
    FsPathFlags flags;
    if (!fs_check_reparse(abs, flags, err)) {
        lines.push_back(std::string(L("working folder reparse check failed: ",
                                      "çalışma klasörü reparse denetimi başarısız: ")) +
                        sanitize_output(err));
        return false;
    }
    if (flags.target_reparse || flags.ancestor_reparse) {
        lines.push_back(std::string(L("reparse point (junction/symlink) rejected: ",
                                      "reparse noktası (junction/symlink) reddedildi: ")) +
                        shown);
        return false;
    }
    utf8_out = fs_utf8_from_wide(abs);
    return true;
}

// Unix saniyeden UTC gun.ay.yil bicimi (Howard Hinnant gun algoritmasi;
// sidebar.cpp ile ayni donusum, saat/tarih kutuphanesine bagli degil).
std::string slash_format_unix_date(unsigned long long unix_sec) {
    if (unix_sec == 0)
        return std::string("-");
    const long long day = static_cast<long long>(unix_sec / 86400ULL);
    const long long z = day + 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned long long doe = static_cast<unsigned long long>(z - era * 146097);
    const unsigned long long yoe =
        (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = static_cast<long long>(yoe) + era * 400LL;
    const unsigned long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned long long mp = (5 * doy + 2) / 153;
    const unsigned long long d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned long long m = (mp < 10 ? mp + 3 : mp - 9);
    if (m <= 2)
        ++y;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02llu.%02llu.%04lld", d, m, y);
    return std::string(buf);
}

// Tamami rakamsa sayisal degeri yazar (tasma durumunda buyuk deger).
bool slash_parse_small_number(const std::string &s, size_t &out) {
    if (s.empty())
        return false;
    unsigned long long v = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (!slash_ascii_digit(s[i]))
            return false;
        v = v * 10ULL + (unsigned long long)(s[i] - '0');
        if (v > 1000000ULL)
            v = 1000001ULL; // liste boyunu asar; aralik denetimi reddeder
    }
    out = (size_t)v;
    return true;
}

}  // namespace

std::vector<SlashCommandInfo> slash_commands() {
    // v1-i18n: birincil ad secili dilde gorunur; diger dilin adi takma ad olarak
    // kalir ve HER IKI dilde de kabul edilir (ayristirma adlari degistirmez).
    // Turkce metinler (ad/aciklama) aynen korunur.
    struct Entry {
        const char *en_name;
        const char *tr_name;
        const char *en_desc;
        const char *tr_desc;
    };
    const Entry kEntries[] = {
        {"/help", "/yardım", "show the command list", "komut listesini yaz"},
        {"/new", "/yeni", "clear history, start a new session", "geçmişi sil, yeni oturum"},
        {"/resume", "/devam", "reopen a past session: /resume [n|id]",
         "eski oturumu yeniden aç: /devam [n|kimlik]"},
        {"/stop", "/dur", "stop the running turn (Ctrl+C in the CLI)",
         "çalışan turu durdur (CLI'de Ctrl+C)"},
        {"/model", "/model", "show the active model / change it for this session: /model <name>",
         "etkin modeli yaz / bu oturumda değiştir: /model <ad>"},
        {"/provider", "/provider", "show the active provider / change it: /provider <name>",
         "etkin sağlayıcıyı yaz / değiştir: /provider <ad>"},
        {"/effort", "/effort", "show the reasoning effort / change it: /effort <level>",
         "düşünme seviyesini yaz / değiştir: /effort <seviye>"},
        {"/memory", "/hafıza", "show MEMORY.md and USER.md usage + preview",
         "MEMORY.md ve USER.md kullanımı + önizleme"},
        {"/yolo", "/yolo", "approval mode: /yolo [on|off|status] (no argument: toggle)",
         "onay modu: /yolo [on|off|status] (argümansız: değiştir)"},
        {"/cwd", "/cwd", "show / change the tools' working folder: /cwd <path>",
         "araçların çalışma klasörünü yaz / değiştir: /cwd <yol>"},
        {"/test", "/test", "test the model connection", "model bağlantısını test et"},
        {"/exit", "/çıkış", "exit (CLI only)", "çık (yalnız CLI)"},
    };
    const bool en = (current_lang() == Lang::En);
    std::vector<SlashCommandInfo> list;
    for (size_t i = 0; i < sizeof(kEntries) / sizeof(kEntries[0]); ++i) {
        SlashCommandInfo c;
        c.name = en ? kEntries[i].en_name : kEntries[i].tr_name;
        const char *other = en ? kEntries[i].tr_name : kEntries[i].en_name;
        if (std::string(other) != c.name)
            c.aliases.push_back(other);
        c.description = en ? kEntries[i].en_desc : kEntries[i].tr_desc;
        list.push_back(c);
    }
    return list;
}

std::vector<std::string> slash_help_lines() {
    std::vector<std::string> lines;
    lines.push_back(L("commands:", "komutlar:"));
    const std::vector<SlashCommandInfo> cmds = slash_commands();
    for (size_t i = 0; i < cmds.size(); ++i) {
        std::string head = "  " + cmds[i].name;
        if (!cmds[i].aliases.empty()) {
            head += " (";
            for (size_t k = 0; k < cmds[i].aliases.size(); ++k) {
                if (k > 0)
                    head += ", ";
                head += cmds[i].aliases[k];
            }
            head += ")";
        }
        while (head.size() < 22)
            head += ' ';
        lines.push_back(head + cmds[i].description);
    }
    return lines;
}

bool slash_model_name_valid(const std::string &name) {
    if (name.empty() || name.size() > 128)
        return false;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        const bool ok = slash_ascii_alpha(c) || slash_ascii_digit(c) || c == '.' || c == '_' ||
                        c == ':' || c == '/' || c == '#' || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

SlashResult execute_slash_command(const std::string &input, const SlashHooks &hooks) {
    SlashResult result;
    const std::string line = trim(input);
    if (line.empty() || line[0] != '/')
        return result;
    result.handled = true;

    std::string cmd;
    std::string arg;
    split_command(line, cmd, arg);

    if (cmd == "/help" || cmd == "/yardım") {
        result.lines = slash_help_lines();
        return result;
    }
    if (cmd == "/new" || cmd == "/yeni") {
        result.action = SlashAction::NewSession;
        result.lines.push_back(L("New session.", "Yeni oturum."));
        return result;
    }
    if (cmd == "/stop" || cmd == "/dur") {
        result.action = SlashAction::StopTurn;
        return result;
    }
    if (cmd == "/model") {
        if (arg.empty()) {
            const std::string model = hooks.get_model ? hooks.get_model() : std::string();
            result.lines.push_back(std::string(L("active model: ", "etkin model: ")) +
                                   (model.empty() ? std::string("-") : sanitize_output(model)));
            return result;
        }
        if (!slash_model_name_valid(arg)) {
            result.lines.push_back(
                std::string(L("invalid model name (only A-Z a-z 0-9 . _ : / # - and at most 128 "
                              "characters): ",
                              "geçersiz model adı (yalnız A-Z a-z 0-9 . _ : / # - ve en çok 128 "
                              "karakter): ")) +
                sanitize_output(arg));
            return result;
        }
        if (hooks.set_model)
            hooks.set_model(arg);
        result.lines.push_back("model: " + arg +
                               L(" (this session only)", " (yalnız bu oturum)"));
        return result;
    }
    if (cmd == "/provider") {
        if (arg.empty()) {
            const std::string provider = hooks.get_provider ? hooks.get_provider() : std::string();
            result.lines.push_back(std::string(L("active provider: ", "etkin sağlayıcı: ")) +
                                   (provider.empty() ? std::string("-") : sanitize_output(provider)));
            return result;
        }
        if (!slash_model_name_valid(arg)) {
            result.lines.push_back(
                std::string(L("invalid provider name (only A-Z a-z 0-9 . _ : / # - and at most 128 "
                              "characters): ",
                              "geçersiz sağlayıcı adı (yalnız A-Z a-z 0-9 . _ : / # - ve en çok 128 "
                              "karakter): ")) +
                sanitize_output(arg));
            return result;
        }
        if (!hooks.set_provider) {
            result.lines.push_back(L("changing the provider is not supported in this interface",
                                     "sağlayıcı değiştirme bu arayüzde desteklenmiyor"));
            return result;
        }
        std::string perr;
        if (!hooks.set_provider(arg, perr)) {
            result.lines.push_back(perr.empty()
                                       ? L("provider could not be changed", "sağlayıcı değiştirilemedi")
                                       : sanitize_output(perr));
            return result;
        }
        result.action = SlashAction::ChangeProvider;
        result.lines.push_back(std::string(L("provider: ", "sağlayıcı: ")) + arg +
                               (hooks.get_model ? " · model: " + sanitize_output(hooks.get_model())
                                                : std::string()));
        return result;
    }
    if (cmd == "/effort") {
        if (arg.empty()) {
            const std::string cur = hooks.get_effort ? hooks.get_effort() : std::string();
            std::string line = std::string(L("reasoning effort: ", "düşünme seviyesi: ")) +
                               (cur.empty() ? std::string(L("default", "varsayılan"))
                                            : sanitize_output(cur));
            line += L(" · options: default", " · seçenekler: varsayılan");
            if (hooks.effort_options) {
                const std::vector<std::string> opts = hooks.effort_options();
                for (size_t i = 0; i < opts.size(); ++i)
                    line += " · " + sanitize_output(opts[i]);
            } else {
                line += L(" (no model list in this interface)", " (model listesi bu arayüzde yok)");
            }
            result.lines.push_back(line);
            return result;
        }
        if (!hooks.set_effort) {
            result.lines.push_back(L("reasoning effort is not supported in this interface",
                                     "düşünme seviyesi bu arayüzde desteklenmiyor"));
            return result;
        }
        std::string canon;
        std::string eerr;
        if (!hooks.set_effort(arg, canon, eerr)) {
            result.lines.push_back(std::string(L("reasoning effort could not be changed: ",
                                                 "düşünme seviyesi değiştirilemedi: ")) +
                                   sanitize_output(eerr.empty() ? std::string(L("unknown level", "bilinmeyen seviye"))
                                                                : eerr));
            return result;
        }
        result.lines.push_back(std::string(L("reasoning effort: ", "düşünme seviyesi: ")) +
                               (canon.empty() ? std::string(L("default", "varsayılan"))
                                              : sanitize_output(canon)) +
                               L(" (this session only)", " (yalnız bu oturum)"));
        return result;
    }
    if (cmd == "/memory" || cmd == "/hafıza") {
        if (!hooks.memory) {
            result.lines.push_back(L("no memory information", "hafıza bilgisi yok"));
            return result;
        }
        memory_view_lines(result.lines, "MEMORY.md", hooks.memory("memory"), hooks.api_key);
        memory_view_lines(result.lines, "USER.md", hooks.memory("user"), hooks.api_key);
        return result;
    }
    if (cmd == "/yolo") {
        const ApprovalMode cur = hooks.get_mode ? hooks.get_mode() : ApprovalMode::Normal;
        const std::string mode_line =
            (cur == ApprovalMode::Yolo)
                ? L("mode: YOLO — commands run without approval", "mod: YOLO — komutlar onaysız çalışır")
                : L("mode: normal — dangerous commands ask for approval",
                    "mod: normal — tehlikeli komutlar onay ister");
        if (arg.empty()) {
            const ApprovalMode next =
                (cur == ApprovalMode::Yolo) ? ApprovalMode::Normal : ApprovalMode::Yolo;
            if (hooks.set_mode)
                hooks.set_mode(next);
            result.action = SlashAction::ToggleYolo;
            result.lines.push_back(next == ApprovalMode::Yolo
                                       ? L("mode: YOLO — commands run without approval",
                                           "mod: YOLO — komutlar onaysız çalışır")
                                       : L("mode: normal — dangerous commands ask for approval",
                                           "mod: normal — tehlikeli komutlar onay ister"));
            return result;
        }
        const std::string low = lower_ascii(arg);
        if (low == "status" || low == "durum") {
            result.lines.push_back(mode_line);
            return result;
        }
        ApprovalMode want = cur;
        bool known = true;
        if (low == "on" || low == "aç" || low == "ac" || low == "1" || low == "açık" ||
            low == "acik" || low == "true" || low == "evet") {
            want = ApprovalMode::Yolo;
        } else if (low == "off" || low == "kapat" || low == "0" || low == "normal" ||
                   low == "kapalı" || low == "kapali" || low == "false" || low == "hayır" ||
                   low == "hayir") {
            want = ApprovalMode::Normal;
        } else {
            known = false;
        }
        if (!known) {
            // r19-O01: tanınmayan argüman modu DEĞİŞTİRMEZ (fail-closed).
            result.lines.push_back(
                std::string(L("invalid /yolo argument (expected on|off|status): ",
                              "geçersiz /yolo argümanı (on|off|status bekleniyor): ")) +
                sanitize_output(arg) + L(" — mode unchanged", " — mod değişmedi"));
            return result;
        }
        if (want != cur && hooks.set_mode)
            hooks.set_mode(want);
        result.action = SlashAction::ToggleYolo;
        result.lines.push_back(want == ApprovalMode::Yolo
                                   ? L("mode: YOLO — commands run without approval",
                                       "mod: YOLO — komutlar onaysız çalışır")
                                   : L("mode: normal — dangerous commands ask for approval",
                                       "mod: normal — tehlikeli komutlar onay ister"));
        return result;
    }
    if (cmd == "/cwd") {
        if (arg.empty()) {
            const std::string cwd = hooks.get_cwd ? hooks.get_cwd() : std::string();
            result.lines.push_back(std::string(L("tools' working folder: ",
                                                 "araçların çalışma klasörü: ")) +
                                   (cwd.empty() ? std::string("-") : sanitize_output(cwd)));
            return result;
        }
        if (!resolve_cwd_argument(arg, hooks, result.cwd_abs, result.cwd_utf8, result.lines))
            return result;
        result.action = SlashAction::ChangeCwd;
        return result;
    }
    if (cmd == "/resume" || cmd == "/devam") {
        const size_t kResumeListMax = 20;
        if (hooks.resume_block_reason) {
            const std::string reason = hooks.resume_block_reason();
            if (!reason.empty()) {
                result.lines.push_back(sanitize_output(reason));
                return result;
            }
        }
        if (!hooks.list_sessions || !hooks.resume_session) {
            result.lines.push_back(L("resuming a session is not supported in this interface",
                                     "oturum sürdürme bu arayüzde desteklenmiyor"));
            return result;
        }
        std::vector<SlashSessionInfo> sessions;
        std::string lerr;
        if (!hooks.list_sessions(sessions, lerr)) {
            result.lines.push_back(
                std::string(L("saved sessions could not be listed: ",
                              "kayıtlı oturumlar listelenemedi: ")) +
                sanitize_output(lerr.empty()
                                    ? std::string(L("unknown error", "bilinmeyen hata"))
                                    : lerr));
            return result;
        }
        if (sessions.size() > kResumeListMax)
            sessions.resize(kResumeListMax);
        if (arg.empty()) {
            if (sessions.empty()) {
                result.lines.push_back(L("no saved sessions", "kayıtlı oturum yok"));
                return result;
            }
            result.lines.push_back(
                L("saved sessions (newest first):", "kayıtlı oturumlar (en yeni önce):"));
            for (size_t i = 0; i < sessions.size(); ++i) {
                result.lines.push_back(
                    "  " + std::to_string((unsigned long long)(i + 1)) + ". " +
                    sanitize_output(sessions[i].title) + " — " +
                    slash_format_unix_date(sessions[i].modified_unix) + " · " +
                    sanitize_output(sessions[i].id));
            }
            result.lines.push_back(
                L("resume one with: /resume <n> or /resume <id>",
                  "birini sürdürmek için: /devam <n> veya /devam <kimlik>"));
            return result;
        }
        std::string id;
        size_t num = 0;
        if (slash_parse_small_number(arg, num)) {
            if (num == 0 || num > sessions.size()) {
                result.lines.push_back(
                    std::string(L("no session with that number: ",
                                  "bu numaraya sahip oturum yok: ")) +
                    sanitize_output(arg));
                return result;
            }
            id = sessions[num - 1].id;
        } else {
            id = arg;
        }
        std::string rerr;
        // Hook basarisizsa mevcut oturum AYNEN kalir (swap hook icinde, yalniz basarida).
        if (!hooks.resume_session(id, rerr)) {
            result.lines.push_back(
                std::string(L("session could not be opened: ", "oturum açılamadı: ")) +
                sanitize_output(rerr.empty()
                                    ? std::string(L("unknown error", "bilinmeyen hata"))
                                    : rerr) +
                L(" — current session unchanged", " — mevcut oturum değişmedi"));
            return result;
        }
        result.action = SlashAction::ResumeSession;
        result.resume_id = id;
        result.lines.push_back(std::string(L("session resumed: ", "oturum sürdürülüyor: ")) +
                               sanitize_output(id));
        return result;
    }
    if (cmd == "/test") {
        SlashPingResult p;
        if (hooks.ping)
            p = hooks.ping();
        else
            p.detail = L("no transport defined", "taşıma tanımlı değil");
        const std::string detail =
            redact_secrets(sanitize_output(p.detail), hooks.api_key);
        result.lines.push_back(std::string(p.ok ? L("connection ok", "bağlantı tamam")
                                                : L("connection failed", "bağlantı başarısız")) +
                               " · " + std::to_string(p.ms) + " ms · " +
                               (detail.empty() ? std::string("-") : detail));
        return result;
    }
    if (cmd == "/çıkış" || cmd == "/exit") {
        result.action = SlashAction::ExitChat;
        return result;
    }

    result.lines.push_back(std::string(L("Unknown command: ", "Bilinmeyen komut: ")) +
                           sanitize_output(cmd) + " — /help");
    return result;
}

SlashPingResult run_slash_ping(const std::string &model, const ChatTransport &transport,
                               volatile long *cancel_flag, unsigned long (*now_ms)()) {
    SlashPingResult result;
    const unsigned long started = (now_ms != 0) ? now_ms() : 0;

    // Araçsız, akışsız, kısa tek istek.
    std::string request;
    {
        cJSON *root = cJSON_CreateObject();
        if (root != 0) {
            cJSON_AddStringToObject(root, "model", model.c_str());
            cJSON *msgs = cJSON_AddArrayToObject(root, "messages");
            if (msgs != 0) {
                cJSON *m = cJSON_CreateObject();
                if (m != 0) {
                    cJSON_AddStringToObject(m, "role", "user");
                    cJSON_AddStringToObject(m, "content", "ping");
                    cJSON_AddItemToArray(msgs, m);
                }
            }
            cJSON_AddNumberToObject(root, "max_tokens", 16);
            cJSON_AddBoolToObject(root, "stream", 0);
            char *printed = cJSON_PrintUnformatted(root);
            if (printed != 0) {
                request.assign(printed);
                cJSON_free(printed);
            }
            cJSON_Delete(root);
        }
    }

    std::string body;
    bool overflow = false;
    const BodySink sink = [&body, &overflow](const char *data, size_t len) -> bool {
        if (len == 0)
            return true;
        if (body.size() + len > kPingBodyLimit) {
            overflow = true;
            return false;  // akış kesilir: asırı büyük yanıt işlenmez
        }
        body.append(data, len);
        return true;
    };

    const TransportResult tr =
        transport ? transport(request, sink, cancel_flag) : TransportResult();
    const unsigned long finished = (now_ms != 0) ? now_ms() : 0;
    result.ms = (finished >= started) ? (finished - started) : 0;

    if (tr.cancelled) {
        result.ok = false;
        result.detail = L("cancelled", "iptal edildi");
        return result;
    }
    if (!tr.ok) {
        std::string detail = tr.error;
        if (detail.empty()) {
            detail = (tr.status != 0)
                         ? (std::string(L("network error (HTTP ", "ağ hatası (HTTP ")) +
                            std::to_string(tr.status) + ")")
                         : std::string(L("network error", "ağ hatası"));
        }
        if (overflow)
            detail += L(" (response size limit exceeded)", " (yanıt boyut sınırı aşıldı)");
        if (!tr.error_body.empty()) {
            const std::string brief = trim(sanitize_output(brief_error(tr.error_body, 160)));
            if (!brief.empty()) {
                detail += ". ";
                detail += brief;
            }
        }
        result.detail = detail;
        return result;
    }
    if (overflow) {
        result.detail = L("response size limit exceeded", "yanıt boyut sınırı aşıldı");
        return result;
    }

    std::string content;
    std::string perr;
    if (!parse_chat_response(body, content, perr)) {
        result.detail = std::string(L("could not parse response: ", "yanıt ayrıştırılamadı: ")) + perr;
        return result;
    }
    result.ok = true;
    result.detail = utf8_truncate(trim(sanitize_output(content)), kPingDetailBytes);
    if (result.detail.empty())
        result.detail = L("(empty response)", "(boş yanıt)");
    return result;
}

}  // namespace rasat
