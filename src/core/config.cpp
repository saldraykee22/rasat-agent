#include "config.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "text.h"
#include "core/i18n.h"
#include "core/provider.h"
#include "core/reasoning.h"
#include "core/yaml_min.h"
#include "platform/fs_win32.h"
#include "platform/winenv.h" // wide_from_utf8

namespace rasat {

namespace {

const char *kDefaultBaseUrl = "https://opencode.ai/zen/go/v1";
const char *kDefaultModel = "deepseek-v4.1-flash";
const char *kDefaultProvider = "opencode-go";

// v1-i18n: dil degeri cozumunun kucuk kopyasi. core/i18n.cpp'ye bagimlilik
// kurmadan (test ikilileri config.cpp'yi i18n'siz linkler) ayni kabul kumesi:
// "en"/"english" -> "en"; "tr"/"turkish"/"turkce"/"türkçe"(UTF-8) -> "tr".
bool parse_lang_code_local(const std::string &raw, std::string &code_out) {
    std::string v = trim(raw);
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] >= 'A' && v[i] <= 'Z')
            v[i] = static_cast<char>(v[i] - 'A' + 'a');
    if (v == "en" || v == "english") {
        code_out = "en";
        return true;
    }
    if (v == "tr" || v == "turkish" || v == "turkce" || v == "t\xC3\xBC" "rk\xC3\xA7" "e") {
        code_out = "tr";
        return true;
    }
    return false;
}

std::string unquote(const std::string &v) {
    if (v.size() >= 2) {
        char a = v[0];
        char b = v[v.size() - 1];
        if ((a == '"' && b == '"') || (a == '\'' && b == '\''))
            return v.substr(1, v.size() - 2);
    }
    return v;
}

} // namespace

bool header_value_safe(const std::string &v) {
    for (size_t i = 0; i < v.size(); ++i) {
        unsigned char c = (unsigned char)v[i];
        // Yalniz ASCII yazdirilabilir (0x21..0x7E). >= 0x80 baytlar (UTF-8 C1
        // CSI/OSC dizileri dahil) basliga/URL'ye girmez.
        if (c <= 0x20 || c >= 0x7F)
            return false;
    }
    return true;
}

std::string env_str(const char *name) {
    const char *v = std::getenv(name);
    if (v == 0)
        return std::string();
    return std::string(v);
}

// v0.0.5: .env icin de boyut tavani. Eski okuyucu sinirsizdi; tavan asilirsa
// fail-closed reddedilir (config.yaml/SOUL.md ile ayni 1 MiB).
const size_t kMaxDotEnvBytes = 1024 * 1024;

bool read_env_file(const std::string &path, std::map<std::string, std::string> &out,
                   std::string &err) {
    std::string data;
    // v0.0.5: reparse denetimi (home_path_free_of_reparse) ile okuma arasindaki
    // TOCTOU penceresi daraltilir: .env tek handle uzerinden dogrulanip okunur,
    // arada reparse noktasina/sert baga cevrilse bile API anahtari okunmaz.
    const std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty()) {
        err = L("could not open: ", "acilamadi: ") + path;
        return false;
    }
    std::string rerr;
    bool too_large = false;
    if (!fs_read_file_checked(wpath, kMaxDotEnvBytes, data, rerr, &too_large)) {
        if (too_large)
            err = L(".env exceeds the size limit (> 1 MiB): ", ".env boyut sinirini asiyor (> 1 MiB): ") + path;
        else
            err = rerr + ": " + path;
        return false;
    }

    size_t pos = 0;
    if (data.size() >= 3 && (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB &&
        (unsigned char)data[2] == 0xBF)
        pos = 3;

    while (pos <= data.size()) {
        size_t nl = data.find('\n', pos);
        std::string line;
        if (nl == std::string::npos) {
            line = data.substr(pos);
            pos = data.size() + 1;
        } else {
            line = data.substr(pos, nl - pos);
            pos = nl + 1;
        }
        line = chomp(line);
        line = trim(line);
        if (line.empty() || line[0] == '#')
            continue;
        if (starts_with(line, "export "))
            line = trim(line.substr(7));
        size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        std::string key = trim(line.substr(0, eq));
        if (key.empty())
            continue;
        out[key] = unquote(trim(line.substr(eq + 1)));
    }
    return true;
}

