// Gercek HTTPS sohbet tasimasi (v0.0.2): net_tls uzerindeki https_request_stream'i
// chat_transport.h sozlesmesine baglar. agent_loop yalniz ChatTransport bilir; bu
// dosya platform katmanindadir (ag + rastgele oturum kimligi).
//
// Basliklar: Authorization: Bearer <key>, Content-Type: application/json,
// Accept: text/event-stream, x-opencode-session (tasima olusturulurken bir kez
// uretilen 32 hex). Zaman asimlari: baglanti 15 sn, baytlar arasi bosluk 120 sn.

#include "core/chat_transport.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "cJSON.h"
#include "core/config.h"
#include "core/provider.h"
#include "core/text.h"
#include "core/wire.h"
#include "platform/net_tls.h"
#include "platform/winenv.h"

namespace rasat {

namespace {

// Sozlesme: baglanti 15 sn, baytlar arasi bosluk 120 sn (toplam sure siniri yok).
const unsigned long kConnectTimeoutMs = 15000;
const unsigned long kIdleTimeoutMs = 120000;

std::string sanitized(const std::string &s) { return sanitize_output(s); }

} // namespace

ChatTransport make_https_chat_transport(const Config &cfg, const std::string &ca_pem_path) {
    BaseUrl base;
    std::string base_err;
    const bool base_ok = parse_base_url(cfg.base_url, base, base_err);
    const std::string key = cfg.api_key;
    const bool key_safe = header_value_safe(key);
    const std::string path = base.path_prefix + "/chat/completions";
    const std::string session_id = random_hex32();
    const std::string ca_path = ca_pem_path;

    return [base, base_ok, base_err, key, key_safe, path, session_id, ca_path](
               const std::string &request_json, const BodySink &sink,
               volatile long *cancel_flag) -> TransportResult {
        TransportResult tr;
        if (!base_ok) {
            tr.error = "geçersiz base_url: " + sanitized(base_err);
            return tr;
        }
        if (key.empty()) {
            tr.error = "API anahtarı yok";
            return tr;
        }
        if (!key_safe) {
            tr.error = "API anahtarı geçersiz (boşluk/kontrol karakteri)";
            return tr;
        }

        // Cagiran net_init yapmis olsa da olmasa da guvenli: idempotent.
        if (!net_init()) {
            tr.error = "ağ başlatılamadı (WSAStartup)";
            return tr;
        }

        std::vector<std::pair<std::string, std::string> > headers;
        headers.push_back(std::make_pair(std::string("Authorization"), "Bearer " + key));
        headers.push_back(std::make_pair(std::string("Content-Type"), std::string("application/json")));
        headers.push_back(std::make_pair(std::string("Accept"), std::string("text/event-stream")));
        headers.push_back(std::make_pair(std::string("x-opencode-session"), session_id));

        NetResult res = https_request_stream(base.host, base.port, path, headers, request_json,
                                             ca_path, kConnectTimeoutMs, kIdleTimeoutMs, sink,
                                             cancel_flag);

        tr.status = res.status;
        tr.retryable = res.retryable; // yalniz gecici ag hatalarinda true
        tr.retry_after = res.retry_after;
        if (res.cancelled) {
            tr.cancelled = true;
            tr.error = "iptal edildi";
            return tr;
        }

        if (res.status >= 200 && res.status < 300) {
            if (res.ok()) {
                tr.ok = true;
                return tr;
            }
            tr.error = res.error.empty() ? std::string("yanıt gövdesi okunamadı")
                                         : sanitized(res.error);
            return tr;
        }

        if (res.status != 0) {
            // 2xx degil: sink cagrilmadi; govdenin ilk en cok 64 KiB'i error_body'de.
            tr.error_body = res.body;
            tr.error = "HTTP " + std::to_string(res.status) + " yanıtı";
            return tr;
        }

        tr.error = res.error.empty() ? std::string("ağ isteği başarısız") : sanitized(res.error);
        return tr;
    };
}

namespace {

std::string request_model(const std::string &request_json, const std::string &fallback) {
    cJSON *root = cJSON_Parse(request_json.c_str());
    if (root == 0)
        return fallback;
    std::string model = fallback;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "model");
    if (item != 0 && cJSON_IsString(item) && item->valuestring != 0 && item->valuestring[0] != '\0')
        model.assign(item->valuestring);
    cJSON_Delete(root);
    return model;
}

TransportResult map_net_result(const NetResult &res) {
    TransportResult tr;
    tr.status = res.status;
    tr.retryable = res.retryable;
    tr.retry_after = res.retry_after;
    if (res.cancelled) {
        tr.cancelled = true;
        tr.error = "iptal edildi";
        return tr;
    }
    if (res.status >= 200 && res.status < 300) {
        if (res.ok()) {
            tr.ok = true;
            return tr;
        }
        tr.error = res.error.empty() ? std::string("yanıt gövdesi okunamadı")
                                     : sanitized(res.error);
        return tr;
    }
    if (res.status != 0) {
        tr.error_body = res.body;
        tr.error = "HTTP " + std::to_string(res.status) + " yanıtı";
        return tr;
    }
    tr.error = res.error.empty() ? std::string("ağ isteği başarısız") : sanitized(res.error);
    return tr;
}

} // namespace

