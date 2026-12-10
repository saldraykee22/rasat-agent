#ifndef RASAT_CORE_CONFIG_H
#define RASAT_CORE_CONFIG_H

#include <map>
#include <utility>
#include <string>
#include <vector>

#include "core/approval.h"

namespace rasat {

struct Config {
    std::string api_key;
    std::string base_url;
    std::string model;
    std::string key_source; // "ortam" / ".env" / ""
    // v0.1: saglayici secimi. Oncelik: RASAT_PROVIDER (ortam) > .env >
    // config.yaml (model.provider/provider) > "opencode-go". Anahtar, o
    // saglayicinin kayitli ortam adlarindan okunur; base_url ve model de
    // saglayici kaydindan turetilir.
    std::string provider;
    std::string provider_source;
    // v0.1 (proje sozlesmesi): dusunme seviyesi; "" = saglayici varsayilani.
    // Kaynak: RASAT_REASONING_EFFORT > .env > config.yaml agent.reasoning_effort (Hermes).
    std::string reasoning_effort; // "ortam" / ".env" / "config.yaml" / "varsayilan"
    // v1-i18n: arayuz dili. Oncelik ( --lang haric, o main'de uygulanir):
    // RASAT_LANG (ortam) > .env RASAT_LANG > config.yaml language > "" (OS).
    // language kanonik koddur ("en"/"tr"); hicbiri gecerli degilse bos kalir ve
    // cagiran OS diline duser. language_invalid_source ilk gecersiz kaynagin
    // etiketidir ("RASAT_LANG" / ".env" / "config.yaml"; yoksa bos).
    std::string language;
    std::string language_source;
    std::string language_invalid_source;
    std::vector<std::string> notes;
    // v0.0.4: RASAT_HOME\config.yaml (Hermes alt kumesi) + RASAT_APPROVAL_MODE.
    // Oncelik: ortam > .env > config.yaml > varsayilan (anahtar yalniz ortam/.env).
    ApprovalMode approval_mode = ApprovalMode::Normal;
    bool memory_enabled = true;
    bool user_profile_enabled = true;
    size_t memory_char_limit = 2200;
    size_t user_char_limit = 1375;
    size_t context_file_max_chars = 20000;
};

struct BaseUrl {
    std::string host;
    int port;
    std::string path_prefix; // "/zen/go/v1" (sonda / yok)
    bool plain;              // v0.1: duz http (yalniz loopback saglayicilarda)
    BaseUrl() : port(443), plain(false) {}
};

// HTTP basligina/degerine girecek metin ASCII yazdirilabilir mi (0x21..0x7E)?
// Bosluk, CR/LF, kontrol karakteri, 0x7F ve >= 0x80 baytlar reddedilir.
bool header_value_safe(const std::string &v);

// https://host[:port][/yol] ayristirir. http://, bosluk ve kontrol karakteri
// iceren URL'ler reddedilir (yalniz TLS; CRLF enjeksiyonu yok).
bool parse_base_url(const std::string &url, BaseUrl &out, std::string &err);

// v0.1: allow_plain_loopback true ise http:// YALNIZ loopback host
// (127.0.0.1 / localhost / [::1]) icin kabul edilir; diger host'larda http
// reddi aynen surer. BaseUrl.plain true olur. https:// her zaman kabul edilir.
bool parse_base_url_for_provider(const std::string &url, bool allow_plain_loopback, BaseUrl &out,
                                 std::string &err);

// Basit .env okuyucu: BOM, "export " oneki, \r ve tirnak toleransli; ${VAR} genisletmesi YOK.
bool read_env_file(const std::string &path, std::map<std::string, std::string> &out,
                   std::string &err);

// .env dosyasinda verilen anahtarlari gunceller (v0.0.3, GUI kurulum penceresi).
// Var olan dosyada KEY= / export KEY= satiri degistirilir, yoksa sona eklenir;
// yorumlar, diger satirlar ve satir sonu bicimi korunur (yeni dosya CRLF).
// Deger CR/LF/NUL iceriyorsa ya da anahtar [A-Z0-9_] disindaysa hicbir sey
// yazilmaz (false). Yazim atomiktir: ayni klasorde gecici dosya + MoveFileExW.
// Degerler hata metnine ya da loga yazilmaz.
bool write_env_values(const std::string &path,
                      const std::vector<std::pair<std::string, std::string> > &values,
                      std::string &err);

// .env yazim yolu ag paylasimi (UNC) ise true; msg'e kullaniciya gosterilecek metin
// yazilir. Dosya sistemine dokunmaz (write_env_values ile ayni normalizasyon kurali).
bool env_path_is_unc(const std::string &path, std::string &msg);

// Anahtar: secili saglayicinin kayitli ortam adlari (ortam > .env); secim
// RASAT_PROVIDER > .env > config.yaml (model.provider) > opencode-go.
Config resolve_config(const std::string &home_dir);

// v0.1: komut satiri/GUI gecici gecersiz kilmalari (config'e yazilmaz).
// Bos alan yok sayilir; dolu alan en yuksek onceliktir.
struct ConfigOverrides {
    std::string provider;
    std::string model;
    std::string base_url;
    // v0.1: --home. Bos ise RASAT_HOME ortami, o da bossa exe yani kullanilir
    // (tek kural: fs_resolve_home). Durum dosyalarinin hepsi bu evdedir.
    std::string home;
};
Config resolve_config(const std::string &home_dir, const ConfigOverrides &overrides);

// v0.1: kalici olmayan sağlayıcı seçimi (slash /provider, GUI sağlayıcı değiştirme).
// Anahtar/base/model o sağlayıcı için resolve_config öncelikleriyle çözülür.
bool resolve_provider_selection(const std::string &home_dir, const std::string &provider_id,
                                const std::string &model_override, Config &cfg,
                                std::string &err);

std::string env_str(const char *name);

} // namespace rasat

#endif
