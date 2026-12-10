// rasat.exe - Windows XP / 2000 icin tek dosya AI ajan istemcisi (v0.1.1-beta).
//   rasat.exe --test net              katmanli ag teshisi (DNS/TCP/TLS/HTTP)
//   rasat.exe ask "<soru>"            OpenAI uyumlu /chat/completions
//   rasat.exe chat [--yolo]           etkilesimli sohbet (REPL)
//   rasat.exe run [--yolo] "<gorev>"  tek gorev; tur bitince cikar

#include <windows.h>

#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "cJSON.h"
#include "app/app_common.h"
#include "app/session_archive.h"
#include "app/skills_bundle.h"
#include "app/slash.h"
#include "core/agent_loop.h"
#include "gui/gui.h"
#include "core/chat.h"
#include "core/chat_transport.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/http.h"
#include "core/provider.h"
#include "core/reasoning.h"
#include "core/stream_accum.h"
#include "core/text.h"
#include "platform/console.h"
#include "platform/ctrlc.h"
#include "platform/fs_win32.h"
#include "platform/net_tls.h"
#include "platform/winenv.h"
#include "tools/memory_tool.h"

namespace {

const char *kVersion = rasat::app_version();
const std::string kUserAgent = rasat::app_user_agent();
const unsigned long kConnectTimeoutMs = rasat::kAppConnectTimeoutMs;
const unsigned long kIoTimeoutMs = rasat::kAppIoTimeoutMs;
const size_t kSummaryMaxBytes = rasat::kAppSummaryMaxBytes;
// Onay ekraninda tam metin bu genislikte satirlara bolunur (terminal tasmasin).
const size_t kApprovalWrapBytes = 160;

using rasat::Target;
using rasat::resolve_target;
using rasat::join_path;
using rasat::endpoint_path;
using rasat::current_dir_utf8;
using rasat::tool_summary;

// RASAT_BUILD_EPOCH (tools/build.sh) UNIX saniyesi: surum ciktisinda derleme gunu.
// Tarih gercek saatten degil, derlemeye gomulen sabitten turetilir; boylece ayni
// kaynak + ayni EPOCH ayni ikiliyi verir (yeniden uretilebilir surum paketi).
std::string build_date_utc() {
#ifndef RASAT_BUILD_EPOCH
#define RASAT_BUILD_EPOCH 0
#endif
    const long long day = (long long)RASAT_BUILD_EPOCH / 86400LL;
    const long long z = day + 719468; // gun 0 = 1970-01-01
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned long long doe = (unsigned long long)(z - era * 146097);
    const unsigned long long yoe =
        (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = (long long)yoe + era * 400LL;
    const unsigned long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned long long mp = (5 * doy + 2) / 153;
    const unsigned long long d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned long long m = (mp < 10 ? mp + 3 : mp - 9);
    if (m <= 2)
        ++y;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04lld-%02llu-%02llu", y, m, d);
    return std::string(buf);
}

void out(const std::string &s) { rasat::console_write(s); }

void outln(const std::string &s) { rasat::console_write(s + "\n"); }

// ModelListOutcome.source ic degerleri ("onbellek"/"canli"/"statik") gosterimde
// secili dile cevrilir (ic degerler testlerce sabitlenmistir, degistirilmez).
std::string localized_model_source(const std::string &src) {
    if (rasat::current_lang() != rasat::Lang::En)
        return src;
    if (src == "onbellek")
        return "cache";
    if (src == "canli")
        return "live";
    if (src == "statik")
        return "static";
    return src;
}

void print_stage(const char *name, const rasat::StageResult &st) {
    char head[64];
    if (st.skipped)
        std::snprintf(head, sizeof head, "[SKIP] %-4s", name);
    else
        std::snprintf(head, sizeof head, "[%s] %-4s", st.ok ? "OK" : "FAIL", name);
    std::string line = head;
    if (!st.detail.empty())
        line += " " + rasat::sanitize_output(st.detail); // sunucu kaynakli olabilir
    if (!st.skipped) {
        char ms[32];
        if (st.ms < 10.0)
            std::snprintf(ms, sizeof ms, " (%.1f ms)", st.ms);
        else
            std::snprintf(ms, sizeof ms, " (%.0f ms)", st.ms);
        line += ms;
    }
    outln(line);
}

int cmd_test_net() {
    Target t = resolve_target();
    if (!t.ok) {
        outln(std::string(rasat::L("configuration error: ", "ayar hatasi: ")) +
              rasat::sanitize_output(t.err));
        return 2;
    }

    outln(std::string("rasat ") + kVersion +
          rasat::L(" - layered network test (", " - katmanli ag testi (") +
          rasat::sanitize_output(t.cfg.base_url) + ")");

    std::vector<std::pair<std::string, std::string> > headers;
    headers.push_back(std::make_pair(std::string("Content-Type"), std::string("application/json")));
    headers.push_back(std::make_pair(std::string("x-opencode-session"), rasat::random_hex32()));
    headers.push_back(std::make_pair(std::string("Connection"), std::string("close")));
    headers.push_back(std::make_pair(std::string("User-Agent"), std::string(kUserAgent)));

    // --test net API anahtarini KULLANMAZ; 401 yaniti TLS'in calistiginin kanitidir.
    std::string body = rasat::build_chat_request(t.cfg.model, "ping");

    rasat::NetResult res = rasat::https_request(t.base.host, t.base.port, endpoint_path(t.base),
                                                headers, body, t.ca_path, kConnectTimeoutMs,
                                                kIoTimeoutMs);

    print_stage("DNS", res.dns);
    print_stage("TCP", res.tcp);
    print_stage("TLS", res.tls);
    print_stage("HTTP", res.http);

    if (res.status != 0)
        outln(std::string(rasat::L("HTTP status code: ", "HTTP durum kodu: ")) +
              std::to_string(res.status));
    else
        outln(rasat::L("HTTP status code: none", "HTTP durum kodu: yok"));

    if (res.status != 0) {
        std::string brief = rasat::sanitize_output(rasat::brief_error(res.body, 200));
        brief = rasat::trim(brief);
        if (!brief.empty())
            outln(std::string(rasat::L("response: ", "yanit: ")) + brief);
    } else if (!res.error.empty()) {
        outln(std::string(rasat::L("error: ", "hata: ")) + rasat::sanitize_output(res.error));
    }

    if (!res.ok()) {
        if (res.status != 0 && res.tls.ok && res.http.ok)
            outln(rasat::L("RESULT: TLS works, HTTP response received (a keyless 401 is expected).",
                           "SONUC: TLS calisiyor, HTTP yaniti alindi (anahtarsiz 401 beklenir)."));
        else if (res.status != 0)
            outln(rasat::L("RESULT: FAILED - an HTTP status line arrived but the response is "
                           "missing/broken.",
                           "SONUC: basarisiz - HTTP durum satiri geldi ama yanit eksik/bozuk."));
        else
            outln(rasat::L("RESULT: FAILED - no TLS/HTTP response was received.",
                           "SONUC: basarisiz - TLS/HTTP yaniti alinamadi."));
        return res.ok() ? 0 : 1;
    }
    outln(rasat::L("RESULT: TLS and HTTP work.", "SONUC: TLS ve HTTP calisiyor."));
    return 0;
}

int cmd_models(const std::string &provider, bool refresh, const std::string &home) {
    rasat::ConfigOverrides ov;
    ov.provider = provider;
    ov.home = home;
    Target t = resolve_target(ov);
    if (!t.ok) {
        outln(std::string(rasat::L("configuration error: ", "ayar hatasi: ")) +
              rasat::sanitize_output(t.err));
        return 2;
    }
    const rasat::ProviderInfo *prov = rasat::find_provider(t.cfg.provider);
    if (prov == 0) {
        outln(rasat::L("provider registry entry not found", "saglayici kaydi bulunamadi"));
        return 2;
    }
    const rasat::ModelListOutcome ml = rasat::fetch_provider_models(t, refresh);
    outln(std::string(rasat::L("provider: ", "saglayici: ")) + prov->id + " (" + prov->display + ")");
    outln("base URL: " + rasat::sanitize_output(t.cfg.base_url));
    outln(std::string(rasat::L("model list: ", "model listesi: ")) +
          std::to_string((unsigned long long)ml.models.size()) +
          rasat::L(" · source: ", " · kaynak: ") + localized_model_source(ml.source));
    if (!ml.error.empty())
        outln("! " + ml.error);
    for (size_t i = 0; i < ml.models.size(); ++i)
        outln("  " + ml.models[i]);
    return ml.models.empty() ? 1 : 0;
}

int cmd_ask(const std::string &question, const rasat::ConfigOverrides &ov) {
    Target t = resolve_target(ov);
    if (!t.ok) {
        outln(std::string(rasat::L("configuration error: ", "ayar hatasi: ")) +
              rasat::sanitize_output(t.err));
        return 2;
    }
    const rasat::ProviderInfo *prov = rasat::find_provider(t.cfg.provider);
    if (prov == 0) {
        outln(rasat::L("provider registry entry not found", "saglayici kaydi bulunamadi"));
        return 2;
    }
    if (prov->auth != rasat::AuthStyle::None && t.cfg.api_key.empty()) {
        outln(std::string(rasat::L("no API key: set the ", "API anahtari yok: ")) + prov->key_env +
              rasat::L(" environment variable, or add a ", " ortam degiskeni veya ") +
              join_path(t.home, ".env") +
              rasat::L(" line with ", " icindeki ") + prov->key_env +
              rasat::L("=... .", "=... satiri gerekli."));
        return 2;
    }
    if (question.empty()) {
        outln(rasat::L("question is empty — example: rasat.exe ask \"Which Windows version is on "
                        "this machine?\"",
                        "soru boş — örnek: rasat.exe ask \"Bu makinede hangi Windows sürümü var?\""));
        return 2;
    }

    // Akışlı istek: sağlayıcı kablosu (Chat/Messages/Responses) taşımada seçilir,
    // yanıt StreamAccumulator için chat.completions SSE'ye çevrilir.
    std::string body;
    {
        cJSON *root = cJSON_CreateObject();
        if (root == 0) {
            outln(rasat::L("request JSON could not be created", "istek JSON'u olusturulamadi"));
            return 2;
        }
        cJSON_AddStringToObject(root, "model", t.cfg.model.c_str());
        cJSON *msgs = cJSON_AddArrayToObject(root, "messages");
        if (msgs != 0) {
            cJSON *m = cJSON_CreateObject();
            if (m != 0) {
                cJSON_AddStringToObject(m, "role", "user");
                cJSON_AddStringToObject(m, "content", question.c_str());
                cJSON_AddItemToArray(msgs, m);
            }
        }
        cJSON_AddBoolToObject(root, "stream", 1);
        char *printed = cJSON_PrintUnformatted(root);
        if (printed != 0) {
            body.assign(printed);
            cJSON_free(printed);
        }
        cJSON_Delete(root);
    }
    if (body.empty()) {
        outln(rasat::L("request JSON could not be created", "istek JSON'u olusturulamadi"));
        return 2;
    }

    rasat::StreamAccumulator acc;
    rasat::ChatTransport transport = rasat::make_https_provider_transport(t.cfg, t.ca_path);
    const rasat::BodySink sink = [&acc](const char *d, size_t n) -> bool {
        acc.feed(d, n);
        return true;
    };
    InterlockedExchange(&rasat::g_cancel, 0);
    const rasat::TransportResult tr = transport(body, sink, &rasat::g_cancel);
    acc.end();
    if (!tr.ok) {
        std::string msg = tr.error.empty() ? ("HTTP " + std::to_string(tr.status)) : tr.error;
        if (!tr.error_body.empty()) {
            const std::string brief = rasat::trim(rasat::sanitize_output(rasat::brief_error(tr.error_body, 300)));
            if (!brief.empty())
                msg += ": " + brief;
        }
        outln(std::string(rasat::L("error: ", "hata: ")) + rasat::sanitize_output(msg));
        return 1;
    }
    if (acc.rejected()) {
        outln(std::string(rasat::L("response rejected: ", "yanit reddedildi: ")) +
              rasat::sanitize_output(acc.rejection_reason()));
        return 4;
    }
    std::string content = acc.content();
    std::string text = rasat::sanitize_output(content);
    if (text.empty() || text[text.size() - 1] != '\n')
        text += "\n";
    out(text);
    return 0;
}

// ---------------------------------------------------------------- ajan arayuzu

// Sarı uyari satiri (konsolda SetConsoleTextAttribute; yonlendirilmis cikista duz
// metin). XP konsolunda ANSI kacis dizisi calismaz.
void out_yellow(const std::string &s) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO info;
    bool colored = false;
    if (h != INVALID_HANDLE_VALUE && h != NULL && GetConsoleScreenBufferInfo(h, &info)) {
        if (SetConsoleTextAttribute(h, FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY))
            colored = true;
    }
    outln(s);
    if (colored)
        SetConsoleTextAttribute(h, info.wAttributes);
}

// R10-U02: config.yaml / RASAT_APPROVAL_MODE / .env uyarilari (t.cfg.notes)
// acilista bir kez sari uyari olarak basilir.
void print_config_notes(const Target &t) {
    for (size_t i = 0; i < t.cfg.notes.size(); ++i) {
        if (!t.cfg.notes[i].empty())
            out_yellow("! " + rasat::escape_for_display(t.cfg.notes[i]));
    }
}

// Onay metninin TAMAMINI (kayipsiz kacisli) girintili satirlara bolerek basar.
// Bayt atilmaz; yalniz satir sonu eklenir (R10-K02 madde 3).
void print_wrapped_block(const std::string &text, const char *indent) {
    std::string wrapped = rasat::wrap_display_lines(text, kApprovalWrapBytes);
    size_t start = 0;
    for (;;) {
        size_t nl = wrapped.find('\n', start);
        std::string part =
            wrapped.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        outln(std::string(indent) + part);
        if (nl == std::string::npos)
            break;
        start = nl + 1;
    }
}

// Ekran gorunumu: akis metni, arac satirlari, onay sorusu.
//
// Isaretler: konsolda XP'nin varsayilan raster yaziti U+2713/U+2717 icermez
// (CP437/CP1254), bu yuzden konsolda guvenli ASCII "[ok]"/"[hata]" kullanilir;
// yonlendirilmis cikista (boru/dosya, yaziti sinirlamasi yok) "✓"/"✗".
class ChatView {
public:
    ChatView()
        : last_nl_(true), tty_(rasat::console_is_tty()),
          ok_mark_(tty_ ? std::string("[ok]") : std::string("\xE2\x9C\x93")),
          err_mark_(tty_ ? std::string(rasat::L("[error]", "[hata]"))
                         : std::string("\xE2\x9C\x97")) {}