ChatTransport make_https_provider_transport(const Config &cfg, const std::string &ca_pem_path) {
    const ProviderInfo *found = find_provider(cfg.provider);
    if (found == 0)
        found = find_provider("opencode-go");
    if (found == 0) {
        return [](const std::string &, const BodySink &, volatile long *) -> TransportResult {
            TransportResult tr;
            tr.error = "sağlayıcı kaydı boş";
            return tr;
        };
    }
    const ProviderInfo provider = *found;
    const Config conf = cfg;
    const std::string ca_path = ca_pem_path;
    const std::string session_id = random_hex32();

    return [provider, conf, ca_path, session_id](const std::string &request_json,
                                                 const BodySink &sink,
                                                 volatile long *cancel_flag) -> TransportResult {
        const std::string model = request_model(request_json, conf.model);

        WireRequest wr;
        std::string berr;
        if (!build_wire_request(conf, provider, model, request_json, session_id, wr, berr)) {
            TransportResult tr;
            tr.error = berr.empty() ? std::string("istek yönlendirilemedi") : sanitized(berr);
            return tr;
        }

        BaseUrl base;
        std::string base_err;
        const bool plain_ok = (provider.id == "lmstudio" || provider.id == "ollama");
        if (!parse_base_url_for_provider(conf.base_url, plain_ok, base, base_err)) {
            TransportResult tr;
            tr.error = "geçersiz base_url: " + sanitized(base_err);
            return tr;
        }
        if (provider.auth != AuthStyle::None && conf.api_key.empty()) {
            TransportResult tr;
            tr.error = "API anahtarı yok (" + provider.key_env + ")";
            return tr;
        }
        if (!net_init()) {
            TransportResult tr;
            tr.error = "ağ başlatılamadı (WSAStartup)";
            return tr;
        }

        const WireApi wire = resolve_wire(provider, model);
        if (wire == WireApi::ChatCompletions) {
            NetResult res = net_request_stream(base.host, base.port, wr.path, wr.headers, wr.body,
                                               ca_path, kConnectTimeoutMs, kIdleTimeoutMs, sink,
                                               cancel_flag, wr.plain_http);
            return map_net_result(res);
        }

        std::unique_ptr<StreamTranslator> translator =
            (wire == WireApi::AnthropicMessages) ? make_anthropic_stream_translator()
                                                 : make_responses_stream_translator();
        if (!translator) {
            TransportResult tr;
            tr.error = "akış çevirici oluşturulamadı";
            return tr;
        }
        const BodySink translated = [&translator, &sink](const char *data, size_t len) -> bool {
            return translator->feed(data, len, sink);
        };
        NetResult res = net_request_stream(base.host, base.port, wr.path, wr.headers, wr.body,
                                           ca_path, kConnectTimeoutMs, kIdleTimeoutMs, translated,
                                           cancel_flag, wr.plain_http);
        TransportResult tr = map_net_result(res);
        if (res.status >= 200 && res.status < 300 && !tr.cancelled) {
            translator->end(sink);
            if (translator->failed()) {
                tr.ok = false;
                tr.error = sanitized(translator->error());
            }
        }
        return tr;
    };
}

} // namespace rasat
