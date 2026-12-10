// Rasat Agent — sohbet taşıma sözleşmesi (v0.0.2). Sabit sözleşme.
// agent_loop yalnız bu arayüzü bilir; testler sahte taşıma enjekte eder.
#ifndef RASAT_CORE_CHAT_TRANSPORT_H
#define RASAT_CORE_CHAT_TRANSPORT_H

#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include <utility>
#include <vector>

namespace rasat {

struct Config;

// Yanıt gövdesi baytlarını (chunked çözülmüş) sırayla alır. false dönerse akış kesilir.
typedef std::function<bool(const char *data, size_t len)> BodySink;

struct TransportResult {
    bool ok = false;         // 2xx alındı ve gövde akışı hatasız bitti
    int status = 0;          // HTTP durum kodu (bağlantı kurulamadıysa 0)
    bool cancelled = false;  // cancel_flag ile kesildi
    // v0.0.4: yalnız geçici ağ hatalarında true (bağlantı reddi/sıfırlama, zaman
    // aşımı, geçici DNS, yanıt başlığı gelmeden kopma). Eksik/geçersiz API
    // anahtarı, geçersiz base_url, WSAStartup hatası, ca.pem/X.509 hatası ve
    // boyut sınırı aşımı false: bu hatalarda retry ve bekleme yapılmaz.
    bool retryable = false;
    std::string error;       // insan okunur Türkçe hata (ok=false ise)
    std::string error_body;  // 2xx DEĞİLSE gövdenin ilk en çok 64 KiB'ı (sink'e gitmez)
    std::string retry_after; // v0.0.4: yanıttaki Retry-After başlığı (en çok 64 bayt, yoksa boş)
};

// request_json: tam chat/completions gövdesi ("stream":true dahil).
// 2xx yanıtta gövde baytları sink'e akar; 2xx değilse sink çağrılmaz, gövde error_body'ye.
// cancel_flag != 0 olduğunda en geç ~250 ms içinde bağlantı kapatılıp cancelled=true döner.
typedef std::function<TransportResult(const std::string &request_json, const BodySink &sink,
                                      volatile long *cancel_flag)>
    ChatTransport;

// OpenCode Go / OpenAI uyumlu uç için gerçek HTTPS taşıması (net_tls üzerinde).
// Başlıklar: Authorization: Bearer, Content-Type: application/json,
// Accept: text/event-stream, x-opencode-session (oturum başına sabit rastgele 32 hex).
// ca_pem_path boşsa gömülü kökler. Zaman aşımı: bağlantı 15 sn, baytlar arası boşta 120 sn.
ChatTransport make_https_chat_transport(const Config &cfg, const std::string &ca_pem_path);

// ---------------------------------------------------------------- v0.1: kablo yönlendirmesi
//
// Sağlayıcı + model -> kablo (resolve_wire) seçimi istek başına yapılır. Bu
// bölüm saf (ağ yok) tutulur; testler sahte taşımayla URL/başlık/gövdeyi doğrular.
struct ProviderInfo;

struct WireRequest {
    std::string path;  // ör. "/chat/completions", "/responses", "/v1/messages"
    std::vector<std::pair<std::string, std::string> > headers;
    std::string body;      // hedef API gövdesi (ChatCompletions: istek aynen)
    bool plain_http = false;
};

// chat.completions istek gövdesini seçilen kabloya göre yönlendirir.
// - path/headers her zaman doldurulur (çeviri yer tutucu hatası dönse bile),
//   böylece yönlendirme testleri çevirici hazır olmadan da geçerlidir;
// - gövde çevrilemezse false + err (body boş).
// Kimlik başlığı AuthStyle'a göre; x-opencode-session yalnız opencode ailesinde.
bool build_wire_request(const Config &cfg, const ProviderInfo &provider, const std::string &model,
                        const std::string &chat_request_json, const std::string &session_id,
                        WireRequest &out, std::string &err);

// Sağlayıcı kaydına göre istek başına kablo seçen taşıma. ChatCompletions
// mevcut yolu kullanır; AnthropicMessages/Responses istek çevrilir ve yanıt
// akışı StreamTranslator ile chat.completions SSE'ye çevrilir (2xx değilse
// error_body aynen). Yerel sağlayıcılarda (lmstudio/ollama) http yalnız
// loopback hostta kullanılır; başka hostta http reddi sürer.
ChatTransport make_https_provider_transport(const Config &cfg, const std::string &ca_pem_path);

} // namespace rasat

#endif