    rasat::AgentUi ui() {
        ChatView *self = this;
        rasat::AgentUi u;
        u.on_text = [self](const std::string &s) { self->on_text(s); };
        u.on_tool_start = [self](const std::string &name, const std::string &args) {
            self->on_tool_start(name, args);
        };
        u.on_tool_end = [self](const std::string &name, const std::string &result) {
            self->on_tool_end(name, result);
        };
        u.ask_approval = [self](const std::string &tool, const std::string &summary,
                                const std::string &reason) {
            return self->ask_approval(tool, summary, reason);
        };
        u.on_notice = [self](const std::string &s) { self->on_notice(s); };
        return u;
    }

    // Asistan metni: akis halinde, satir sonu beklenmez.
    // r6 R6-O1: parca sinirinda bolunen UTF-8/kacis dizisi icin durumlu
    // temizleyici; parcalar birlesik sanitize_output ile ayni sonucu verir.
    void on_text(const std::string &s) { emit_text(san_.feed(s)); }

    // Tur sonu: yarim UTF-8 tamponunu bosalt, satir eksikse tamamla.
    void end_of_turn() {
        emit_text(san_.flush());
        rasat::console_write_flush();
        if (!last_nl_) {
            rasat::console_write("\n");
            last_nl_ = true;
        }
    }

