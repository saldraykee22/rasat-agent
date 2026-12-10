#include "app/app_common.h"

#include "app/skills_bundle.h"

#include <windows.h>

#include <ctime>
#include <memory>
#include <utility>
#include <vector>

#include "cJSON.h"
#include "core/chat.h"
#include "core/chat_transport.h"
#include "platform/os_lang.h"
#include "core/json_guard.h"
#include "core/prompt_builder.h"
#include "core/provider.h"
#include "core/redact.h"
#include "core/session_log.h"
#include "core/i18n.h"
#include "core/text.h"
#include "core/wire.h"
#include "core/yaml_min.h"
#include "platform/fs_win32.h"
#include "platform/session_file.h"
#include "platform/winenv.h"
#include "tools/memory_tool.h"
#include "tools/skills_tools.h"

namespace rasat {

// Surum TEK yerde tanimlanir; kullanici ajani da bu dizgeden turer.
// src/rasat.rc (VERSIONINFO) ayni surumu 0.1.0.0 olarak tasir: ikisi birlikte
// guncellenir (tests/test_version.sh ikisinin tutarliligini denetler).
namespace {
const char kAppVersion[] = "0.1.0-beta";
} // namespace

const char *app_version() { return kAppVersion; }
std::string app_user_agent() { return std::string("rasat/") + kAppVersion; }

std::string join_path(const std::string &dir, const char *name) {
    if (dir.empty())
        return std::string(name);
    char last = dir[dir.size() - 1];
    if (last == '\\' || last == '/')
        return dir + name;
    return dir + "\\" + name;
}

Target resolve_target() { return resolve_target(ConfigOverrides()); }

Target resolve_target(const ConfigOverrides &overrides) {
    Target t;
    // v0.1: ev klasoru TEK yerden cozulur: --home > RASAT_HOME > exe yani.
    // memories/, sessions/, models_cache.json, skills/ ve .env/config.yaml/SOUL.md
    // hepsi bu evdedir; dagilmis exe_dir() hesaplari kaldirildi.
    std::string home_err;
    std::string home;
    if (!fs_resolve_home(overrides.home, home, home_err)) {
        // Fail-closed: CWD'ye dusup guvenilmeyen dizinden .env/ca.pem okunmaz.
        t.ok = false;
        t.err = home_err.empty() ? std::string("ev klasoru belirlenemedi") : home_err;
        return t;
    }
    // Komut satirinda acikca verilen saglayici taninmiyorsa varsayilana DUSULMEZ:
    // yazim hatasi sessizce baska bir uca istek atmasin (r27 gozlemi).
    if (!trim(overrides.provider).empty() && find_provider(trim(overrides.provider)) == 0) {
        t.ok = false;
        t.err = std::string(L("unknown provider: ", "bilinmeyen saglayici: ")) +
                sanitize_output(trim(overrides.provider)) +
                L(" (valid ids: see README, e.g. opencode-go, openrouter, deepseek)",
                  " (gecerli kimlikler README'de; orn. opencode-go, openrouter, deepseek)");
        return t;
    }
    t.cfg = resolve_config(home, overrides);

    std::string base_err;
    const ProviderInfo *prov = find_provider(t.cfg.provider);
    const bool plain_ok = prov != 0 && (prov->id == "lmstudio" || prov->id == "ollama");
    if (!parse_base_url_for_provider(t.cfg.base_url, plain_ok, t.base, base_err)) {
        t.ok = false;
        t.err = base_err;
        return t;
    }
    std::string ca = join_path(home, "ca.pem");
    // R12 (TAHMIN bulgusu): ca.pem bir dosya symlink'i ise veya home ile ca.pem
    // arasindaki bir bilesen junction/reparse point ise yuklenmez (fail-closed):
    // aksi halde TLS kok sertifikasi dis bir dosyadan beslenebilirdi.
    if (path_exists(ca)) {
        std::string ca_reason;
        if (home_path_free_of_reparse(home, ca, ca_reason))
            t.ca_path = ca;
        else
            t.cfg.notes.push_back("ca.pem yuklenmedi: " + ca_reason);
    }

    t.home = home;
    t.ok = true;
    return t;
}

Lang detect_and_apply_language(const std::string &home, const std::string &cli_value,
                               std::string *warning_out) {
    if (warning_out != 0)
        warning_out->clear();
    const Lang os_lang = os_ui_lang();
    // resolve_config ortam/.env/config.yaml zincirini ilk gecerli degerle cozer
    // (gecersizleri atlar, ilk gecersiz kaynagi saklar).
    const Config cfg = resolve_config(home);
    std::string invalid_label;
    Lang chosen = os_lang;
    Lang cli_lang = os_lang;
    if (parse_lang_value(cli_value, cli_lang)) {
        chosen = cli_lang;
    } else {
        if (!trim(cli_value).empty())
            invalid_label = "--lang";
        Lang cfg_lang = os_lang;
        if (!cfg.language.empty() && parse_lang_value(cfg.language, cfg_lang)) {
            chosen = cfg_lang;
        }
        if (invalid_label.empty())
            invalid_label = cfg.language_invalid_source;
    }
    set_lang(chosen);
    if (warning_out != 0 && !invalid_label.empty()) {
        *warning_out = std::string(L("warning: invalid language value in ", "uyarı: geçersiz dil değeri (")) +
                       invalid_label +
                       L("); using automatic selection", "); otomatik seçim kullanılıyor");
    }
    return chosen;
}

std::string endpoint_path(const BaseUrl &base) { return base.path_prefix + "/chat/completions"; }

std::string current_dir_utf8() {
    for (int attempt = 0; attempt < 4; ++attempt) {
        DWORD need = GetCurrentDirectoryW(0, NULL);
        if (need == 0)
            return std::string();
        std::vector<wchar_t> buf((size_t)need + 1);
        DWORD got = GetCurrentDirectoryW((DWORD)buf.size(), &buf[0]);
        if (got == 0)
            return std::string();
        if (got < buf.size())
            return utf8_from_wide(std::wstring(&buf[0], (size_t)got));
        // Arada uzadi: daha buyuk tamponla tekrar dene.
    }
    return std::string();
}

namespace {

std::string json_string_field(const cJSON *root, const char *key) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsString(item) && item->valuestring != NULL)
        return std::string(item->valuestring);
    return std::string();
}

} // namespace