bool parse_base_url_for_provider(const std::string &url, bool allow_plain_loopback, BaseUrl &out,
                                 std::string &err) {
    out = BaseUrl();
    if (!header_value_safe(url)) {
        err = L("base URL contains whitespace/control characters", "base URL'de bosluk/kontrol karakteri var");
        return false;
    }
    std::string rest;
    if (starts_with(url, "https://")) {
        rest = url.substr(8);
    } else if (starts_with(url, "http://")) {
        if (!allow_plain_loopback) {
            err = L("only https:// is supported (given: ", "yalniz https:// destekleniyor (verilen: ") + url + ")";
            return false;
        }
        rest = url.substr(7);
        out.plain = true;
    } else {
        err = L("base URL must start with https:// (given: ", "base URL https:// ile baslamali (verilen: ") + url + ")";
        return false;
    }
    if (rest.empty()) {
        err = L("base URL has no host", "base URL'de host yok");
        return false;
    }
    // Kullanici bilgisi, sorgu ve parca istek yoluna tasinmaz; sessizce yanlis
    // yol uretmek yerine reddet (fail-closed).
    if (url.find('@') != std::string::npos || url.find('?') != std::string::npos ||
        url.find('#') != std::string::npos) {
        err = L("base URL must not contain '@', '?' or '#' (given: ", "base URL'de '@', '?' veya '#' kabul edilmez (verilen: ") + url + ")";
        return false;
    }
    size_t slash = rest.find('/');
    std::string hostport = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    out.path_prefix = (slash == std::string::npos) ? "" : rest.substr(slash);

    size_t colon = hostport.find(':');
    if (colon != std::string::npos && hostport[0] == '[') {
        // IPv6 literali: [::1]:port. Yalniz düz HTTP döngü kabulünde anlamlıdır;
        // soket katmanı AF_INET kullanır (raporda sınır olarak yazıldı).
        size_t close = hostport.find(']');
        if (close == std::string::npos) {
            err = L("invalid IPv6 host: ", "gecersiz IPv6 host: ") + hostport;
            return false;
        }
        out.host = hostport.substr(1, close - 1);
        if (close + 1 < hostport.size()) {
            if (hostport[close + 1] != ':') {
                err = L("invalid port: ", "gecersiz port: ") + hostport;
                return false;
            }
            std::string p = hostport.substr(close + 2);
            int port = 0;
            bool digits = !p.empty();
            for (size_t i = 0; i < p.size(); ++i) {
                char c = p[i];
                if (c < '0' || c > '9') {
                    digits = false;
                    break;
                }
                if (port <= 65535)
                    port = port * 10 + (c - '0');
            }
            if (!digits || port <= 0 || port > 65535) {
                err = L("invalid port: ", "gecersiz port: ") + p;
                return false;
            }
            out.port = port;
        }
    } else if (colon != std::string::npos) {
        out.host = hostport.substr(0, colon);
        std::string p = hostport.substr(colon + 1);
        int port = 0;
        bool digits = !p.empty();
        for (size_t i = 0; i < p.size(); ++i) {
            char c = p[i];
            if (c < '0' || c > '9') {
                digits = false;
                break;
            }
            if (port <= 65535)
                port = port * 10 + (c - '0');
        }
        if (!digits || port <= 0 || port > 65535) {
            err = L("invalid port: ", "gecersiz port: ") + p;
            return false;
        }
        out.port = port;
    } else {
        out.host = hostport;
    }
    if (out.host.empty()) {
        err = L("base URL has no host", "base URL'de host yok");
        return false;
    }
    if (out.plain) {
        const std::string h = lower_ascii(out.host);
        if (h != "127.0.0.1" && h != "localhost" && h != "::1") {
            err = L("http:// is only accepted for loopback hosts (given: ", "http:// yalniz loopback host icin kabul edilir (verilen: ") + out.host + ")";
            out = BaseUrl();
            return false;
        }
    }
    while (!out.path_prefix.empty() && out.path_prefix[out.path_prefix.size() - 1] == '/')
        out.path_prefix.erase(out.path_prefix.size() - 1);
    return true;
}

bool parse_base_url(const std::string &url, BaseUrl &out, std::string &err) {
    return parse_base_url_for_provider(url, false, out, err);
}