    void on_tool_start(const std::string &name, const std::string &args_json) {
        line("\xC2\xBB " + rasat::sanitize_output(name) + ": " + tool_summary(args_json));
    }

    void on_tool_end(const std::string &name, const std::string &result_json) {
        (void)name;
        std::string e;
        if (rasat::tool_result_ok(result_json, e)) {
            line("  " + ok_mark_);
            return;
        }
        line("  " + err_mark_ + " " + e);
    }

    // Fail-closed: bos satir, EOF ve taninmayan her cevap No.
    // R10-K02: onay ozeti sanitize_output yerine escape_for_display ile gosterilir
    // (ESC/OSC/C1/bidi silinmez, gorunur kacisa cevrilir); tam metin sorudan once
    // basilir, 200 baytta sessiz kirpma yoktur.
    // R11-U01: ozetteki ham '\n' gorunur "\n" olur (escape_for_approval); onay
    // metni tek mantiksal satirdir, ekrana yazilan satir kirilmalari yalniz
    // wrap_display_lines girintisidir.
    rasat::ApprovalAnswer ask_approval(const std::string &tool, const std::string &summary,
                                       const std::string &reason) {
        const std::string tool_disp = rasat::escape_for_approval(tool);
        const std::string sum_disp = rasat::escape_for_approval(summary);
        const std::string rsn_disp = rasat::escape_for_approval(reason);

        std::string head = std::string(rasat::L("  ? approval \xE2\x80\x94 ", "  ? onay \xE2\x80\x94 ")) +
                           tool_disp + ":";
        if (sum_disp.size() > kSummaryMaxBytes)
            head += " " + rasat::display_preview(sum_disp, kSummaryMaxBytes);
        line(head);
        if (!sum_disp.empty())
            print_wrapped_block(sum_disp, "    ");
        if (!rsn_disp.empty()) {
            line(rasat::L("    reason:", "    neden:"));
            print_wrapped_block(rsn_disp, "      ");
        }
        out(rasat::L("  [y]es / [s]ession / [n]o: ", "  [e]vet / [o]turum boyunca / [h]ayır: "));
        last_nl_ = false;
        // Fail-closed: YALNIZ e/o/h onay uretir. e/o/h disindaki giris acik uyariyla
        // yeniden sorulur; bos satir, EOF ve taninmayan cevap hicbir zaman onay
        // sayilmaz (EOF = islem reddedildi). Cok sayida gecersiz girişte de red.
        for (int attempt = 0; attempt < 8; ++attempt) {
            std::string raw;
            bool got = rasat::console_read_line(raw);
            if (!tty_) { // konsol olmayan girdide yankilanma yok: satiri kapat
                rasat::console_write("\n");
            }
            last_nl_ = true;
            if (!got) {
                line(rasat::L("  ! approval cancelled (input closed); action rejected",
                              "  ! onay iptal edildi (giriş kapandı); işlem reddedildi"));
                return rasat::ApprovalAnswer::No;
            }
            // Soru ekrandayken Ctrl+C geldiyse cevap ne olursa olsun reddet (tur zaten iptal).
            if (InterlockedCompareExchange(&rasat::g_cancel, 0, 0) != 0)
                return rasat::ApprovalAnswer::No;
            std::string answer = rasat::trim(raw);
            switch (rasat::parse_approval_input(answer)) {
            case rasat::ApprovalInput::Yes:
                return rasat::ApprovalAnswer::Yes;
            case rasat::ApprovalInput::Session:
                return rasat::ApprovalAnswer::Session;
            case rasat::ApprovalInput::No:
                return rasat::ApprovalAnswer::No;
            case rasat::ApprovalInput::Invalid:
                break;
            }
            line(rasat::L("  ! invalid answer: enter y (yes), s (session) or n (no)",
                          "  ! geçersiz cevap: e (evet), o (oturum boyunca) veya h (hayır) girin"));
            out(rasat::L("  [y]es / [s]ession / [n]o: ", "  [e]vet / [o]turum boyunca / [h]ayır: "));
            last_nl_ = false;
        }
        line(rasat::L("  ! too many invalid answers; action rejected",
                      "  ! çok sayıda geçersiz cevap; işlem reddedildi"));
        return rasat::ApprovalAnswer::No;
    }