std::string tool_summary(const std::string &args_json) {
    std::string s;
    bool is_path = false;
    // R7-K02: NUL / gecersiz u-kacisi iceren argumanin ozeti kirpilmis olurdu;
    // onay ekraninda acikca isaretlenir (arac zaten reddeder).
    if (json_has_nul_escape(args_json))
        return L("(invalid argument: NUL or invalid \\u escape)",
                 "(gecersiz arguman: NUL ya da gecersiz u-kacisi)");
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(args_json.c_str(), args_json.size() + 1, &end, 1);
    if (root != NULL) {
        if (cJSON_IsObject(root)) {
            s = json_string_field(root, "command");
            if (s.empty()) {
                s = json_string_field(root, "path");
                is_path = !s.empty();
            }
        }
        cJSON_Delete(root);
    }
    if (s.empty()) {
        s = utf8_truncate(args_json, kAppRawSummaryBytes);
    } else if (is_path) {
        // v0.1: model yol icinde "\\" uretirse ilerleme satiri C:\a\\b\c.md
        // gorunuyordu (dosya dogru yaziliyordu). Yalniz GOSTERIM duzeltilir.
        s = collapse_display_backslashes(s);
    }
    s = sanitize_output(s);
    return utf8_truncate(s, kAppSummaryMaxBytes);
}

bool tool_result_ok(const std::string &result_json, std::string &error_out) {
    error_out.clear();
    bool ok = false;
    std::string err;
    cJSON *root = cJSON_Parse(result_json.c_str());
    if (root != NULL) {
        const cJSON *jok = cJSON_GetObjectItemCaseSensitive(root, "ok");
        ok = cJSON_IsTrue(jok) != 0;
        if (!ok)
            err = json_string_field(root, "error");
        cJSON_Delete(root);
    }
    if (ok)
        return true;
    error_out = utf8_truncate(sanitize_output(err), kAppSummaryMaxBytes);
    if (error_out.empty())
        error_out = utf8_truncate(sanitize_output(result_json), kAppSummaryMaxBytes);
    return false;
}