namespace {

// v0.1: config.yaml `agent.reasoning_effort` (Hermes anahtari; hermes_constants.py:
// 1327-1347). TrustedYamlConfig bu alani tasimadigi ve yaml_min basligi bu iscinin
// dosya listesinde olmadigi icin config.yaml AYNI guven sinirindan bir kez daha
// okunur; yalniz bu tek anahtar alinir, hata durumunda bos doner. Boylece anahtar
// yalniz guven denetiminden gecmis dosyadan gelir.
std::string read_yaml_reasoning_effort(const std::string &home_dir) {
    if (home_dir.empty())
        return std::string();
    std::string reason;
    if (!is_trusted_home_dir(home_dir, reason))
        return std::string();
    std::string path = home_dir;
    if (path[path.size() - 1] != '\\' && path[path.size() - 1] != '/')
        path += '\\';
    path += "config.yaml";
    if (!home_path_free_of_reparse(home_dir, path, reason))
        return std::string();
    const std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty())
        return std::string();
    std::string raw;
    std::string rerr;
    bool too_large = false;
    if (!fs_read_file_checked(wpath, kMaxConfigYamlBytes, raw, rerr, &too_large))
        return std::string();
    YamlMinDoc doc;
    parse_yaml_min(raw, doc);
    std::map<std::string, std::string>::const_iterator it = doc.values.find("agent.reasoning_effort");
    if (it == doc.values.end())
        return std::string();
    return trim(it->second);
}