    void on_notice(const std::string &s) { line("! " + rasat::sanitize_output(s)); }

private:
    // Kendi yazdigimiz satirlar: akis tamponunu bosaltip satir basina gecer.
    void line(const std::string &s) {
        emit_text(san_.flush());
        rasat::console_write_flush();
        if (!last_nl_)
            rasat::console_write("\n");
        rasat::console_write(s + "\n");
        last_nl_ = true;
    }

    void emit_text(const std::string &t) {
        if (t.empty())
            return;
        rasat::console_write_stream(t);
        last_nl_ = t[t.size() - 1] == '\n';
    }

    rasat::StreamSanitizer san_;
    bool last_nl_;
    bool tty_;
    std::string ok_mark_;
    std::string err_mark_;
};

int prepare_agent_target(Target &t, const rasat::ConfigOverrides &ov) {
    t = resolve_target(ov);
    if (!t.ok) {
        outln(std::string(rasat::L("configuration error: ", "ayar hatasi: ")) +
              rasat::sanitize_output(t.err));
        return 2;
    }
    print_config_notes(t); // R10-U02: config uyarilari acilista bir kez
    const rasat::ProviderInfo *prov = rasat::find_provider(t.cfg.provider);
    if (prov != 0 && prov->auth != rasat::AuthStyle::None && t.cfg.api_key.empty()) {
        outln(std::string(rasat::L("no API key: set the ", "API anahtari yok: ")) + prov->key_env +
              rasat::L(" environment variable, or add a ", " ortam degiskeni veya ") +
              join_path(t.home, ".env") +
              rasat::L(" line with ", " icindeki ") + prov->key_env +
              rasat::L("=... .", "=... satiri gerekli."));
        return 1;
    }
    return 0;
}

void fill_agent_config(const Target &t, bool yolo, rasat::AgentConfig &cfg) {
    cfg.model = t.cfg.model;
    cfg.reasoning_effort = t.cfg.reasoning_effort;
    cfg.mode = yolo ? rasat::ApprovalMode::Yolo : rasat::ApprovalMode::Normal;
    cfg.tool_ctx.cwd_utf8 = current_dir_utf8();
    cfg.tool_ctx.cancel_flag = &rasat::g_cancel;
}

// v0.1: CLI --effort. Girdi core/reasoning.h ile doğrulanır; başarıda kanonik
// seviye t.cfg.reasoning_effort'a yazılır (yalnız bu süreç).
bool apply_effort_override(Target &t, const std::string &input, std::string &err) {
    err.clear();
    if (input.empty())
        return true;
    const rasat::ProviderInfo *p = rasat::find_provider(t.cfg.provider);
    if (p == 0) {
        err = rasat::L("provider registry entry not found", "sağlayıcı kaydı bulunamadı");
        return false;
    }
    std::string canon;
    if (!rasat::normalize_effort(*p, t.cfg.model, input, canon, err))
        return false;
    t.cfg.reasoning_effort = canon;
    return true;
}

// v0.0.4: hafiza/beceri/SOUL/oturum kaydi kurulumu + yeni oturum nesnesi.
std::unique_ptr<rasat::AgentSession> new_agent_session(const Target &t, bool yolo,
                                                       const rasat::AgentUi &base_ui) {
    rasat::AgentConfig cfg;
    fill_agent_config(t, yolo, cfg);
    rasat::AgentUi ui = base_ui;
    std::vector<std::string> notes;
    rasat::setup_agent_session(t, cfg.tool_ctx.cwd_utf8, cfg, ui, notes);
    for (size_t i = 0; i < notes.size(); ++i)
        outln("! " + rasat::sanitize_output(notes[i]));
    rasat::ChatTransport transport = rasat::make_https_provider_transport(t.cfg, t.ca_path);
    return std::unique_ptr<rasat::AgentSession>(new rasat::AgentSession(cfg, transport, ui));
}

// Tur sonucu: yalniz Done disi tek satir; token kullanimi varsa ayri satir.
void report_turn(const rasat::TurnResult &r) {
    switch (r.status) {
    case rasat::TurnStatus::Done:
        break;
    case rasat::TurnStatus::Cancelled:
        outln(rasat::L("! cancelled", "! iptal edildi"));
        break;
    case rasat::TurnStatus::MaxIterations:
        outln(rasat::L("! maximum number of turns reached",
                       "! en \xC3\xA7ok tur say\xC4\xB1s\xC4\xB1na ula\xC5\x9F\xC4\xB1ld\xC4\xB1"));
        break;
    case rasat::TurnStatus::NetworkError:
        outln(std::string(rasat::L("! network error: ", "! a\xC4\x9F hatas\xC4\xB1: ")) +
              rasat::sanitize_output(r.error));
        break;
    case rasat::TurnStatus::ProtocolError:
        outln(std::string(rasat::L("! protocol error: ", "! protokol hatas\xC4\xB1: ")) +
              rasat::sanitize_output(r.error));
        break;
    }
    if (r.usage.present) {
        outln("[token: " + std::string(rasat::L("in ", "giri\xC5\x9F ")) +
              std::to_string((long long)r.usage.prompt_tokens) +
              " \xC2\xB7 " + rasat::L("out ", "\xC3\xA7\xC4\xB1k\xC4\xB1\xC5\x9F ") +
              std::to_string((long long)r.usage.completion_tokens) + "]");
    }
}

// Slash komutlari (v0.1): CLI ve GUI ayni ayristiriciyi kullanir (app/slash.h).
unsigned long chat_now_ms() { return (unsigned long)GetTickCount(); }

rasat::MemoryTargetView chat_memory_view(const std::string &target) {
    rasat::MemoryTargetView v;
    // r19-K02: kilit altında anlık kopya.
    const rasat::MemorySnapshot snap = rasat::memory_tool_snapshot(target);
    v.enabled = snap.enabled;
    v.limit_chars = snap.limit_chars;
    v.used_chars = snap.used_chars;
    v.entries = snap.entries;
    v.entry_count = snap.entry_count;
    return v;
}

int cmd_chat(bool yolo, const rasat::ConfigOverrides &ov, const std::string &effort) {
    Target t;
    int rc = prepare_agent_target(t, ov);
    if (rc != 0)
        return rc;

    std::string eerr;
    if (!apply_effort_override(t, effort, eerr)) {
        outln(std::string(rasat::L("invalid --effort: ", "geçersiz --effort: ")) +
              rasat::sanitize_output(eerr));
        return 2;
    }

    if (t.cfg.approval_mode == rasat::ApprovalMode::Yolo)
        yolo = true; // config.yaml approvals.mode: off ya da RASAT_APPROVAL_MODE

    rasat::install_ctrlc_handler();

    ChatView view;
    rasat::AgentUi ui = view.ui();
    std::unique_ptr<rasat::AgentSession> session = new_agent_session(t, yolo, ui);

    if (yolo)
        out_yellow(rasat::L("YOLO: commands run without approval", "YOLO: komutlar onaysız çalışır"));

    rasat::SlashHooks hooks;
    hooks.api_key = t.cfg.api_key;
    hooks.get_model = [&t]() { return t.cfg.model; };
    hooks.set_model = [&t, &session](const std::string &m) {
        t.cfg.model = m; // /new sonrasi da korunur; kalici config'e yazilmaz
        if (session)
            session->set_model(m);
    };
    hooks.get_provider = [&t]() { return t.cfg.provider; };
    hooks.set_provider = [&t](const std::string &id, std::string &err) {
        rasat::Config next;
        if (!rasat::resolve_provider_selection(t.home, id, std::string(), next, err))
            return false;
        const rasat::ProviderInfo *p = rasat::find_provider(next.provider);
        if (p == 0) {
            err = rasat::L("unknown provider", "bilinmeyen sağlayıcı");
            return false;
        }
        if (p->auth != rasat::AuthStyle::None && next.api_key.empty()) {
            err = std::string(rasat::L("no API key: ", "API anahtarı yok: ")) + p->key_env;
            return false;
        }
        rasat::BaseUrl base;
        std::string berr;
        const bool plain_ok = (p->id == "lmstudio" || p->id == "ollama");
        if (!rasat::parse_base_url_for_provider(next.base_url, plain_ok, base, berr)) {
            err = std::string(rasat::L("invalid base_url: ", "geçersiz base_url: ")) +
                  rasat::sanitize_output(berr);
            return false;
        }
        t.cfg = next;
        t.base = base;
        return true;
    };
    hooks.get_cwd = []() { return rasat::current_dir_utf8(); };
    hooks.get_mode = [&session]() {
        return session ? session->mode() : rasat::ApprovalMode::Normal;
    };
    hooks.set_mode = [&yolo, &session](rasat::ApprovalMode m) {
        yolo = (m == rasat::ApprovalMode::Yolo);
        if (session)
            session->set_mode(m);
    };
    hooks.memory = [](const std::string &target) { return chat_memory_view(target); };
    hooks.get_effort = [&t, &session]() {
        if (session)
            return session->reasoning_effort();
        return t.cfg.reasoning_effort;
    };
    hooks.effort_options = [&t]() {
        const rasat::ProviderInfo *p = rasat::find_provider(t.cfg.provider);
        if (p == 0)
            return std::vector<std::string>();
        return rasat::supported_efforts(*p, t.cfg.model);
    };
    hooks.set_effort = [&t, &session](const std::string &input, std::string &out,
                                     std::string &err) -> bool {
        const rasat::ProviderInfo *p = rasat::find_provider(t.cfg.provider);
        if (p == 0) {
            err = rasat::L("provider registry entry not found", "sağlayıcı kaydı bulunamadı");
            return false;
        }
        if (!rasat::normalize_effort(*p, t.cfg.model, input, out, err))
            return false;
        t.cfg.reasoning_effort = out;
        if (session)
            session->set_reasoning_effort(out);
        return true;
    };
    // v1x-ux: /resume — GUI'nin kullandigi arsiv yukleme yolunun CLI karsiligi
    // (setup_resumed_session + restore_history; swap yalniz tam basarida).
    hooks.list_sessions = [&t](std::vector<rasat::SlashSessionInfo> &out, std::string &err) -> bool {
        std::vector<rasat::SessionSummary> list;
        if (!rasat::list_sessions(t, 20, list, err))
            return false;
        out.clear();
        for (size_t i = 0; i < list.size(); ++i) {
            rasat::SlashSessionInfo info;
            info.id = list[i].id;
            info.title = list[i].title;
            info.modified_unix = list[i].modified_unix;
            info.message_count = list[i].message_count;
            out.push_back(info);
        }
        return true;
    };
    hooks.resume_session = [&t, &session, &yolo, &ui](const std::string &id,
                                                      std::string &err) -> bool {
        rasat::AgentConfig cfg;
        fill_agent_config(t, yolo, cfg);
        rasat::AgentUi rui = ui;
        std::vector<std::string> notes;
        std::vector<std::string> history;
        if (!rasat::setup_resumed_session(t, cfg.tool_ctx.cwd_utf8, id, cfg, rui, notes,
                                          history, err))
            return false;
        rasat::ChatTransport transport = rasat::make_https_provider_transport(t.cfg, t.ca_path);
        std::unique_ptr<rasat::AgentSession> resumed(new rasat::AgentSession(cfg, transport, rui));
        std::string rerr;
        if (!resumed->restore_history(history, rerr)) {
            err = rerr;
            return false;
        }
        resumed->set_reasoning_effort(t.cfg.reasoning_effort);
        session = std::move(resumed); // swap: yalniz tum adimlar basarinca
        for (size_t i = 0; i < notes.size(); ++i)
            outln("! " + rasat::sanitize_output(notes[i]));
        return true;
    };
    hooks.ping = [&t]() {
        // r19-O05: önceki tur Ctrl+C ile iptal edilmiş olsa da /test temiz başlar.
        // (Aksi halde g_cancel == 1 kalır ve her /test "iptal edildi" derdi.)
        InterlockedExchange(&rasat::g_cancel, 0);
        rasat::set_turn_active(1);
        rasat::ChatTransport tr = rasat::make_https_provider_transport(t.cfg, t.ca_path);
        const rasat::SlashPingResult pr =
            rasat::run_slash_ping(t.cfg.model, tr, &rasat::g_cancel, chat_now_ms);
        rasat::set_turn_active(0);
        InterlockedExchange(&rasat::g_cancel, 0);
        return pr;
    };

    for (;;) {
        rasat::set_turn_active(0);
        out("rasat> ");
        std::string raw;
        if (!rasat::console_read_line(raw)) { // EOF (boru bitti / Ctrl+Z)
            out("\n");
            break;
        }
        std::string line = rasat::trim(raw);
        if (line.empty())
            continue;

        if (line[0] == '/') {
            const rasat::SlashResult sr = rasat::execute_slash_command(line, hooks);
            for (size_t i = 0; i < sr.lines.size(); ++i)
                outln(sr.lines[i]);
            switch (sr.action) {
            case rasat::SlashAction::None:
                break;
            case rasat::SlashAction::NewSession:
                session = new_agent_session(t, yolo, ui);
                break;
            case rasat::SlashAction::ChangeProvider:
                session = new_agent_session(t, yolo, ui);
                outln(std::string(rasat::L("provider: ", "sağlayıcı: ")) +
                      rasat::sanitize_output(t.cfg.provider) + " · model: " +
                      rasat::sanitize_output(t.cfg.model) +
                      rasat::L(" (new session)", " (yeni oturum)"));
                break;
            case rasat::SlashAction::StopTurn:
                // CLI'de tur komut satirinda calismaz: tur yalniz Ctrl+C ile durur.
                outln(rasat::L("no running turn; Ctrl+C stops the turn",
                               "çalışan tur yok; turu Ctrl+C durdurur"));
                break;
            case rasat::SlashAction::ToggleYolo:
                break; // mod ve yolo bayragi hooks.set_mode icinde degisti
            case rasat::SlashAction::ResumeSession:
                break; // oturum swap'i hooks.resume_session icinde yapildi
            case rasat::SlashAction::ChangeCwd:
                if (!SetCurrentDirectoryW(sr.cwd_abs.c_str())) {
                    outln(std::string(rasat::L("! could not switch folder: ",
                                               "! klasöre geçilemedi: ")) +
                          rasat::sanitize_output(sr.cwd_utf8));
                } else {
                    // Yeni cwd sistem istemine ve araclarin ToolContext'ine girer.
                    session = new_agent_session(t, yolo, ui);
                    outln(std::string(rasat::L("tools' working folder: ",
                                               "araçların çalışma klasörü: ")) +
                          rasat::sanitize_output(sr.cwd_utf8) +
                          rasat::L(" (new session)", " (yeni oturum)"));
                }
                break;
            case rasat::SlashAction::ExitChat:
                return 0;
            }
            continue;
        }

        InterlockedExchange(&rasat::g_cancel, 0); // her tur temiz baslar
        rasat::set_turn_active(1);
        rasat::TurnResult r = session->run_turn(line);
        rasat::set_turn_active(0);
        view.end_of_turn();
        report_turn(r);
    }
    return 0;
}

int cmd_run(const std::string &task, bool yolo, const rasat::ConfigOverrides &ov,
            const std::string &effort) {
    Target t;
    int rc = prepare_agent_target(t, ov);
    if (rc != 0)
        return rc;
    std::string eerr;
    if (!apply_effort_override(t, effort, eerr)) {
        outln(std::string(rasat::L("invalid --effort: ", "geçersiz --effort: ")) +
              rasat::sanitize_output(eerr));
        return 2;
    }
    if (task.empty()) {
        outln(rasat::L("task is empty — example: rasat.exe run \"List the files in this folder\"",
                        "görev boş — örnek: rasat.exe run \"Bu klasördeki dosyaları listele\""));
        return 2;
    }

    if (t.cfg.approval_mode == rasat::ApprovalMode::Yolo)
        yolo = true;

    rasat::install_ctrlc_handler();

    ChatView view;
    rasat::AgentUi ui = view.ui();
    std::unique_ptr<rasat::AgentSession> session = new_agent_session(t, yolo, ui);

    if (yolo)
        out_yellow(rasat::L("YOLO: commands run without approval", "YOLO: komutlar onaysız çalışır"));

    InterlockedExchange(&rasat::g_cancel, 0);
    rasat::set_turn_active(1);
    rasat::TurnResult r = session->run_turn(task);
    rasat::set_turn_active(0);
    view.end_of_turn();
    report_turn(r);

    switch (r.status) {
    case rasat::TurnStatus::Done:
        return 0;
    case rasat::TurnStatus::Cancelled:
        return 130;
    case rasat::TurnStatus::MaxIterations:
        return 2;
    case rasat::TurnStatus::NetworkError:
    case rasat::TurnStatus::ProtocolError:
        return 1;
    }
    return 1;
}

// v0.1: hazir beceri (bundled skills) bakimi.
//   rasat.exe skills sync [--home <dizin>]   exe yanindaki skills\ -> <dizin>\skills
//   rasat.exe skills list [--home <dizin>]   durum listesi (hicbir dosya yazilmaz)
// Kopyalama kurallari src/app/skills_bundle.h'de: manifest tabanli, kullanici
// degistirdigi becerinin uzerine yazilmaz, kullanici becerileri silinmez.
int cmd_skills(const std::vector<std::string> &args) {
    std::string sub;
    std::string home;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--home") {
            if (i + 1 >= args.size()) {
                outln(rasat::L("--home requires a directory", "--home icin dizin gerekli"));
                return 2;
            }
            home = args[++i];
        } else if (args[i] == "--help" || args[i] == "-h") {
            outln(rasat::L("usage: rasat skills sync|list [--home <dir>]",
                           "kullanim: rasat skills sync|list [--home <dizin>]"));
            return 0;
        } else if (sub.empty()) {
            sub = args[i];
        } else {
            outln(std::string(rasat::L("unknown argument: ", "bilinmeyen arguman: ")) + args[i]);
            return 2;
        }
    }
    if (sub != "sync" && sub != "list") {
        outln(sub.empty()
                  ? rasat::L("usage: rasat skills sync|list [--home <dir>]",
                             "kullanim: rasat skills sync|list [--home <dizin>]")
                  : (std::string(rasat::L("unknown subcommand: ", "bilinmeyen alt komut: ")) + sub));
        return 2;
    }
    const bool dry = sub == "list";

    // Tek kural: --home > RASAT_HOME > exe yani (fs_resolve_home). Ev mutlak
    // yerel surucu yolu olmali; cozulemezse fail-closed.
    {
        std::string resolved_home;
        std::string home_err;
        if (!rasat::fs_resolve_home(home, resolved_home, home_err)) {
            outln(std::string(rasat::L("home folder error: ", "ev klasoru hatasi: ")) +
                  rasat::sanitize_output(home_err));
            return 2;
        }
        home = resolved_home;
    }

    // Kaynak her zaman exe'nin yanindaki skills\ klasoru (surum paketiyle gelir).
    const std::string exe = rasat::exe_dir();
    if (exe.empty()) {
        outln(rasat::L("exe folder could not be determined (bundled skill source not found)",
                        "exe klasoru belirlenemedi (hazir beceri kaynagi bulunamadi)"));
        return 2;
    }
    const rasat::SkillsBundleResult r =
        rasat::skills_bundle_sync_from(exe + "\\skills", home, dry);

    outln(std::string("rasat ") + kVersion +
          rasat::L(" - bundled skills", " - hazir beceriler") +
          rasat::L(dry ? " (list)" : "", dry ? " (liste)" : ""));
    outln(std::string(rasat::L("source: ", "kaynak: ")) + rasat::sanitize_output(r.bundle_dir));
    outln(std::string(rasat::L("target: ", "hedef : ")) + rasat::sanitize_output(r.skills_dir));
    if (!r.error.empty())
        outln("! " + rasat::sanitize_output(r.error));
    if (r.same_dir) {
        outln(rasat::L("source and target are the same folder (release layout); nothing to copy",
                        "kaynak ve hedef ayni klasor (release yerlesimi); kopyalanacak bir sey yok"));
        return 0;
    }
    if (!r.bundle_found) {
        outln(std::string(rasat::L("bundled skill folder not found: ",
                                   "hazir beceri klasoru yok: ")) +
              rasat::sanitize_output(r.bundle_dir));
        outln(rasat::L("(it ships with the package; a source-built exe has no skills\\ next to it)",
                        "(paketle gelir; kaynaktan derlenen exe'nin yaninda skills\\ bulunmaz)"));
        return 1;
    }

    size_t install = 0;
    size_t upd = 0;
    size_t cur = 0;
    size_t kept = 0;
    size_t deleted = 0;
    size_t failed = 0;
    for (size_t i = 0; i < r.items.size(); ++i) {
        const rasat::SkillsBundleItem &it = r.items[i];
        char mark = '=';
        switch (it.state) {
        case rasat::SB_STATE_INSTALLED:
            mark = '+';
            ++install;
            break;
        case rasat::SB_STATE_UPDATED:
            mark = '^';
            ++upd;
            break;
        case rasat::SB_STATE_CURRENT:
            ++cur;
            break;
        case rasat::SB_STATE_KEPT_MODIFIED:
        case rasat::SB_STATE_KEPT_USER:
            mark = '~';
            ++kept;
            break;
        case rasat::SB_STATE_USER_DELETED:
            mark = '-';
            ++deleted;
            break;
        case rasat::SB_STATE_ERROR:
            mark = 'x';
            ++failed;
            break;
        case rasat::SB_STATE_UNKNOWN:
            break;
        }
        std::string line = "  ";
        line += mark;
        line += ' ';
        line += rasat::sanitize_output(it.rel);
        line += " - ";
        line += rasat::skills_bundle_state_text(it.state, dry);
        if (!it.note.empty())
            line += " (" + rasat::sanitize_output(it.note) + ")";
        outln(line);
    }

    char summary[256];
    if (dry) {
        std::snprintf(summary, sizeof summary,
                      rasat::L("summary: %llu to install, %llu to update, %llu up to date, %llu "
                               "kept, %llu deleted, %llu errors",
                               "ozet: %llu kurulacak, %llu guncellenecek, %llu guncel, %llu "
                               "korunacak, %llu silinmis, %llu hata"),
                      (unsigned long long)install, (unsigned long long)upd,
                      (unsigned long long)cur, (unsigned long long)kept,
                      (unsigned long long)deleted, (unsigned long long)failed);
    } else {
        std::snprintf(summary, sizeof summary,
                      rasat::L("summary: %llu installed, %llu updated, %llu up to date, %llu kept, "
                               "%llu deleted, %llu errors",
                               "ozet: %llu kuruldu, %llu guncellendi, %llu guncel, %llu korundu, "
                               "%llu silinmis, %llu hata"),
                      (unsigned long long)install, (unsigned long long)upd,
                      (unsigned long long)cur, (unsigned long long)kept,
                      (unsigned long long)deleted, (unsigned long long)failed);
    }
    outln(summary);
    if (dry)
        outln(rasat::L("dry list: no file was written", "kuru liste: hicbir dosya yazilmadi"));
    else if (r.manifest_written)
        outln(std::string(rasat::L("manifest written: ", "manifest yazildi: ")) +
              rasat::sanitize_output(r.skills_dir) + "\\.bundled_manifest");
    return (failed == 0 && r.error.empty()) ? 0 : 1;
}