ConnectionCheck check_connection(const Target &t, bool use_key) {
    ConnectionCheck c;
    const ProviderInfo *provider = find_provider(t.cfg.provider);
    if (provider == 0)
        provider = find_provider("opencode-go");
    if (provider == 0) {
        c.summary = L("provider registry is empty", "sağlayıcı kaydı boş");
        return c;
    }

    const std::string chat_body = build_chat_request(t.cfg.model, "ping");
    WireRequest wr;
    std::string werr;
    build_wire_request(t.cfg, *provider, t.cfg.model, chat_body, random_hex32(), wr, werr);

    std::vector<std::pair<std::string, std::string> > headers;
    headers.push_back(std::make_pair(std::string("Content-Type"), std::string("application/json")));
    for (size_t i = 0; i < wr.headers.size(); ++i) {
        const std::string &name = wr.headers[i].first;
        if (!use_key && (name == "Authorization" || name == "x-api-key"))
            continue;
        if (name == "Content-Type" || name == "Accept")
            continue;
        headers.push_back(wr.headers[i]);
    }
    headers.push_back(std::make_pair(std::string("Connection"), std::string("close")));
    headers.push_back(std::make_pair(std::string("User-Agent"), std::string(app_user_agent())));

    BaseUrl base;
    std::string base_err;
    const bool plain_ok = (provider->id == "lmstudio" || provider->id == "ollama");
    if (!parse_base_url_for_provider(t.cfg.base_url, plain_ok, base, base_err)) {
        c.summary = utf8_truncate(
            sanitize_output(std::string(L("invalid base_url: ", "geçersiz base_url: ")) + base_err),
            kAppSummaryMaxBytes);
        return c;
    }

    // Tanı amaçlı: gövde çevrilemezse (yer tutucu çevirici) sohbet gövdesi
    // aynı yola gönderilir; TLS/HTTP erişimi yine ölçülür.
    const std::string body = wr.body.empty() ? chat_body : wr.body;
    const std::string path = wr.path;
    const bool plain = wr.plain_http;

    std::string captured;
    bool overflow = false;
    const size_t cap = 1024 * 1024;
    const BodySink sink = [&captured, &overflow, cap](const char *d, size_t n) -> bool {
        if (n == 0)
            return true;
        if (captured.size() + n > cap) {
            overflow = true;
            return false;
        }
        captured.append(d, n);
        return true;
    };
    c.net = net_request_stream(base.host, base.port, path, headers, body, t.ca_path,
                               kAppConnectTimeoutMs, kAppIoTimeoutMs, sink, 0, plain);
    if (c.net.ok())
        c.net.body = captured;

    c.reached = c.net.tls.ok && c.net.status != 0;
    c.authorized = use_key && c.net.ok() && c.net.status == 200;

    if (!c.reached) {
        std::string why;
        if (!c.net.dns.ok)
            why = "DNS: " + c.net.dns.detail;
        else if (!c.net.tcp.ok)
            why = "TCP: " + c.net.tcp.detail;
        else if (!c.net.tls.ok)
            why = "TLS: " + c.net.tls.detail;
        else
            why = "HTTP: " + (c.net.error.empty() ? c.net.http.detail : c.net.error);
        c.summary = utf8_truncate(
            sanitize_output(std::string(L("connection failed - ", "baglanti kurulamadi - ")) + why),
            kAppSummaryMaxBytes);
    } else if (c.authorized) {
        c.summary = L("connection and API key work (HTTP 200)",
                      "baglanti ve API anahtari calisiyor (HTTP 200)");
    } else if (use_key) {
        std::string brief = trim(sanitize_output(brief_error(c.net.body, 160)));
        c.summary = utf8_truncate(std::string(L("TLS works; server returned HTTP ",
                                                "TLS calisiyor; sunucu HTTP ")) +
                                      std::to_string(c.net.status) +
                                      L("", " dondu") +
                                      (brief.empty() ? std::string() : ": " + brief),
                                  kAppSummaryMaxBytes);
    } else {
        c.summary = std::string(L("TLS and HTTP work (HTTP ", "TLS ve HTTP calisiyor (HTTP ")) +
                        std::to_string(c.net.status) + ")";
    }
    return c;
}