// v0.1: resolve_config ve resolve_provider_selection ayni yolu kullanir.
Config resolve_config_ex(const std::string &home_dir, const std::string &forced_provider,
                         const std::string &forced_model) {
    Config cfg;
    std::map<std::string, std::string> env;
    std::string env_path = home_dir;
    if (!env_path.empty() && env_path[env_path.size() - 1] != '\\' && env_path[env_path.size() - 1] != '/')
        env_path += '\\';
    env_path += ".env";

    std::string err;
    if (home_dir.empty()) {
        cfg.notes.push_back(L("exe folder could not be determined; .env was not read", "exe klasoru belirlenemedi; .env okunmadi"));
    } else {
        // R12-O01: .env, config.yaml/SOUL.md ile ayni guven sinirindan gecer.
        // home guvenilmezse veya home ile .env arasindaki herhangi bir bilesen
        // junction/symlink ise .env HIC okunmaz (fail-closed): aksi halde
        // RASAT_BASE_URL dis bir dosyadan yonlendirilip ortamdaki API anahtari
        // saldirganin ucuna gonderilebilirdi.
        std::string trust_reason;
        bool env_readable = is_trusted_home_dir(home_dir, trust_reason);
        if (env_readable) {
            std::string reparse_reason;
            env_readable = home_path_free_of_reparse(home_dir, env_path, reparse_reason);
            if (!env_readable) {
                trust_reason = reparse_reason.empty() ? std::string("reparse denetimi yapilamadi")
                                                      : reparse_reason;
            }
        }
        if (!env_readable) {
            cfg.notes.push_back(L(".env was not read: ", ".env okunmadi: ") + trust_reason);
        } else {
            // R15: .env dosyasi HIC yoksa (ERROR_FILE_NOT_FOUND/ERROR_PATH_NOT_FOUND)
            // not basilmaz; dosya yoklugu kullaniciya uyari degildir. Denetlenemeyen
            // ya da var olup okunamayan dosyada mevcut not korunur.
            bool env_exists = false;
            bool env_is_dir = false;
            std::string stat_err;
            const std::wstring env_w = wide_from_utf8(env_path);
            if (env_w.empty() || !fs_path_exists(env_w, env_exists, env_is_dir, stat_err))
                env_exists = true; // denetlenemedi: okumayi dene, hata notu kalsin
            if (env_exists && !read_env_file(env_path, env, err))
                cfg.notes.push_back(err);
        }
    }

    // v0.0.4: guvenilir config.yaml YALNIZ exe klasorunden (proje/cwd degil).
    TrustedYamlConfig ycfg;
    if (!home_dir.empty())
        ycfg = load_trusted_config_yaml(home_dir);
    for (size_t i = 0; i < ycfg.notes.size(); ++i)
        cfg.notes.push_back(ycfg.notes[i]);

    // ---------------- v0.1: saglayici secimi -------------------------------
    // Oncelik: RASAT_PROVIDER (ortam) > .env > config.yaml (model.provider /
    // provider) > "opencode-go". Taninmayan kimlik fail-closed olarak
    // opencode-go'ya doner ve note tasir (sessizce yanlis uca gidilmez).
    std::string provider_raw;
    std::string provider_source;
    const std::string env_provider = trim(env_str("RASAT_PROVIDER"));
    std::map<std::string, std::string>::const_iterator pit = env.find("RASAT_PROVIDER");
    if (!forced_provider.empty()) {
        provider_raw = trim(forced_provider);
        provider_source = "komut satiri";
    } else if (!env_provider.empty()) {
        provider_raw = env_provider;
        provider_source = "ortam";
    } else if (pit != env.end() && !trim(pit->second).empty()) {
        provider_raw = trim(pit->second);
        provider_source = ".env";
    } else if (ycfg.has_provider && !trim(ycfg.provider).empty()) {
        provider_raw = trim(ycfg.provider);
        provider_source = "config.yaml";
    } else {
        provider_raw = kDefaultProvider;
        provider_source = "varsayilan";
    }

    const ProviderInfo *provider = find_provider(provider_raw);
    if (provider == 0) {
        cfg.notes.push_back(L("unknown provider: ", "bilinmeyen saglayici: ") + sanitize_output(provider_raw) +
                            L(" (opencode-go was used)", " (opencode-go kullanildi)"));
        provider_raw = kDefaultProvider;
        provider_source = "varsayilan";
        provider = find_provider(provider_raw);
    }
    if (provider == 0)
        return cfg; // kayit bozuksa cagiran "saglayici yok" hatasi verir
    cfg.provider = provider->id;
    cfg.provider_source = provider_source;

    // ---------------- anahtar: saglayicinin ortam adlari -------------------
    // Ortam > .env. config.yaml'dan ANAHTAR OKUNMAZ (mevcut kural). None
    // (lmstudio/ollama yerel) icin anahtar istenmez; anahtar bos kalir.
    {
        std::vector<std::string> names;
        if (!provider->key_env.empty())
            names.push_back(provider->key_env);
        for (size_t i = 0; i < provider->key_env_alt.size(); ++i)
            names.push_back(provider->key_env_alt[i]);
        for (size_t i = 0; i < names.size() && cfg.api_key.empty(); ++i) {
            const std::string &name = names[i];
            const std::string v = env_str(name.c_str());
            if (!v.empty()) {
                if (header_value_safe(v)) {
                    cfg.api_key = v;
                    cfg.key_source = "ortam";
                } else {
                    cfg.notes.push_back(name +
                                        L(" environment variable is invalid: non-ASCII/whitespace/control characters", " ortam degiskeni gecersiz: ASCII disi/bosluk/kontrol karakteri"));
                }
                continue;
            }
            std::map<std::string, std::string>::const_iterator it2 = env.find(name);
            if (it2 != env.end() && !it2->second.empty()) {
                if (header_value_safe(it2->second)) {
                    cfg.api_key = it2->second;
                    cfg.key_source = ".env";
                } else {
                    cfg.notes.push_back(name +
                                        L(" .env value is invalid: non-ASCII/whitespace/control characters", " .env degeri gecersiz: ASCII disi/bosluk/kontrol karakteri"));
                }
            }
        }
    }

    // ---------------- base URL onceligi ------------------------------------
    // saglayici base_url_env (ortam > .env) > RASAT_BASE_URL (ortam > .env) >
    // config.yaml > saglayici kayit varsayilani.
    {
        std::string url;
        if (!provider->base_url_env.empty()) {
            url = trim(env_str(provider->base_url_env.c_str()));
            if (url.empty()) {
                std::map<std::string, std::string>::const_iterator it2 = env.find(provider->base_url_env);
                if (it2 != env.end())
                    url = trim(it2->second);
            }
        }
        if (url.empty()) {
            url = trim(env_str("RASAT_BASE_URL"));
            if (url.empty()) {
                std::map<std::string, std::string>::const_iterator it2 = env.find("RASAT_BASE_URL");
                if (it2 != env.end())
                    url = trim(it2->second);
            }
        }
        if (url.empty() && ycfg.has_base_url)
            url = trim(ycfg.base_url);
        if (url.empty())
            url = provider->base_url;
        cfg.base_url = url.empty() ? std::string(kDefaultBaseUrl) : url;
    }

    // ---------------- model onceligi ---------------------------------------
    {
        std::string model = !forced_model.empty() ? trim(forced_model) : trim(env_str("RASAT_MODEL"));
        if (model.empty()) {
            std::map<std::string, std::string>::const_iterator it2 = env.find("RASAT_MODEL");
            if (it2 != env.end())
                model = trim(it2->second);
        }
        if (model.empty() && ycfg.has_model)
            model = trim(ycfg.model);
        if (model.empty())
            model = provider->default_model.empty() ? std::string(kDefaultModel)
                                                    : provider->default_model;
        cfg.model = model;
    }

    // ---------------- v0.1: dusunme seviyesi -------------------------------
    // Oncelik (proje sozlesmesi): RASAT_REASONING_EFFORT (ortam) > .env >
    // config.yaml `agent.reasoning_effort` > "" (saglayici varsayilani).
    // Gecersiz/desteklenmeyen deger: not + "" (sessizce yanlis seviye gonderilmez).
    {
        std::string raw;
        const std::string env_effort = trim(env_str("RASAT_REASONING_EFFORT"));
        std::map<std::string, std::string>::const_iterator eit = env.find("RASAT_REASONING_EFFORT");
        if (!env_effort.empty()) {
            raw = env_effort;
        } else if (eit != env.end() && !trim(eit->second).empty()) {
            raw = trim(eit->second);
        } else if (ycfg.loaded) {
            raw = read_yaml_reasoning_effort(home_dir);
        }
        if (!raw.empty()) {
            std::string canon;
            std::string rerr;
            if (normalize_effort(*provider, cfg.model, raw, canon, rerr))
                cfg.reasoning_effort = canon;
            else
                cfg.notes.push_back(L("reasoning effort level ignored: ", "dusunme seviyesi yok sayildi: ") + rerr);
        }
    }

    // ---------------- v1-i18n: arayuz dili ----------------------------------
    // Oncelik: RASAT_LANG (ortam) > .env RASAT_LANG > config.yaml language.
    // Gecersiz deger kaynak atlanir (dusecek kaynaktan devam) ve ilk gecersiz
    // kaynak etiketi cfg.language_invalid_source'a yazilir; uyari metnini
    // cagiran (dil artik bilindigi icin) kendi dilinde basar — bu yuzden buraya
    // cfg.notes'a not EKLENMEZ (cift uyari olmaz).
    {
        std::string dotenv_lang;
        std::map<std::string, std::string>::const_iterator lit = env.find("RASAT_LANG");
        if (lit != env.end())
            dotenv_lang = lit->second;
        const std::string raws[3] = {env_str("RASAT_LANG"), dotenv_lang,
                                     ycfg.has_language ? ycfg.language : std::string()};
        const char *srcs[3] = {"ortam", ".env", "config.yaml"};
        const char *labels[3] = {"RASAT_LANG", ".env", "config.yaml"};
        for (int i = 0; i < 3; ++i) {
            if (trim(raws[i]).empty())
                continue;
            std::string code;
            if (parse_lang_code_local(raws[i], code)) {
                cfg.language = code;
                cfg.language_source = srcs[i];
                break;
            }
            if (cfg.language_invalid_source.empty())
                cfg.language_invalid_source = labels[i];
        }
    }

    cfg.approval_mode = resolve_approval_precedence(env_str("RASAT_APPROVAL_MODE"), ycfg,
                                                    ApprovalMode::Normal, cfg.notes);
    cfg.memory_enabled = ycfg.memory_enabled;
    cfg.user_profile_enabled = ycfg.user_profile_enabled;
    cfg.memory_char_limit = ycfg.memory_char_limit;
    cfg.user_char_limit = ycfg.user_char_limit;
    cfg.context_file_max_chars = ycfg.context_file_max_chars;

    return cfg;
}

} // namespace