void usage() {
    outln(std::string("rasat ") + kVersion);
    if (rasat::current_lang() == rasat::Lang::En) {
        outln("usage:");
        outln("  rasat.exe --test net             layered network diagnosis (uses no key)");
        outln("  rasat.exe ask \"<question>\"        ask one question and print the answer");
        outln("  rasat.exe chat [--yolo] [--effort s]  interactive chat (/help lists commands)");
        outln("  rasat.exe run [--yolo] [--effort s] \"<task>\"  run one task, exit when the turn ends");
        outln("  rasat.exe models [--provider X] [--refresh]  the provider's model list");
        outln("  rasat.exe gui                    window interface (also on a bare launch)");
        outln("  rasat.exe --lang en|tr <command>   interface language for this launch");
        outln("  rasat.exe skills sync [--home <d>] install bundled skills into <d>\\skills");
        outln("  rasat.exe skills list [--home <d>] list bundled skill status (writes nothing)");
        outln("");
        outln("home folder: --home <d> > RASAT_HOME > exe folder");
        outln("  memories\\, sessions\\, models_cache.json and skills\\ live in this home");
        outln("provider: --provider <name> --model <name> (ask/chat/run; this session only)");
        outln("settings: RASAT_PROVIDER, the provider's key variable (e.g. OPENCODE_GO_API_KEY,");
        outln("      OPENCODE_API_KEY compatibility), RASAT_BASE_URL, RASAT_MODEL (environment or .env)");
        return;
    }
    outln("kullanim:");
    outln("  rasat.exe --test net             katmanli ag teshisi (anahtar kullanmaz)");
    outln("  rasat.exe ask \"<soru>\"           tek soru sorar ve cevabi yazar");
    outln("  rasat.exe chat [--yolo] [--effort s]  etkilesimli sohbet (/yardim ile komutlar)");
    outln("  rasat.exe run [--yolo] [--effort s] \"<gorev>\"  tek gorev calistirir, tur bitince cikar");
    outln("  rasat.exe models [--provider X] [--yenile]  saglayicinin model listesi");
    outln("  rasat.exe gui                    pencere arayuzu (argumansiz acilista da)");
    outln("  rasat.exe --lang en|tr <komut>   arayuz dili (bu acilis icin)");
    outln("  rasat.exe skills sync [--home <d>] hazir becerileri <d>\\skills klasorune kurar");
    outln("  rasat.exe skills list [--home <d>] hazir beceri durumunu listeler (yazmaz)");
    outln("");
    outln("ev klasoru: --home <d> > RASAT_HOME > exe klasoru");
    outln("  memories\\, sessions\\, models_cache.json ve skills\\ bu evdedir");
    outln("saglayici: --provider <ad> --model <ad> (ask/chat/run; yalniz bu oturum)");
    outln("ayar: RASAT_PROVIDER, saglayicinin anahtar degiskeni (orn. OPENCODE_GO_API_KEY,");
    outln("      OPENCODE_API_KEY geriye uyum), RASAT_BASE_URL, RASAT_MODEL (ortam veya .env)");
}

