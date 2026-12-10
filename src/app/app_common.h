// Rasat Agent — CLI ve GUI'nin ortak uygulama katmanı (v0.0.3).
// Hedef çözümleme (exe klasörü, .env, ca.pem), bağlantı testi, araç özeti.
// Şef sözleşmesi: imzaları değiştirmek proje kararıdır.
#ifndef RASAT_APP_APP_COMMON_H
#define RASAT_APP_APP_COMMON_H

#include <memory>
#include <string>
#include <vector>

#include "core/agent_loop.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/model_list.h"
#include "platform/net_tls.h"
#include "platform/session_file.h"

namespace rasat {

const char *app_version();         // 0.1.1-beta (tek tanim: app_common.cpp)
std::string app_user_agent();      // rasat/0.1.1-beta (surumden turer)

const unsigned long kAppConnectTimeoutMs = 20000;
const unsigned long kAppIoTimeoutMs = 60000;

// Araç özetleri / onay satırları için üst sınırlar (ekran taşmasın).
const size_t kAppSummaryMaxBytes = 200;
const size_t kAppRawSummaryBytes = 120;

struct Target {
    Config cfg;
    BaseUrl base;
    std::string home;     // exe klasörü (RASAT_HOME)
    std::string ca_path;  // home\ca.pem varsa
    bool ok = false;
    std::string err;
};

// Exe klasörünü bulur, .env + ortamı okur, base URL'yi ayrıştırır. Fail-closed:
// exe klasörü alınamazsa CWD'ye düşülmez.
Target resolve_target();

// v0.1: geçici sağlayıcı/model seçimi (CLI --provider/--model). Config'e yazılmaz.
Target resolve_target(const ConfigOverrides &overrides);

std::string join_path(const std::string &dir, const char *name);

// v1-i18n: dili bir kez cozer ve uygular: --lang (cli_value) >
// RASAT_LANG (ortam) > .env RASAT_LANG > config.yaml language > OS dili.
// Gecersiz deger uyariya yazilir (warning_out, NULL olabilir) ve zincirde
// sonraki gecerli kaynaga dusulur. Donen dil ayni zamanda secili dildir.
Lang detect_and_apply_language(const std::string &home, const std::string &cli_value,
                               std::string *warning_out);
std::string endpoint_path(const BaseUrl &base);  // path_prefix + "/chat/completions"

// Geçerli çalışma klasörü (UTF-8); alınamazsa boş.
std::string current_dir_utf8();

// Araç çağrısı özeti: terminal için "command", dosya araçları için "path"; JSON
// bozuksa ham metnin ilk 120 baytı. Sonuç sanitize_output + 200 bayt.
std::string tool_summary(const std::string &args_json);

// Araç sonucu JSON'undan {ok, error} çıkarır. ok=false ise error doluysa o,
// değilse ham sonucun kısaltılmışı (sanitize + 200 bayt).
bool tool_result_ok(const std::string &result_json, std::string &error_out);

// v0.1: sağlayıcı kaydına göre (kablo/başlık) canlı model listesi. refresh
// true ise 24 saatlik önbellek atlanır. Ağ yoksa/hata varsa önbellek ya da
// sağlayıcının statik listesi döner (kaynak alanı bunu söyler).
ModelListOutcome fetch_provider_models(const Target &t, bool refresh);

// Bağlantı testi (--test net ve GUI "Bağlantıyı Test Et"). use_key=false iken
// kimlik başlığı gönderilmez; 401 TLS'in çalıştığının kanıtıdır.
struct ConnectionCheck {
    NetResult net;
    bool reached = false;   // TLS kuruldu ve HTTP durum satırı geldi
    bool authorized = false; // use_key ise HTTP 200
    std::string summary;    // tek satır Türkçe sonuç (sanitize edilmiş)
};
ConnectionCheck check_connection(const Target &t, bool use_key);

// v0.0.4: CLI ve GUI icin ortak oturum kurulumu. Her yeni oturumda cagrilir:
//  - hafiza (MEMORY.md/USER.md) ve beceri araclarinin evini RASAT_HOME yapar,
//    hafiza snapshot'ini dondurur (oturum boyunca sistem istemi degismez);
//  - SOUL.md + arac notu + calisma ortami + beceri dizini + hafiza ile sistem istemini kurar;
//  - retry beklemesini (Sleep) baglar;
//  - RASAT_HOME\sessions\<16 hex>.jsonl oturum kaydini acar (ui.on_history).
// Uyari/bilgi satirlari notes'a eklenir (kayit acilamazsa oturum yine calisir).
void setup_agent_session(const Target &t, const std::string &cwd_utf8, AgentConfig &cfg,
                         AgentUi &ui, std::vector<std::string> &notes);

// v0.1 r19-O03: yeni oturumun kimliğini de döndürür (GUI kenar çubuğunda etkin
// oturum olarak işaretlemek için). session_id_out NULL olabilir; eski imza bunu
// çağırır (davranış aynı).
void setup_agent_session(const Target &t, const std::string &cwd_utf8, AgentConfig &cfg,
                         AgentUi &ui, std::vector<std::string> &notes,
                         std::string *session_id_out);

// v0.1: oturum yazıcısı durumu (setup_agent_session ve setup_resumed_session ortak).
// Paylaşılan sahiplik: ui.on_history lambası bu nesneyi tutar.
struct SessionWriteState {
    SessionFile file;
    long long seq = 0;   // diske yazılan son satırın seq değeri
    bool failed = false; // yazma hatası: kayıt sessizce durur (oturum sürer)
};

// setup_agent_session'ın dosyadan BAĞIMSIZ kurulumu: hafıza, beceriler, SOUL, araç
// notu, çalışma ortamı ve sistem istemi + retry beklemesi. Sıra ve çıktılar
// setup_agent_session ile aynıdır (davranış değişmez).
void setup_agent_common(const Target &t, const std::string &cwd_utf8, AgentConfig &cfg,
                        std::vector<std::string> &notes);

// ui.on_history'yi verilen oturum dosyasına bağlar: her satır redakte edilir ve
// w->seq + 1 ile yazılır (yeni oturumda 0'dan, sürdürülen oturumda son seq'ten devam).
void bind_session_writer(const Target &t, const std::shared_ptr<SessionWriteState> &w, AgentUi &ui);

} // namespace rasat

#endif