Config resolve_config(const std::string &home_dir) { return resolve_config_ex(home_dir, "", ""); }

Config resolve_config(const std::string &home_dir, const ConfigOverrides &overrides) {
    return resolve_config_ex(home_dir, overrides.provider, overrides.model);
}

bool resolve_provider_selection(const std::string &home_dir, const std::string &provider_id,
                                const std::string &model_override, Config &cfg,
                                std::string &err) {
    err.clear();
    Config resolved = resolve_config_ex(home_dir, provider_id, model_override);
    const ProviderInfo *wanted = find_provider(provider_id);
    if (wanted == 0) {
        err = L("unknown provider: ", "bilinmeyen saglayici: ") + sanitize_output(provider_id);
        return false;
    }
    if (resolved.provider != wanted->id) {
        err = L("provider could not be selected: ", "saglayici secilemedi: ") + sanitize_output(provider_id);
        return false;
    }
    cfg = resolved;
    return true;
}

namespace {

bool valid_env_key(const std::string &key) {
    if (key.empty())
        return false;
    for (size_t i = 0; i < key.size(); ++i) {
        unsigned char c = (unsigned char)key[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok)
            return false;
    }
    return true;
}

bool valid_env_value(const std::string &val) {
    for (size_t i = 0; i < val.size(); ++i) {
        char c = val[i];
        if (c == '\r' || c == '\n' || c == '\0')
            return false;
    }
    return true;
}

std::string format_env_value(const std::string &val) {
    bool need_quote = false;
    for (size_t i = 0; i < val.size(); ++i) {
        char c = val[i];
        if (c == ' ' || c == '\t' || c == '#') {
            need_quote = true;
            break;
        }
    }
    if (!need_quote && val.size() >= 2) {
        char a = val[0];
        char b = val[val.size() - 1];
        if ((a == '"' && b == '"') || (a == '\'' && b == '\''))
            need_quote = true;
    }
    if (!need_quote)
        return val;
    return "\"" + val + "\"";
}

// read_env_file ile ayni anahtar esleme kurali: bas bosluk toleransli,
// istege bagli "export " oneki, '=' oncesi trim edilmis anahtar.
bool extract_env_key(const std::string &raw_line, std::string &key_out) {
    std::string line = trim(chomp(raw_line));
    if (line.empty() || line[0] == '#')
        return false;
    if (starts_with(line, "export "))
        line = trim(line.substr(7));
    size_t eq = line.find('=');
    if (eq == std::string::npos)
        return false;
    std::string key = trim(line.substr(0, eq));
    if (key.empty())
        return false;
    key_out = key;
    return true;
}

struct EnvLine {
    std::string text;
    std::string eol;
};

const char *unc_write_error() {
    return L("cannot write .env into a folder on a network share (UNC); copy Rasat to a local drive",
             "ag paylasimindaki (UNC) klasore .env yazilamaz; Rasat'i yerel bir surucuye kopyalayin");
}

enum EnvPathResult { kEnvPathOk = 0, kEnvPathUnc = 1, kEnvPathError = 2 };

bool is_drive_absolute(const std::wstring &p) {
    return p.size() >= 3 && ((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) &&
           p[1] == L':' && (p[2] == L'\\' || p[2] == L'/');
}

bool is_sep_w(wchar_t c) { return c == L'\\' || c == L'/'; }

// O-01: .env yazim yolunu normalize eder (dosya sistemine dokunmadan).
// \\?\X:\ onegi, onek soyulunca MAX_PATH altinda kaliyorsa soyulur; goreli ya da
// surucu-goreli yol GetFullPathNameW ile mutlaklastirilir. UNC yollari (\\sunucu\pay,
// \\?\UNC\) bilerek reddedilir (fail-closed), bkz. unc_write_error().
EnvPathResult normalize_env_path(const std::wstring &in, std::wstring &out, std::string &err) {
    out = in;
    err.clear();
    // r8 KC-01: \\?\UNC\ etiketi buyuk/kucuk harf duyarsiz; \\.\ ve //?/ gibi
    // cihaz/ileri bolulu onekler UNC degil, desteklenmeyen yol olarak reddedilir.
    if (in.size() >= 8 && in.compare(0, 4, L"\\\\?\\") == 0 &&
        (in[4] == L'U' || in[4] == L'u') && (in[5] == L'N' || in[5] == L'n') &&
        (in[6] == L'C' || in[6] == L'c') && in[7] == L'\\')
        return kEnvPathUnc;
    if (in.size() >= 4 && is_sep_w(in[0]) && is_sep_w(in[1]) && (in[2] == L'?' || in[2] == L'.') &&
        is_sep_w(in[3]) && in.compare(0, 4, L"\\\\?\\") != 0) {
        err = L("only local drive paths (X:\\...) are supported", "yalniz yerel surucu yollari (X:\\...) desteklenir");
        return kEnvPathError;
    }
    if (in.compare(0, 4, L"\\\\?\\") == 0) {
        std::wstring stripped = in.substr(4);
        if (!is_drive_absolute(stripped)) {
            err = L("only local drive paths (X:\\...) are supported", "yalniz yerel surucu yollari (X:\\...) desteklenir");
            return kEnvPathError;
        }
        if (stripped.size() > (size_t)(MAX_PATH - 1)) {
            err = L("path too long (MAX_PATH limit)", "yol cok uzun (MAX_PATH siniri)");
            return kEnvPathError;
        }
        out = stripped;
    } else if (in.size() >= 2 && is_sep_w(in[0]) && is_sep_w(in[1])) {
        return kEnvPathUnc;  // \\sunucu\pay ve diger \\ onekli ad alanlari
    }

    if (!is_drive_absolute(out)) {
        DWORD cap = MAX_PATH;
        for (int attempt = 0; attempt < 4; ++attempt) {
            std::vector<wchar_t> buf(cap + 1, L'\0');
            DWORD got = GetFullPathNameW(out.c_str(), (DWORD)buf.size(), &buf[0], NULL);
            if (got == 0) {
                err = L("path could not be made absolute", "yol mutlaklastirilamadi");
                return kEnvPathError;
            }
            if (got < buf.size()) {
                out.assign(&buf[0], got);
                break;
            }
            cap = got + 1;
            if (attempt == 3) {
                err = L("path could not be made absolute", "yol mutlaklastirilamadi");
                return kEnvPathError;
            }
        }
        // Calisma klasoru ag paylasimindaysa mutlak yol da UNC olur.
        if (out.size() >= 2 && is_sep_w(out[0]) && is_sep_w(out[1]))
            return kEnvPathUnc;
        if (!is_drive_absolute(out)) {
            err = L("path could not be resolved to a local drive", "yol yerel bir surucuye cozumlenemedi");
            return kEnvPathError;
        }
    }
    return kEnvPathOk;
}

// Islev cikisinda (basari ve hata yollari) gizli degerleri tutan tamponlari sifirlar.
class EnvSecretWipe {
public:
    EnvSecretWipe(std::string &raw, std::string &body, std::string &content,
                  std::vector<EnvLine> &lines, std::vector<EnvLine> &out_lines,
                  std::map<std::string, std::string> &wanted)
        : raw_(raw), body_(body), content_(content), lines_(lines), out_lines_(out_lines),
          wanted_(wanted) {}
    ~EnvSecretWipe() {
        secure_clear(raw_);
        secure_clear(body_);
        secure_clear(content_);
        wipe_lines(lines_);
        wipe_lines(out_lines_);
        for (std::map<std::string, std::string>::iterator it = wanted_.begin();
             it != wanted_.end(); ++it)
            secure_clear(it->second);
    }

private:
    static void wipe_lines(std::vector<EnvLine> &v) {
        for (size_t i = 0; i < v.size(); ++i)
            secure_clear(v[i].text);
    }

    std::string &raw_;
    std::string &body_;
    std::string &content_;
    std::vector<EnvLine> &lines_;
    std::vector<EnvLine> &out_lines_;
    std::map<std::string, std::string> &wanted_;

    EnvSecretWipe(const EnvSecretWipe &);
    EnvSecretWipe &operator=(const EnvSecretWipe &);
};

} // namespace

bool env_path_is_unc(const std::string &path, std::string &msg) {
    msg.clear();
    std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty())
        return false;
    std::wstring norm;
    std::string e;
    if (normalize_env_path(wpath, norm, e) != kEnvPathUnc)
        return false;
    msg = unc_write_error();
    return true;
}