// Konsolu yalniz bu surec mi kullaniyor (Gezgin'den cift tikla acilis)? Oyleyse GUI
// modunda konsol penceresi kapatilir; cmd.exe'den acilista konsola dokunulmaz.
// GetConsoleProcessList XP+ (Win2000'de yok): dinamik bulunur; yoksa yeni acilmis
// konsolun imlecinin (0,0) olmasina bakilir.
bool console_owned_alone() {
    typedef DWORD(WINAPI * GetConsoleProcessListFn)(LPDWORD, DWORD);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    GetConsoleProcessListFn fn =
        k32 ? (GetConsoleProcessListFn)(void *)GetProcAddress(k32, "GetConsoleProcessList") : NULL;
    if (fn != NULL) {
        DWORD ids[4];
        DWORD n = fn(ids, 4);
        return n == 1;
    }
    CONSOLE_SCREEN_BUFFER_INFO info;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h != NULL && h != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(h, &info))
        return info.dwCursorPosition.X == 0 && info.dwCursorPosition.Y == 0;
    return false;
}

int start_gui(bool preview_mode) {
    if (console_owned_alone())
        FreeConsole();
    return rasat::run_gui_ex(preview_mode);
}

} // namespace

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    std::vector<std::string> args = rasat::command_line_args_utf8();

    // v1-i18n: --lang (degeriyle) tum alt komutlarda ayni yerde cozulur ve
    // arguman listesinden cikarilir. Ilk --lang gecerlidir; degeri yoksa
    // gecersiz sayilir (uyari + otomatik secim). --lang=xx bicimi de desteklenir.
    // --lang yoksa da dil bir kez cozulur (ortam/.env/config/OS).
    {
        std::string cli_lang_value;
        bool cli_lang_done = false;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--lang") {
                cli_lang_done = true;
                if (i + 1 < args.size()) {
                    cli_lang_value = args[i + 1];
                    args.erase(args.begin() + static_cast<long>(i),
                               args.begin() + static_cast<long>(i + 2));
                } else {
                    cli_lang_value = "<missing>";
                    args.erase(args.begin() + static_cast<long>(i));
                }
                break;
            }
            if (rasat::starts_with(args[i], "--lang=")) {
                cli_lang_done = true;
                cli_lang_value = args[i].substr(7);
                args.erase(args.begin() + static_cast<long>(i));
                break;
            }
        }
        // Dil, ev (.env/config.yaml) cozulmeden ONCE uygulanir; ev icin
        // --home > RASAT_HOME > exe klasoru kurali gecici olarak ayni sekilde
        // uygulanir (alt komut cozumu sonra ayni evi bulur).
        std::string home_override;
        for (size_t k = 1; k + 1 < args.size(); ++k) {
            if (args[k] == "--home") {
                home_override = args[k + 1];
                break;
            }
        }
        std::string detect_home;
        std::string home_err;
        if (!rasat::fs_resolve_home(home_override, detect_home, home_err))
            detect_home.clear();
        std::string warning;
        rasat::detect_and_apply_language(detect_home, cli_lang_done ? cli_lang_value : std::string(),
                                         &warning);
        if (!warning.empty())
            outln("! " + warning);
    }

    if (args.size() < 2)
        return start_gui(false);

    std::string cmd = args[1];
    if (cmd == "gui") {
        bool preview = false;
        for (size_t i = 2; i < args.size(); ++i) {
            if (args[i] == "--onizleme") {
                preview = true;
            } else {
                outln(std::string(rasat::L("unknown argument: ", "bilinmeyen arguman: ")) + args[i]);
                usage();
                return 2;
            }
        }
        return start_gui(preview);
    }
    if (cmd == "--help" || cmd == "-h" || cmd == "/?") {
        usage();
        return 0;
    }
    if (cmd == "--version") {
        outln(std::string("rasat ") + kVersion + rasat::L(" (build: ", " (derleme: ") +
              build_date_utc() + ")");
        return 0;
    }
    if (cmd == "--test") {
        if (args.size() >= 3 && args[2] == "net")
            return cmd_test_net();
        outln(std::string(rasat::L("unknown test: ", "bilinmeyen test: ")) +
              (args.size() >= 3 ? args[2] : std::string(rasat::L("(none)", "(yok)"))));
        return 2;
    }
    if (cmd == "models") {
        std::string provider;
        bool refresh = false;
        rasat::ConfigOverrides ov;
        for (size_t i = 2; i < args.size(); ++i) {
            const std::string &a = args[i];
            if (a == "--yenile" || a == "--refresh") {
                refresh = true;
            } else if (a == "--provider" && i + 1 < args.size()) {
                provider = args[++i];
            } else if (a == "--home" && i + 1 < args.size()) {
                ov.home = args[++i];
            } else {
                outln(std::string(rasat::L("unknown argument: ", "bilinmeyen arguman: ")) + a);
                usage();
                return 2;
            }
        }
        return cmd_models(provider, refresh, ov.home);
    }
    if (cmd == "ask") {
        rasat::ConfigOverrides ov;
        std::string q;
        for (size_t i = 2; i < args.size(); ++i) {
            if (args[i] == "--provider" && i + 1 < args.size()) {
                ov.provider = args[++i];
                continue;
            }
            if (args[i] == "--model" && i + 1 < args.size()) {
                ov.model = args[++i];
                continue;
            }
            if (args[i] == "--home" && i + 1 < args.size()) {
                ov.home = args[++i];
                continue;
            }
            if (!q.empty())
                q += " ";
            q += args[i];
        }
        return cmd_ask(q, ov);
    }
    if (cmd == "chat") {
        bool yolo = false;
        std::string effort;
        rasat::ConfigOverrides ov;
        for (size_t i = 2; i < args.size(); ++i) {
            if (args[i] == "--yolo")
                yolo = true;
            else if (args[i] == "--provider" && i + 1 < args.size())
                ov.provider = args[++i];
            else if (args[i] == "--model" && i + 1 < args.size())
                ov.model = args[++i];
            else if (args[i] == "--effort" && i + 1 < args.size())
                effort = args[++i];
            else if (args[i] == "--home" && i + 1 < args.size())
                ov.home = args[++i];
            else {
                outln(std::string(rasat::L("unknown argument: ", "bilinmeyen arguman: ")) + args[i]);
                usage();
                return 2;
            }
        }
        return cmd_chat(yolo, ov, effort);
    }
    if (cmd == "run") {
        bool yolo = false;
        std::string effort;
        std::string task;
        rasat::ConfigOverrides ov;
        for (size_t i = 2; i < args.size(); ++i) {
            if (args[i] == "--yolo") {
                yolo = true;
                continue;
            }
            if (args[i] == "--provider" && i + 1 < args.size()) {
                ov.provider = args[++i];
                continue;
            }
            if (args[i] == "--model" && i + 1 < args.size()) {
                ov.model = args[++i];
                continue;
            }
            if (args[i] == "--effort" && i + 1 < args.size()) {
                effort = args[++i];
                continue;
            }
            if (args[i] == "--home" && i + 1 < args.size()) {
                ov.home = args[++i];
                continue;
            }
            if (!task.empty())
                task += " ";
            task += args[i];
        }
        return cmd_run(rasat::trim(task), yolo, ov, effort);
    }

    if (cmd == "skills")
        return cmd_skills(args);

    outln(std::string(rasat::L("unknown command: ", "bilinmeyen komut: ")) + cmd);
    usage();
    return 2;
}