ModelListOutcome fetch_provider_models(const Target &t, bool refresh) {
    ModelListOutcome outcome;
    const ProviderInfo *provider = find_provider(t.cfg.provider);
    if (provider == 0)
        provider = find_provider("opencode-go");
    if (provider == 0) {
        outcome.source = "statik";
        outcome.error = L("provider registry is empty", "sağlayıcı kaydı boş");
        return outcome;
    }

    BaseUrl base;
    std::string base_err;
    const bool plain_ok = (provider->id == "lmstudio" || provider->id == "ollama");
    if (!parse_base_url_for_provider(t.cfg.base_url, plain_ok, base, base_err)) {
        outcome.source = "statik";
        outcome.error =
            std::string(L("invalid base_url: ", "geçersiz base_url: ")) + sanitize_output(base_err);
        outcome.models = provider->models;
        return outcome;
    }

    const bool anthropic_listing = (resolve_wire(*provider, provider->default_model) ==
                                    WireApi::AnthropicMessages);
    const std::string path = models_endpoint_path(base, anthropic_listing);
    const Config cfg = t.cfg;
    const std::string ca = t.ca_path;
    const std::string agent = app_user_agent();

    const ModelsFetcher fetcher = [cfg, ca, base, plain_ok, path, agent](
                                      std::vector<std::string> &models, std::string &err) -> bool {
        std::vector<std::pair<std::string, std::string> > headers;
        headers.push_back(std::make_pair(std::string("Accept"), std::string("application/json")));
        headers.push_back(std::make_pair(std::string("Connection"), std::string("close")));
        headers.push_back(std::make_pair(std::string("User-Agent"), agent));
        const ProviderInfo *p = find_provider(cfg.provider);
        const AuthStyle auth = (p != 0) ? p->auth : AuthStyle::Bearer;
        if (auth == AuthStyle::XApiKey && !cfg.api_key.empty()) {
            headers.push_back(std::make_pair(std::string("x-api-key"), cfg.api_key));
            headers.push_back(
                std::make_pair(std::string("anthropic-version"), std::string("2023-06-01")));
        } else if (auth == AuthStyle::Bearer && !cfg.api_key.empty()) {
            headers.push_back(
                std::make_pair(std::string("Authorization"), "Bearer " + cfg.api_key));
        }
        (void)plain_ok;
        NetResult res = net_get(base.host, base.port, path, headers, ca, kAppConnectTimeoutMs,
                                kAppIoTimeoutMs, base.plain);
        if (res.status < 200 || res.status >= 300) {
            const std::string brief = trim(sanitize_output(brief_error(res.body, 160)));
            err = (res.status != 0) ? ("HTTP " + std::to_string(res.status) +
                                       (brief.empty() ? std::string() : ": " + brief))
                                    : (res.error.empty()
                                           ? std::string(L("network error", "ağ hatası"))
                                           : sanitize_output(res.error));
            return false;
        }
        if (!res.ok()) {
            err = res.error.empty()
                      ? std::string(L("model list could not be read", "model listesi okunamadı"))
                      : sanitize_output(res.error);
            return false;
        }
        std::string perr;
        if (!parse_models_payload(res.body, models, perr)) {
            err = perr;
            return false;
        }
        return true;
    };

    outcome = resolve_model_list(t.home, *provider, refresh,
                                 (long long)std::time(0), fetcher);
    if (!outcome.error.empty())
        outcome.error = utf8_truncate(sanitize_output(outcome.error), kAppSummaryMaxBytes);
    return outcome;
}
// ------------------------------------------------------------ v0.0.4 oturum kurulumu

namespace {

// UTC saniye (ondalikli), GetSystemTimeAsFileTime: saat dilimi ve CRT'den bagimsiz.
double utc_now_seconds() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    const unsigned long long k1601to1970 = 116444736000000000ULL; // 100 ns
    if (u.QuadPart < k1601to1970)
        return 0.0;
    return (double)(u.QuadPart - k1601to1970) / 10000000.0;
}

} // namespace