bool write_env_values(const std::string &path,
                      const std::vector<std::pair<std::string, std::string> > &values,
                      std::string &err) {
    err.clear();
    if (path.empty()) {
        err = L("file path cannot be empty", "dosya yolu bos olamaz");
        return false;
    }
    std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty()) {
        err = L("file path is not valid UTF-8", "dosya yolu gecerli UTF-8 degil");
        return false;
    }

    // Gizli degerler tasiyan tamponlar: her cikis yolunda sifirlanir (KC-02).
    std::string raw;
    std::string body;
    std::string content;
    std::vector<EnvLine> lines;
    std::vector<EnvLine> out_lines;
    std::map<std::string, std::string> wanted;
    EnvSecretWipe wipe(raw, body, content, lines, out_lines, wanted);

    // O-01: yolu once normalize et. UNC burada, dosya sistemine dokunmadan reddedilir.
    std::wstring target;
    EnvPathResult pr = normalize_env_path(wpath, target, err);
    if (pr == kEnvPathUnc) {
        err = unc_write_error();
        return false;
    }
    if (pr != kEnvPathOk)
        return false;

    // Once tum girdileri dogrula (fail-closed: gecersiz girdi varsa dosyaya dokunulmaz).
    // Ayni anahtar birden cok verildiyse son deger kazanir, ilk gorulme sirasi korunur.
    std::vector<std::string> order;
    for (size_t i = 0; i < values.size(); ++i) {
        const std::string &k = values[i].first;
        const std::string &v = values[i].second;
        if (!valid_env_key(k)) {
            err = L("invalid .env key (only A-Z, 0-9, _ are accepted)", "gecersiz .env anahtari (yalniz A-Z, 0-9, _ kabul edilir)");
            return false;
        }
        if (!valid_env_value(v)) {
            err = L("invalid .env value (cannot contain a line break or NUL)", "gecersiz .env degeri (satir sonu veya NUL iceremez)");
            return false;
        }
        if (wanted.find(k) == wanted.end())
            order.push_back(k);
        wanted[k] = v;
    }

    bool exists = false;
    bool is_dir = false;
    std::string p_err;
    if (!fs_path_exists(target, exists, is_dir, p_err)) {
        err = p_err;
        return false;
    }
    if (exists && is_dir) {
        err = L("target path is a folder, not a file", "hedef yol bir klasor, dosya degil");
        return false;
    }

    bool has_bom = false;
    std::string eol = "\r\n";

    if (exists) {
        std::string r_err;
        if (!read_file(utf8_from_wide(target), raw, r_err)) {
            err = L("existing .env could not be read", "mevcut .env okunamadi");
            return false;
        }
        size_t pos = 0;
        if (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF &&
            (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF) {
            has_bom = true;
            pos = 3;
        }
        body = raw.substr(pos);
        size_t first_nl = body.find('\n');
        if (first_nl != std::string::npos) {
            if (first_nl > 0 && body[first_nl - 1] == '\r')
                eol = "\r\n";
            else
                eol = "\n";
        }

        size_t i = 0;
        while (i < body.size()) {
            size_t nl = body.find('\n', i);
            EnvLine el;
            if (nl == std::string::npos) {
                el.text = body.substr(i);
                el.eol.clear();
                i = body.size();
            } else if (nl > i && body[nl - 1] == '\r') {
                el.text = body.substr(i, nl - 1 - i);
                el.eol = "\r\n";
                i = nl + 1;
            } else {
                el.text = body.substr(i, nl - i);
                el.eol = "\n";
                i = nl + 1;
            }
            lines.push_back(el);
        }
    }

    // Var olan satirlari isle: ilk eslesme degistirilir, tekrar eden sonraki
    // eslesmeler silinir (read_env_file son satiri okudugu icin tutarlilik).
    std::map<std::string, bool> written_keys;
    out_lines.reserve(lines.size() + order.size());

    for (size_t i = 0; i < lines.size(); ++i) {
        std::string k;
        if (extract_env_key(lines[i].text, k)) {
            std::map<std::string, std::string>::const_iterator it = wanted.find(k);
            if (it != wanted.end()) {
                if (written_keys.find(k) == written_keys.end()) {
                    EnvLine rep;
                    rep.text = k + "=" + format_env_value(it->second);
                    rep.eol = lines[i].eol;
                    out_lines.push_back(rep);
                    written_keys[k] = true;
                }
                continue;
            }
        }
        out_lines.push_back(lines[i]);
    }

    // Dosyada bulunmayan anahtarlari sona ekle.
    for (size_t i = 0; i < order.size(); ++i) {
        const std::string &k = order[i];
        if (written_keys.find(k) != written_keys.end())
            continue;
        if (!out_lines.empty() && out_lines.back().eol.empty())
            out_lines.back().eol = eol;
        EnvLine add;
        add.text = k + "=" + format_env_value(wanted[k]);
        add.eol = eol;
        out_lines.push_back(add);
        written_keys[k] = true;
    }

    if (has_bom)
        content.append("\xEF\xBB\xBF", 3);
    for (size_t i = 0; i < out_lines.size(); ++i) {
        content += out_lines[i].text;
        content += out_lines[i].eol;
    }

    unsigned long long bytes_written = 0;
    std::string w_err;
    // Gizli icerik EnvSecretWipe ile tum cikis yollarinda sifirlanir (KC-02).
    bool ok = fs_write_file_atomic(target, content, bytes_written, w_err);
    if (!ok) {
        err = w_err;
        return false;
    }
    return true;
}

} // namespace rasat