void setup_agent_common(const Target &t, const std::string &cwd_utf8, AgentConfig &cfg,
                        std::vector<std::string> &notes) {
    // v0.1: exe yanindaki hazir becerileri RASAT_HOME\skills'e senkronla (manifest
    // tabanli; kullanici degistirdigi becerinin uzerine yazilmaz).
    const SkillsBundleResult bundle = skills_bundle_sync(t.home, false);
    for (size_t i = 0; i < bundle.notes.size(); ++i)
        notes.push_back(bundle.notes[i]);
    memory_tool_set_home(t.home);
    memory_tool_init_session(t.cfg.memory_char_limit, t.cfg.user_char_limit,
                             t.cfg.memory_enabled, t.cfg.user_profile_enabled, &notes);
    skills_set_home(t.home);

    const SoulLoadResult soul = load_soul_md(t.home, t.cfg.context_file_max_chars);
    for (size_t i = 0; i < soul.notes.size(); ++i)
        notes.push_back(soul.notes[i]);

    PromptParts pp;
    pp.soul = soul.loaded ? soul.content : std::string();
    pp.tool_guidance = default_tool_guidance();
    pp.windows_info = "Windows (cmd.exe)";
    pp.cwd = cwd_utf8;
    pp.skills_index = skills_prompt_index(4096);
    pp.memory_text = memory_tool_system_prompt_block();
    cfg.system_prompt = build_system_prompt(pp);
    // v0.1: Config'ten gelen dusunme seviyesi (dogrulama config/GUI katmaninda;
    // "" = saglayici varsayilani, istekte alan yazilmaz).
    cfg.reasoning_effort = t.cfg.reasoning_effort;

    cfg.sleep_ms = [](unsigned ms) { Sleep(ms); };
}

void bind_session_writer(const Target &t, const std::shared_ptr<SessionWriteState> &w, AgentUi &ui) {
    // r10-K05 / r11-O02: diske yazılan her satır gizli değerlerden arındırılır.
    // RAM'deki (modele giden) geçmiş değişmez; yalnız bu kopya yapısal olarak
    // filtrelenir (mesaj JSON'u + iç içe araç sonucu JSON'u).
    const std::string api_key = t.cfg.api_key;
    ui.on_history = [w, api_key](const std::string &message_json) {
        if (w->failed)
            return;
        std::string line;
        std::string e;
        const std::string safe = redact_message_json(message_json, api_key);
        if (!encode_msg_line(safe, w->seq + 1, utc_now_seconds(), new_message_uid(), line, e))
            return; // kodlanamayan mesaj kaydedilmez; oturum surer
        if (!w->file.append_line(line, e)) {
            w->failed = true; // disk dolu / USB cekildi / sinir: sessizce kayit durur
            return;
        }
        ++w->seq;
    };
}

void setup_agent_session(const Target &t, const std::string &cwd_utf8, AgentConfig &cfg,
                         AgentUi &ui, std::vector<std::string> &notes) {
    setup_agent_session(t, cwd_utf8, cfg, ui, notes, 0);
}

void setup_agent_session(const Target &t, const std::string &cwd_utf8, AgentConfig &cfg,
                         AgentUi &ui, std::vector<std::string> &notes,
                         std::string *session_id_out) {
    setup_agent_common(t, cwd_utf8, cfg, notes);
    if (session_id_out != 0)
        session_id_out->clear();

    const std::string id = new_session_id();
    std::shared_ptr<SessionWriteState> w(new SessionWriteState());
    const std::string path =
        join_path(join_path(t.home, "sessions"), (id + ".jsonl").c_str());
    std::string err;
    if (t.home.empty() || !w->file.open(t.home, path, err, &notes)) {
        notes.push_back(std::string(L("session log could not be opened: ",
                                      "oturum kaydı açılamadı: ")) +
                        sanitize_output(err));
        ui.on_history = std::function<void(const std::string &)>();
        return;
    }
    bind_session_writer(t, w, ui);
    if (session_id_out != 0)
        *session_id_out = id;
}

} // namespace rasat
