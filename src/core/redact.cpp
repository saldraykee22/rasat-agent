// Rasat Agent — gizli değer redaksiyonu (r10 K05) uygulaması.
// Saf katman: <windows.h> yok, dosya erişimi yok, std::regex yok (XP'de libstdc++
// locale_init -> CONDITION_VARIABLE zinciri çekilmesin). Bayt bayt tarama yapılır.
//
// Sözleşme:
//  - Girdi metni değişmez; maskelenmiş KOPYA döner.
//  - Maske metni tırnak/ters bölü/kontrol karakteri içermez; böylece JSON satırı
//    içinde değiştirme yapıldığında çıktı geçerli JSON kalır.
//  - Değer sınırı kesilirken JSON kaçış çiftleri (\" , \\ ...) ortadan bölünmez.
#include "core/redact.h"

#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

#include "cJSON.h"

namespace rasat {

const char *const kRedactedMarker = "[REDACTED]";

namespace {

const size_t kMarkerLen = 10; // "[REDACTED]"
const size_t kMinKnownSecret = 8;
const size_t kMaxFillSkip = 24;  // "Authorization" ile "Bearer" arası dolgu sınırı
const size_t kMaxTokenFill = 8;  // "Bearer" ile token arası dolgu sınırı
const size_t kMinSkToken = 20;   // "sk-" sonrası en az bu kadar anahtar baytı

bool is_ident_char(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

// Tanımlayıcı sınırı. JSON satırında sözcükler "\n", "\t", "\"" gibi kaçışlarla
// ayrılır; kaçış harfi (n/t/r) gerçek bir sözcük harfi sayılmaz.
bool ident_boundary(const std::string &s, size_t i) {
    if (i == 0)
        return true;
    if (!is_ident_char(s[i - 1]))
        return true;
    return i >= 2 && s[i - 2] == '\\';
}

char lower_c(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

bool ieq_at(const std::string &s, size_t pos, const char *lit) {
    for (size_t i = 0; lit[i] != '\0'; ++i) {
        if (pos + i >= s.size())
            return false;
        if (lower_c(s[pos + i]) != lit[i])
            return false;
    }
    return true;
}

// Gizli değer taşıdığı kabul edilen atama adları (.env / set / JSON çıktısı).
// Ad, büyük/küçük harf, '-' / '_' ve camelCase farkı gözetilmeden SÖZCÜKLERE
// ayrılır (r12-O02): "apiKey", "api-key", "API_KEY", "x-api-key", "X-API-Key"
// aynı sözcük dizisine ("api","key") iner; "KEYBOARD" tek sözcük ("keyboard")
// kalır, "monkey" / "tokenizer" / "passage" tek sözcük olduğu için eşleşmez.
// Eşleşme sonek (son sözcük) temellidir, alt dize değil.
// Sözcük listesi: sabit kapasiteli yığın dizi. Sıcak yolda (her atama adayı)
// yığın ayırma yapılmaz.
// r18-K03: kapasite aşıldığında sözcükler YAPIŞTIRILMAZ (r17'de `app`+`password`
// -> `apppassword` birleşmesi 9+ sözcüklü adları tanınmaz hale getiriyordu).
// Kayan pencere son kMaxKeyWords sözcüğü korur; pencereden DÜŞEN sözcük gizli
// sözcükse (ve ardından zararsız metadata sözcüğü gelmiyorsa) `saw_inherent`
// bayrağı kalır — fail-closed: uzun adda gizli sözcük kaybolmaz.
bool is_inherent_secret_word(const std::string &w);
bool is_benign_secret_tail(const std::string &w);
bool is_strong_secret_pair(const std::string &cur, const std::string &nx);
bool is_context_secret_pair(const std::string &cur, const std::string &nx);
bool has_secret_suffix(const std::string &joined);

const size_t kMaxKeyWords = 8;

struct KeyWords {
    std::string w[kMaxKeyWords];
    size_t n;
    bool saw_inherent;
    KeyWords() : n(0), saw_inherent(false) {}
    size_t size() const { return n; }
    bool empty() const { return n == 0; }
    const std::string &operator[](size_t i) const { return w[i]; }
    const std::string &back() const { return w[n - 1]; }
    void add(const std::string &s) {
        if (n < kMaxKeyWords) {
            w[n++] = s;
            return;
        }
        // r20-K02: pencereden düşen sözcük ya da BİTİŞİK ÇİFT kalıcı "güçlü gizli"
        // bayrağı bırakır; 9+ sözcüklü adlarda `api_key`/`auth_token`/`database_url`
        // çiftinin ilk sözcüğü (api, auth, private, access, ssh, database,
        // connection) is_inherent_secret_word DEĞİLDİR ve eskiden kayboluyordu.
        // Sıcak yol: zararsız metadata denetimi yalnız gizli sözcük/çift varsa
        // çağrılır (1 MB tek sözcüklü adlarda ek maliyet yok).
        if (is_inherent_secret_word(w[0]) || has_secret_suffix(w[0]) ||
            is_strong_secret_pair(w[0], w[1]) || is_context_secret_pair(w[0], w[1])) {
            if (!is_benign_secret_tail(w[1]))
                saw_inherent = true; // zararsız sonek (`password_policy_...`): bayrak yok
        }
        for (size_t i = 0; i + 1 < kMaxKeyWords; ++i)
            w[i] = w[i + 1];
        w[kMaxKeyWords - 1] = s;
    }
};

void split_key_words(const std::string &key, KeyWords &words) {
    std::string cur;
    for (size_t i = 0; i < key.size(); ++i) {
        const char c = key[i];
        if (c == '_' || c == '-' || c == ' ' || c == '\t' || c == '.' || c == '/' ||
            c == ':') { // ayırıcı: sözcüğü kapat
            if (!cur.empty()) {
                words.add(cur);
                cur.clear();
            }
            continue;
        }
        // camelCase sınırı: küçük harf/rakamdan büyük harfe geçiş.
        // r14-O01/1: kısaltma + camelCase sınırı — büyük harf dizisinin SON büyük
        // harfi, ardından küçük harf geliyorsa yeni sözcüğe geçer
        // (`DBPassword` -> db,password; `APIKeys` -> api,keys; `SSHKey` -> ssh,key;
        // `ClientIDSecret` -> client,id,secret). Dizinin sonu değilse (KEYBOARD,
        // HTTP) sözcük bölünmez.
        if (c >= 'A' && c <= 'Z' && !cur.empty()) {
            const char prev = key[i - 1];
            const bool prev_lower = (prev >= 'a' && prev <= 'z') || (prev >= '0' && prev <= '9');
            const bool prev_upper = prev >= 'A' && prev <= 'Z';
            const bool next_lower =
                (i + 1 < key.size()) && key[i + 1] >= 'a' && key[i + 1] <= 'z';
            if (prev_lower || (prev_upper && next_lower)) {
                words.add(cur);
                cur.clear();
            }
        }
        cur.push_back(lower_c(c));
    }
    if (!cur.empty())
        words.add(cur);
}

// `relaxed`: ad JSON/tırnaklı biçimde (`"KEY": "..."`) ya da ':' ayırıcısıyla
// göründüyse çıplak adlar da büyük/küçük harf duyarsız eşleşir; '=' biçiminde
// çıplak adlar yalnız tamamen büyük harf (normal metindeki "token = 5" gibi
// ifadeler yanlış pozitif üretmez).
//
// r13-O01/O02 dengesi:
//  - `Authorization` / `Proxy-Authorization` / `Cookie` / `Set-Cookie` /
//    `X-Api-Key` / `X-Auth-Token` gizlidir; bu başlıkların değeri bütünüyle
//    maskelenir.
//  - Çoğul biçimler sözcük dizisi temellidir: `api_keys`, `access_tokens`,
//    `db_passwords`, `client_secrets`; `max_tokens` / `prompt_tokens` korunur.
//  - `password`/`passwd`/`secret`/`apikey` herhangi bir sözcük konumunda
//    (`api_key_v2`, `password_hash`, `db_password_old`) adı gizli yapar.
//  - `key`/`token`/`pwd` son sözcüğü TEK BAŞINA yetmez: önceki sözcük güvenlik
//    bağlamlı olmalı (`primary_key`, `sort_key`, `next_page_token`, `current_pwd`
//    maskelenmez).

// Tek başına (önceki sözcüğe bakılmadan) sır taşıdığı kesin sözcükler. `pwd`
// burada DEĞİL: `current_pwd` / `old_pwd` gibi dizin bağlamı korunur (r13-O02).
bool is_inherent_secret_word(const std::string &w) {
    // Sıcak yol (r18-O01): listedeki sözcüklerin hepsi p/s/a/c/d/j/b ile
    // başlar; sıradan metin sözcükleri tek karşılaştırmayla elenir.
    if (w.empty())
        return false;
    const char c0 = w[0];
    if (c0 != 'p' && c0 != 's' && c0 != 'a' && c0 != 'c' && c0 != 'd' && c0 != 'j' &&
        c0 != 'b')
        return false;
    return w == "password" || w == "passwd" || w == "secret" || w == "apikey" ||
           w == "privatekey" || w == "passwords" || w == "secrets" ||
           w == "authorization" || w == "cookie" || w == "cookies" || w == "credential" ||
           w == "credentials" ||
           // r14-O01/2: gerçekçi sır sözcükleri. `passphrase` yan yana geçen
           // "pass"+"phrase" değildir, sözcük tek parçadır; `jwt` tek başına da
           // ({"jwt": "..."}) anahtar adı olarak sırdır. `bearer` anahtar adı
           // olarak geçtiğinde değeri kimlik bilgisidir.
           w == "passphrase" || w == "passphrases" || w == "jwt" || w == "jwts" ||
           w == "bearer" ||
           // r14-O01/2: bağlantı dizeleri tek başına sır taşır (içinde parola
           // bulunur); `connection_string` / `database_url` sözcük çifti olarak
           // has_strong_secret_signal içinde ele alınır.
           w == "dsn" || w == "connectionstring" || w == "databaseurl" ||
           // r16-O02: ayırıcısız büyük harf birleşik adlar (JSON anahtarı ya da
           // ':' ayırıcısıyla) tek sözcük kalır; adı kendisi sırdır.
           w == "dbpassword" || w == "sshkey" || w == "apitoken" || w == "authtoken" ||
           w == "accesstoken" || w == "clientsecret" || w == "secretkey";
}

// Önceki sözcük güvenlik bağlamlıysa sır sayılan sonekler (çoğullar dahil).
bool is_context_suffix(const std::string &w) {
    // Sıcak yol (r18-O01): yalnız k/t/p ile başlayan sözcükler bu kümede.
    if (w.empty())
        return false;
    const char c0 = w[0];
    if (c0 != 'k' && c0 != 't' && c0 != 'p')
        return false;
    return w == "key" || w == "token" || w == "pwd" || w == "keys" || w == "tokens" ||
           w == "pwds" ||
           // r14-O01/2: `db_pass`, `smtp_pass`, `mysql_pass` ... — `pass` tek
           // başına bayrak DEĞİL (bypass / compass / `pass: hunter2` korunur).
           w == "pass";
}

// Sır sözcüğünden SONRA gelen zararsız nitelik sözcükleri: `passwd_policy`,
// `password_rotation`, `secret_length` gibi metadata adları sır değildir.
bool is_benign_secret_tail(const std::string &w) {
    return w == "policy" || w == "policies" || w == "rule" || w == "rules" ||
           w == "rotation" || w == "strength" || w == "length" || w == "requirements" ||
           w == "requirement" || w == "complexity" || w == "hint" || w == "hints" ||
           w == "advice" || w == "guidance" || w == "prompt" || w == "prompts" ||
           w == "description" || w == "label" || w == "name" || w == "type" || w == "count" ||
           w == "status" || w == "expiry" || w == "expiration" || w == "age" || w == "chars" ||
           // r14-O01/2: JWT/passphrase METADATA adları sır değildir
           // (`jwt_algorithm`, `jwt_issuer`, `passphrase_format`).
           w == "algorithm" || w == "alg" || w == "decode" || w == "decoder" ||
           w == "issuer" || w == "audience" || w == "claims" || w == "ttl" ||
           w == "lifetime" || w == "format" || w == "version" || w == "signing";
}

// Güvenlik bağlamlı önek sözcükleri: son sözcüğü `key` / `token` / `pwd` olan
// adın gizli sayılması için önceki sözcük bu kümeden olmalı. Liste bilinçli
// olarak GENİŞ: `sort`/`cache`/`partition`/`public`/`shortcut`/`page`/`stop`
// gibi zararsız önekler DIŞARIDA (r13-O02).
const char *const kSecurityPrefixes[] = {
    "api",      "apikey",  "access",   "secret",  "private",   "priv",      "auth",
    "authorization", "authentication", "session", "refresh",  "bearer",    "client",
    "signing",  "signature", "encryption", "encrypt", "crypto", "hmac",     "jwt",
    "oauth",    "token",   "password", "passwd",  "credential", "creds",    "identity",
    "id",       "master",  "admin",    "root",    "superuser", "db",        "database",
    "sql",      "aws",     "gcp",      "azure",   "openai",    "anthropic", "opencode",
    "deepseek", "gemini",  "github",   "gitlab",  "gh",        "hf",        "stripe",
    "slack",    "discord", "telegram", "x",       "license",   "ssh",       "user",
    "login",    "account", "service",  "system",  "app",       "webhook",   "smtp",
    "ftp",      "proxy",   "wifi",     "wireless", "router",   "otp",       "pin",
    "datasource",
    "salt",     "nonce",   "vault",    "keystore", "reset",    "verify",    "verification",
    // r14-O01/2: veritabanı bağlamı (`mysql_pass`, `pg_pass`, `redis_pass`).
    "mysql",    "pg",      "postgres", "redis",
    // r16-O02: rakamlı kısaltmalar (`OAUTH2Token` -> oauth2,token; `S3Key` ->
    // s3,key). r17-O01/3: `K8SToken` -> k8s + token.
    "oauth2",   "s3",      "k8s",
};

bool is_security_prefix(const std::string &w) {
    const size_t n = sizeof(kSecurityPrefixes) / sizeof(kSecurityPrefixes[0]);
    for (size_t i = 0; i < n; ++i)
        if (w == kSecurityPrefixes[i])
            return true;
    return false;
}

// Güvenlik öneki + bağlam soneki (`github_token_prod`, `db_pass_primary`).
// `next_page` / `stop` / `current` gibi zararsız önekler bu kümede yoktur.
bool is_context_secret_pair(const std::string &cur, const std::string &nx) {
    return is_context_suffix(nx) && is_security_prefix(cur);
}

// r17-O01/3: ayırıcısız birleşik adların sonek kuralı. Ad (küçük harfe indirgenmiş,
// ayırıcıları atılmış) şu soneklerden biriyle BİTİYORSA ve sonekten ÖNCEKİ bölüm
// güvenlik bağlamlı bir önekse ad sır taşır: PGPASSWORD, MYSQLPASSWORD,
// REDISPASSWORD, JWTSECRET, APISECRET, GITHUBTOKEN, K8SToken, S3AccessKey,
// SSHPrivateKey. Önek güvenlik bağlamlı değilse ad korunur: `next_page_token`,
// `stop_token`, `current_pwd`, `pad_token` yanlış pozitif üretmez. Sözcük bütünü
// bilinen yanlış pozitifse (TOKENIZER, KEYBOARD, PASSPORT) kural uygulanmaz.
const char *const kSecretSuffixes[] = {"password", "passwd", "pwd",        "secret",
                                       "apikey",   "token",  "privatekey", "accesskey"};

bool ends_with(const std::string &s, const char *suffix) {
    const size_t n = std::strlen(suffix);
    return s.size() > n && s.compare(s.size() - n, n, suffix) == 0;
}

bool is_secret_suffix_false_positive(const std::string &joined) {
    const char *const kFp[] = {"tokenizer", "tokenizers", "keyboard", "keyboards",
                               "passport",  "passports",  "secretary"};
    const size_t n = sizeof(kFp) / sizeof(kFp[0]);
    for (size_t i = 0; i < n; ++i)
        if (joined == kFp[i])
            return true;
    return false;
}

bool has_secret_suffix(const std::string &joined) {
    if (is_secret_suffix_false_positive(joined))
        return false;
    const size_t n = sizeof(kSecretSuffixes) / sizeof(kSecretSuffixes[0]);
    for (size_t i = 0; i < n; ++i) {
        if (!ends_with(joined, kSecretSuffixes[i]))
            continue;
        // r18-O02: `password`/`passwd`/`secret`/`apikey`/`privatekey`/`accesskey`
        // sonekleri doğası gereği sır taşır; bunlarda güvenlik öneki ARANMAZ
        // (MONGOPASSWORD, DOCKERPASSWORD, SENDGRIDAPIKEY, MYAPPSECRET ...).
        // `pwd`/`token` için önek kuralı korunur: `next_page_token`, `current_pwd`
        // hâlâ korunur (yanlış pozitif sınırı).
        const char *suf = kSecretSuffixes[i];
        if (std::strcmp(suf, "pwd") != 0 && std::strcmp(suf, "token") != 0)
            return true;
        const std::string prefix = joined.substr(0, joined.size() - std::strlen(suf));
        if (is_security_prefix(prefix))
            return true;
    }
    return false;
}

// Çok sözcüklü anahtar (r17-K01/1: `User Password=`, `DB Pwd=`) yalnız ARDINDAN
// gelen sözcük sır sözcüğü olabilecekse birleştirilir. Sıradan metin
// ("note: hello world") anahtar sanılmaz; sıcak yolda gereksiz `joined`
// ayırması ve tarama yapılmaz (r18-O01 performans).
bool word_can_make_secret_tail(const std::string &w) {
    std::string low;
    low.reserve(w.size());
    for (size_t i = 0; i < w.size(); ++i)
        low.push_back(lower_c(w[i]));
    return is_inherent_secret_word(low) || is_context_suffix(low) || low == "header" ||
           low == "headers" || low == "string" || low == "strings" || low == "url" ||
           low == "urls" || has_secret_suffix(low);
}

// '=' biçiminde tek sözcüklü adın sır sayılması için tamamen büyük harf olması
// gerekir (metindeki "token = 5" ifadesi yanlış pozitif üretmez). r16-O02:
// ayırıcısız büyük harf birleşik adlar da burada listelenir.
bool key_is_upper_secret_name(const std::string &key) {
    const char *const kUpper[] = {"PASSWORD",   "PASSWD",       "PWD",           "TOKEN",
                                  "SECRET",     "APIKEY",       "PRIVATEKEY",    "AUTHORIZATION",
                                  "COOKIE",     "PASSPHRASE",   "PASSPHRASES",   "JWT",
                                  "JWTS",       "CREDENTIAL",   "CREDENTIALS",   "BEARER",
                                  "DBPASSWORD", "SSHKEY",       "APITOKEN",      "AUTHTOKEN",
                                  "ACCESSTOKEN", "CLIENTSECRET", "SECRETKEY"};
    const size_t n = sizeof(kUpper) / sizeof(kUpper[0]);
    for (size_t i = 0; i < n; ++i)
        if (key == kUpper[i])
            return true;
    return false;
}

// '=' biçiminde büyük/küçük harf farkı gözetilmeden sır sayılan tek sözcüklü
// adlar (r16-K03): `DSN=`, `ConnectionString=`, `databaseUrl=` ... Bu adlar
// yalnız başına sır taşır; `token = 5` gibi ifadeler etkilenmez.
bool key_is_always_secret_name(const std::string &w) {
    return w == "dsn" || w == "connectionstring" || w == "databaseurl";
}

// r17-O01/4: tek sözcüklü çıplak ad (`Password=`, `password=`, `Pwd=`,
// `Secret=`, `Token=`) satır başında ya da boşluktan sonra yazıldığında ve
// değeri tek belirteç olduğunda sır sayılır (karma/küçük harf farkı gözetilmez).
// `token = 5 in the docs` gibi düz metin cümleleri değeri boşluk içerdiği için
// korunur. Karşılaştırma sözcük ayırmadan yapılır (sıcak yol: performans).
bool key_ieq(const std::string &key, const char *lit) {
    size_t i = 0;
    for (; lit[i] != '\0'; ++i) {
        if (i >= key.size() || lower_c(key[i]) != lit[i])
            return false;
    }
    return i == key.size();
}

bool is_bare_secret_key_name(const std::string &key) {
    return key_ieq(key, "password") || key_ieq(key, "passwd") || key_ieq(key, "pwd") ||
           key_ieq(key, "secret") || key_ieq(key, "token") || key_ieq(key, "apikey") ||
           key_ieq(key, "passphrase") || key_ieq(key, "jwt") || key_ieq(key, "privatekey") ||
           key_ieq(key, "accesskey") || key_ieq(key, "credential") ||
           key_ieq(key, "credentials");
}

// r18-O02: çıplak adın değeri çok sözcüklü de olsa sırdır (`Password=ProdDbPass99
// Port=5432`, `password=ProdDbPass99 # production db`). r20-U01: `pwd` de burada:
// `Pwd=ProdDbPass99 Port=5432` penceresi maskelenmeli; kabuk `PWD=/yol` istisnası
// (value_is_path) korunur. `token` burada DEĞİL: `token = 5 in the docs` düz metni
// korunur.
bool is_bare_password_family(const std::string &key) {
    return key_ieq(key, "password") || key_ieq(key, "passwd") || key_ieq(key, "pwd") ||
           key_ieq(key, "secret") || key_ieq(key, "apikey") || key_ieq(key, "passphrase") ||
           key_ieq(key, "jwt") || key_ieq(key, "privatekey") || key_ieq(key, "accesskey") ||
           key_ieq(key, "credential") || key_ieq(key, "credentials");
}

// Sözcük konumundan bağımsız güçlü sır işaretleri (r13-O01/2): `password`,
// `passwd`, `secret`, `apikey` herhangi bir konumda; `api|private|access`+`key`
// ve `auth`+`token` bitişik çiftleri (`api_key_v2`, `auth_token_old`).
// r20-K02: çift kuralı tek yerde (`is_strong_secret_pair`) tutulur; kayan pencere
// sözcüğü düşürürken de aynı kural kullanılır, böylece uzun adlarda çift kaybolmaz.
bool is_strong_secret_pair(const std::string &cur, const std::string &nx) {
    if (nx == "key" || nx == "keys") {
        return cur == "api" || cur == "private" || cur == "access" || cur == "signing" ||
               cur == "encryption" || cur == "master" || cur == "client" || cur == "ssh";
    }
    if (nx == "token" || nx == "tokens") {
        return cur == "auth" || cur == "access" || cur == "refresh" || cur == "bearer" ||
               cur == "session" || cur == "id" || cur == "csrf" || cur == "xsrf";
    }
    // r14-O01/4: `auth_header` / `api_header` — başlık adı sır değer taşır
    // (değeri `Authorization: Bearer ...` ya da belirteç olur).
    if (nx == "header" || nx == "headers") {
        return cur == "auth" || cur == "authorization" || cur == "authentication" ||
               cur == "proxy" || cur == "api";
    }
    // r14-O01/2: bağlantı dizesi adları (`connection_string`, `database_url`)
    // değeri olduğu gibi sırdır.
    return (cur == "connection" && (nx == "string" || nx == "strings")) ||
           (cur == "database" && (nx == "url" || nx == "urls"));
}

bool has_strong_secret_signal(const KeyWords &w) {
    // r18-K03: pencereden düşen gizli sözcük/çift bayrağı (uzun adlarda kaybolmaz).
    if (w.saw_inherent)
        return true;
    for (size_t i = 0; i < w.size(); ++i) {
        if (is_inherent_secret_word(w[i]) || has_secret_suffix(w[i])) {
            if (i + 1 < w.size() && is_benign_secret_tail(w[i + 1]))
                continue;
            return true;
        }
        if (i + 1 >= w.size())
            continue;
        if (is_strong_secret_pair(w[i], w[i + 1]) ||
            is_context_secret_pair(w[i], w[i + 1]))
            return true;
    }
    return false;
}

// Düz metinde boşlukla birleştirilen ad için dar kural. Genel `x token` /
// `user pwd` bağlam çifti burada KASITLI olarak yok: prose ve Unix PWD yolu
// yanlış pozitifleri korunur. Gerçek sır çiftleri ve doğası gereği sır olan
// sözcükler (`API Key`, `Auth Token`, `DB/User Password`) kabul edilir.
bool is_explicit_multiword_secret(const std::string &key) {
    KeyWords w;
    split_key_words(key, w);
    for (size_t i = 0; i < w.size(); ++i) {
        if ((is_inherent_secret_word(w[i]) || has_secret_suffix(w[i])) &&
            !(i + 1 < w.size() && is_benign_secret_tail(w[i + 1])))
            return true;
        if (i + 1 < w.size() && is_strong_secret_pair(w[i], w[i + 1]))
            return true;
    }
    return false;
}

// `conn_list`: atama ';' ile ayrılmış ODBC/ADO bağlantı dizesi listesinin
// parçasıysa (`...;Uid=sa;Pwd=X;`) `Pwd`/`Password`/`pwd` gibi tek sözcüklü
// bağlam sonekleri de sır sayılır (r16-K03).
bool is_secret_key(const std::string &key, bool relaxed, bool conn_list = false) {
    if (key.empty())
        return false;
    KeyWords w;
    split_key_words(key, w);
    if (w.empty())
        return false;

    // Çıplak (tek sözcük) adlar: `"token": ...`, `PASSWORD=...`.
    // `key` tek başına sır değildir (`key: value` korunur); "KEYBOARD" /
    // "monkey" / "tokenizer" / "passage" tek sözcük olduğu için eşleşmez.
    if (w.size() == 1) {
        const std::string &only = w[0];
        // r17-O01/3: PGPASSWORD / JWTSECRET / GITHUBTOKEN ... (ayırıcısız sonek).
        if (has_secret_suffix(only))
            return true;
        if (!is_inherent_secret_word(only) && only != "token" && only != "pwd")
            return false;
        if (relaxed)
            return true;
        // r16-K03: DSN ailesi '=' biçiminde de büyük/küçük harf duyarsızdır.
        if (key_is_always_secret_name(only))
            return true;
        // r16-K03: bağlantı dizesi listesindeki `Pwd=` / `Password=` değeri.
        if (conn_list && (only == "pwd" || is_inherent_secret_word(only)))
            return true;
        return key_is_upper_secret_name(key);
    }

    // Authorization / Proxy-Authorization / Set-Cookie / X-Api-Key / X-Auth-Token
    // ailesi (r13-O01/1): "authorization" ve "cookie" HER konumda sır sözcüğüdür
    // (aşağıdaki güçlü işaret kuralı); `*_key` / `*_token` sonekleri ise güvenlik
    // bağlamlı öneki ister (X-Api-Key -> api + key).
    const std::string &last = w.back();

    // Sözcük konumundan bağımsız güçlü işaretler.
    if (has_strong_secret_signal(w))
        return true;

    // r17-O01/3: ayırıcısız birleşik adlar (K8SToken -> k8s + token,
    // S3AccessKey -> s3 + accesskey, MYSQL_PASSWORD -> mysqlpassword).
    {
        std::string joined;
        joined.reserve(key.size());
        for (size_t i = 0; i < w.size(); ++i)
            joined += w[i];
        if (has_secret_suffix(joined))
            return true;
    }

    // `key`/`token`/`pwd` son sözcüğü TEK BAŞINA yetmez (r13-O02): önceki
    // sözcük güvenlik bağlamlı olmalı (`api_keys`, `session_tokens`, `user_pwd`).
    if (is_context_suffix(last) && is_security_prefix(w[w.size() - 2]))
        return true;

    return false;
}

// Metnin JSON dizesi içinde kaçışlı biçimini üretir (cJSON ile aynı kurallar).
std::string json_escape_for_match(const std::string &s) {
    static const char *hex = "0123456789abcdef";
    std::string out;
    out.reserve(s.size() + 8);
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                out += "\\u00";
                out.push_back(hex[(c >> 4) & 0xF]);
                out.push_back(hex[c & 0xF]);
            } else {
                out.push_back((char)c);
            }
        }
    }
    return out;
}

std::string replace_all(const std::string &text, const std::string &needle, const char *repl) {
    if (needle.empty())
        return text;
    std::string out;
    out.reserve(text.size());
    const size_t rlen = std::string(repl).size();
    (void)rlen;
    size_t i = 0;
    while (i < text.size()) {
        const size_t hit = text.find(needle, i);
        if (hit == std::string::npos) {
            out.append(text, i, std::string::npos);
            break;
        }
        out.append(text, i, hit - i);
        out.append(repl);
        i = hit + needle.size();
    }
    return out;
}

// Token/satır sonu baytı mı? (değerleri burada kesilir)
bool is_value_terminator(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '"' || c == '\'' ||
           c == ',' || c == ';' || c == '}' || c == ']' || c == ')' || c == '>' || c == '<' ||
           c == '|' || c == '&' || c == '`';
}

bool quote_ends_json_string(const std::string &s, size_t k);

// Kapanış tırnağı gerçek bir değer sonu mu? Boş tırnak öneki, POSIX `'\''`,
// PowerShell `""`/`''`, bash bitişik dize ve ODBC kuyruğu değer sonu SAYILMAZ.
// Sondaki birleşik ayırıcılar korunur; şüpheli kapanışta ileri tarama sürer.
// `multiline`: çok satırlı değerde kapanış sonrası boşluk + tırnaksız komut/env
// kuyruğu (`node app.js`, `OTHER=1`) da gerçek kapanış sayılır (R23-K03).
bool quoted_close_delim(const std::string &s, size_t p) {
    const size_t n = s.size();
    if (p >= n)
        return true;
    const char c = s[p];
    if (c == '\r' || c == '\n' || c == ';' || c == ',' || c == '}' || c == ']' ||
        c == '#' || c == '&' || c == '|' || c == ')' || c == '>' || c == '<')
        return true;
    if (c == '/' && p + 1 < n && s[p + 1] == '/')
        return true; // `// yorum`
    return c == '"' && quote_ends_json_string(s, p);
}

bool quoted_close_is_value_end(const std::string &s, size_t pos, size_t qlen,
                               bool multiline = false) {
    const size_t n = s.size();
    const size_t p = pos + qlen;
    if (quoted_close_delim(s, p))
        return true;
    // JSON/kabuk kapanışından sonraki boşluk sayısı değeri değiştirmez. Bash'in
    // `"a" 'b'` birleştirmesi tek satırda değer sonu değildir.
    // r22-K02 / r23-K03: satır içi yorum (`#`, `//`), yönlendirme (`>`, `<`),
    // `&&`/`|` zinciri, `)` ve çok satırda boşluk + tırnaksız komut/env kuyruğu
    // gerçek kapanışı doğrular.
    size_t q = p;
    while (q < n && (s[q] == ' ' || s[q] == '\t'))
        ++q;
    if (quoted_close_delim(s, q))
        return true;
    if (multiline && q > p && s[q] != '"' && s[q] != '\'' &&
        !(s[q] == '\\' && q + 1 < n && s[q + 1] == '"'))
        return true;
    return false;
}

// YAML `|`/`>` ya da boş değer sonrasındaki girintili satırların sonunu bulur.
// Yalnız ileri gider; girintisiz sonraki anahtar/satır korunur.
size_t yaml_indented_value_end(const std::string &s, size_t first_newline) {
    const size_t n = s.size();
    size_t p = first_newline;
    if (p < n && s[p] == '\r')
        ++p;
    if (p < n && s[p] == '\n')
        ++p;
    size_t end = first_newline;
    while (p < n) {
        // Boş satır bloğu hemen kapatmaz; ardından yine girintili satır gelirse
        // önceki içerikle birlikte maskelenir. Girintisiz ilk gerçek satır ise
        // her zaman blok dışıdır ve korunur (r22-K02).
        size_t q = p;
        while (q < n && (s[q] == ' ' || s[q] == '\t'))
            ++q;
        if (q < n && s[q] != '\r' && s[q] != '\n') {
            if (q == p)
                break;
            size_t line_end = q;
            while (line_end < n && s[line_end] != '\r' && s[line_end] != '\n')
                ++line_end;
            end = line_end;
            p = line_end;
        } else {
            p = q;
        }
        if (p < n && s[p] == '\r')
            ++p;
        if (p < n && s[p] == '\n')
            ++p;
    }
    return end;
}

// i: değerin ilk baytı. Dönüş kapanış tırnağı HARİÇ değer sonudur. Kapanış
// tırnağına körü körüne güvenilmez; kaçış/boş tırnak/çok satır şüphesinde aynı
// ileri tarama gerçek yapısal sona kadar sürer (r21-K02). Geri tarama yoktur.
size_t find_value_end(const std::string &s, size_t i, size_t &value_start, bool leaf,
                      bool conn_list, bool stop_on_ws, bool &hit_ws, bool &quoted_value) {
    const size_t n = s.size();
    size_t qlen = 0;
    char quote = 0;
    if (s[i] == '"' || s[i] == '\'') {
        qlen = 1;
        quote = s[i];
        if (i + 2 < n && s[i + 1] == quote && s[i + 2] == quote)
            qlen = 3; // TOML/YAML üçlü tırnak: açılışın 2. ve 3. tırnağı kapanış değildir
    } else if (s[i] == '\\' && i + 1 < n && s[i + 1] == '"') {
        qlen = 2;
        quote = '"';
    }
    if (qlen == 0) {
        const bool stop_at_semi = conn_list && s[i] != '{';
        size_t j = i;
        while (j < n) {
            const char c = s[j];
            if (c == '\\' && j + 1 < n && (s[j + 1] == '\n' || s[j + 1] == '\r')) {
                // Kabuk satır devamı: ikinci satır da aynı sırrın parçasıdır.
                j += 2;
                if (s[j - 1] == '\r' && j < n && s[j] == '\n')
                    ++j;
                continue;
            }
            if (c == '\n' || c == '\r')
                break;
            if (stop_on_ws && (c == ' ' || c == '\t')) {
                hit_ws = true;
                break;
            }
            if (c == '"' && !leaf && quote_ends_json_string(s, j))
                break;
            if (c == ';' && stop_at_semi)
                break;
            if (!leaf && c == '\\' && j + 1 < n) {
                const char nx = s[j + 1];
                if (nx == 'n' || nx == 'r')
                    break;
                if (nx == '\\' && j + 2 < n && (s[j + 2] == 'n' || s[j + 2] == 'r'))
                    break;
                j += 2;
                continue;
            }
            ++j;
        }
        value_start = i;
        if (j < n && (s[j] == '\n' || s[j] == '\r')) {
            bool block = j == i || s[i] == '#'; // boş değer / yalnız başlık yorumu
            if (j > i && (s[i] == '|' || s[i] == '>')) {
                block = true;
                for (size_t p = i + 1; p < j; ++p) {
                    const char c = s[p];
                    if (c == '#')
                        break; // `| # prod`: satırın kalanı YAML yorumudur
                    if (c != ' ' && c != '\t' && c != '|' && c != '>' && c != '-' && c != '+' &&
                        (c < '0' || c > '9')) {
                        block = false;
                        break;
                    }
                }
            }
            if (block) {
                const size_t bend = yaml_indented_value_end(s, j);
                if (bend != j)
                    return bend;
            }
        }
        return j;
    }

    quoted_value = true;
    value_start = i + qlen;
    size_t j = value_start;
    size_t first_newline = std::string::npos;
    while (j < n) {
        if (s[j] == '\n' || s[j] == '\r') {
            if (first_newline == std::string::npos)
                first_newline = j;
            ++j;
            continue;
        }
        const bool ml = first_newline != std::string::npos;
        if (qlen == 3) {
            if (s[j] == quote && j + 2 < n && s[j + 1] == quote && s[j + 2] == quote) {
                if (quoted_close_is_value_end(s, j, 3, ml)) {
                    // `"""""",secret`: boşluksuz bitişik kuyrukta boş üçlü tırnak
                    // öneki değerin sonu değildir; boşluk/yorum sonrası gerçek
                    // boş değerdir.
                    if (j == value_start && j + 3 < n && s[j + 3] != '\r' &&
                        s[j + 3] != '\n' && s[j + 3] != ' ' && s[j + 3] != '\t' &&
                        s[j + 3] != '#' && (leaf || !quote_ends_json_string(s, j))) {
                        j += 3;
                        continue;
                    }
                    return j;
                }
                j += 3;
                continue;
            }
            if (s[j] == '\\' && j + 1 < n) {
                j += 2;
                continue;
            }
            ++j;
            continue;
        }
        if (qlen == 2) {
            if (s[j] == '\\' && j + 1 < n) {
                if (s[j + 1] == quote) {
                    if (quoted_close_is_value_end(s, j, 2, ml)) {
                        if (j == value_start && j + 2 < n && s[j + 2] != '\r' &&
                            s[j + 2] != '\n' && s[j + 2] != ' ' && s[j + 2] != '\t' &&
                            s[j + 2] != '#' &&
                            (leaf || j + 1 >= n || !quote_ends_json_string(s, j + 1))) {
                            j += 2;
                            continue;
                        }
                        return j;
                    }
                    j += 2;
                    continue;
                }
                j += 2;
                continue;
            }
            if (s[j] == '"' && quote_ends_json_string(s, j))
                return j; // dış ham JSON dizesinin kapanışı
            ++j;
            continue;
        }
        // POSIX `'my'\''devam'`: dört baytın tamamı değer içi kaçıştır;
        // sondaki yeniden-açılış tırnağı kapanış sanılırsa sır düz kalır.
        if (quote == '\'' && s[j] == '\'' && j + 3 < n && s[j + 1] == '\\' &&
            s[j + 2] == '\'' && s[j + 3] == '\'') {
            j += 4;
            continue;
        }
        // PowerShell çiftlenmiş tırnağı (`""` / `''`) değer içindedir.
        if (s[j] == quote && j + 1 < n && s[j + 1] == quote) {
            j += 2;
            continue;
        }
        if (s[j] == '\\' && j + 1 < n) {
            j += 2;
            continue;
        }
        if (s[j] == quote && quoted_close_is_value_end(s, j, 1, ml)) {
            if (j == value_start && j + 1 < n && s[j + 1] != '\r' &&
                s[j + 1] != '\n' && s[j + 1] != ' ' && s[j + 1] != '\t' &&
                s[j + 1] != '#' && (leaf || !quote_ends_json_string(s, j))) {
                ++j; // boş tırnak öneki: `PASSWORD="",secret`
                continue;
            }
            return j;
        }
        ++j;
    }
    // Gerçek kapanış sonraki satırda bulunduysa yukarıda döndük. Hiç kapanış
    // yoksa r11 sözleşmesi: yalnız ilk satır maskelenir, sonraki satırlar korunur.
    // Tek satırlık bozuk üçlü tırnak (`"""secret"\nNEXT=...`) için de aynı
    // sınır geçerlidir; sonraki satır fail-closed maskeye katılmaz (r22 sınırı).
    if (qlen == 3 && first_newline != std::string::npos && first_newline > value_start &&
        s[first_newline - 1] == quote)
        return first_newline - 1;
    return qlen == 3 ? n : (first_newline != std::string::npos ? first_newline : n);
}

// i konumunda "Authorization ... <şema> <token>" varsa token aralığını verir.
// Şemalar: Bearer, Basic, Token (r11-O01: Basic/Token da maskelenir).
bool match_bearer(const std::string &s, size_t i, size_t &token_start, size_t &token_end) {
    const size_t n = s.size();
    if (!ieq_at(s, i, "authorization"))
        return false;
    if (!ident_boundary(s, i))
        return false;
    size_t j = i + 13; // strlen("authorization")
    if (j < n && is_ident_char(s[j]))
        return false;
    const size_t fill_limit = j + kMaxFillSkip;
    while (j < n && j < fill_limit &&
           (s[j] == ' ' || s[j] == '\t' || s[j] == ':' || s[j] == '"' || s[j] == '\'' ||
            s[j] == '\\'))
        ++j;
    size_t scheme_len = 0;
    if (ieq_at(s, j, "bearer"))
        scheme_len = 6; // strlen("bearer")
    else if (ieq_at(s, j, "basic"))
        scheme_len = 5; // strlen("basic")
    else if (ieq_at(s, j, "token"))
        scheme_len = 5; // strlen("token")
    if (scheme_len == 0)
        return false;
    j += scheme_len;
    if (j < n && is_ident_char(s[j]))
        return false;
    const size_t tok_fill_limit = j + kMaxTokenFill;
    while (j < n && j < tok_fill_limit &&
           (s[j] == ' ' || s[j] == '\t' || s[j] == '"' || s[j] == '\'' || s[j] == '\\'))
        ++j;
    const size_t t0 = j;
    size_t k = j;
    while (k < n) {
        const char c = s[k];
        if (c == '\\' || is_value_terminator(c))
            break;
        ++k;
    }
    if (k == t0)
        return false;
    // Zaten maskelenmiş token'ı tekrar maskeleme (idempotent: "Bearer [REDACTED]").
    if (s.compare(t0, kMarkerLen, kRedactedMarker) == 0)
        return false;
    token_start = t0;
    token_end = k;
    return true;
}

// i konumunda `Bearer|Basic|Token` şeması + en az kMinSchemeToken baytlık
// belirteç varsa belirtecin aralığını verir. Önünde `authorization` sözcüğü
// GEREKMEZ (r13-O01/4): JSON değer yaprağı ya da düz metin başlık değeri
// `Bearer ` + >=16 baytla başlıyorsa anahtar adından bağımsız maskelenir.
// 16 bayt eşiği sıradan İngilizce metni ("Bearer semasi anlatildi") korur.
const size_t kMinSchemeToken = 16;

// Base64 karakter değeri (standart ve URL-güvenli alfabe); geçersizse -1.
int b64_char_value(char c) {
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+' || c == '-')
        return 62;
    if (c == '/' || c == '_')
        return 63;
    return -1;
}

// `Basic` kimlik bilgisi: GEÇERLİ base64 (isteğe bağlı '=' dolgusu) ve çözülmüş
// içerikte ':' var (r16-O02/1). ASCII `user:pass` dizelerinin base64'ü tamamen
// küçük harfli olabilir (`azpqazpqazpqazpq` == base64("k:jk:jk:jk:j")). Düz
// İngilizce ("Basic idea", "Basic authentication_handler") ve ':' içermeyen
// geçerli base64 belirteç yanlış pozitif üretmez. r17: çözülmüş içerik YAZDIRILABİLİR
// ASCII olmalı; `dXNlcjpwYXNz` (base64("user:pass"), 12 bayt) gibi kısa ama gerçek
// kimlik bilgileri de yakalanır (rastgele base64 çöpü ':' içerse bile elenir).
bool basic_credential_token(const std::string &s, size_t t0, size_t k) {
    size_t len = k - t0;
    if (len < 8)
        return false;
    size_t pad = 0;
    while (len > 0 && s[t0 + len - 1] == '=') {
        --len;
        ++pad;
    }
    if (pad > 2 || len == 0 || len % 4 == 1)
        return false;
    for (size_t q = 0; q < len; ++q)
        if (b64_char_value(s[t0 + q]) < 0)
            return false;
    unsigned int buf = 0;
    int bits = 0;
    bool colon = false;
    for (size_t q = 0; q < len; ++q) {
        buf = (buf << 6) | (unsigned int)b64_char_value(s[t0 + q]);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            const unsigned char b = (unsigned char)((buf >> bits) & 0xFFu);
            if (b < 0x20 || b > 0x7E)
                return false; // yazdırılabilir ASCII değil: base64 çöpü
            if (b == ':')
                colon = true;
        }
    }
    return colon;
}

bool match_scheme_value(const std::string &s, size_t i, size_t &token_start,
                        size_t &token_end) {
    if (!ident_boundary(s, i))
        return false;
    size_t scheme_len = 0;
    bool basic = false;
    if (ieq_at(s, i, "bearer"))
        scheme_len = 6; // strlen("bearer")
    else if (ieq_at(s, i, "basic")) {
        scheme_len = 5; // strlen("basic")
        basic = true;
    } else if (ieq_at(s, i, "token")) {
        scheme_len = 5; // strlen("token")
    }
    if (scheme_len == 0)
        return false;
    const size_t n = s.size();
    size_t j = i + scheme_len;
    if (j < n && is_ident_char(s[j])) // "Tokenization", "BasicAuth"
        return false;
    // r14-O02: şema sözcüğünden hemen sonra EN AZ BİR boşluk/sekme gelmeli.
    // `token-based-authentication`, `basic.configuration.example.json`,
    // `basic:application/json`, `bearer-token-validation` artık eşleşmez.
    if (j >= n || (s[j] != ' ' && s[j] != '\t'))
        return false;
    const size_t fill_limit = j + kMaxTokenFill;
    while (j < n && j < fill_limit &&
           (s[j] == ' ' || s[j] == '\t' || s[j] == '"' || s[j] == '\'' || s[j] == '\\'))
        ++j;
    const size_t t0 = j;
    size_t k = j;
    while (k < n) {
        const char c = s[k];
        if (c == '\\' || is_value_terminator(c))
            break;
        ++k;
    }
    // URL yanlış pozitifi (r14-O02): `Read Basic https://example.com/docs`
    // belirteç taşımaz.
    if (ieq_at(s, t0, "http://") || ieq_at(s, t0, "https://"))
        return false;
    // Basic kimlik bilgisi base64'tür: alfabe dışı belirteç (`authentication_handler`
    // yanlış pozitifi) belirteç sayılmaz. Tamamen küçük harfli geçerli base64 +
    // çözülmüş içerikte ':' de kabul edilir (r16-O02/1); eski büyük harf/rakam
    // karışımı ölçütü geriye dönük uyum için korunur.
    if (basic) {
        // r17: kısa (>=8 bayt) ama geçerli base64 + çözülmüş içerikte ':' olan
        // kimlik bilgisi de maskelenir (`Basic dXNlcjpwYXNz` == "user:pass").
        // Yazdırılabilir ASCII koşulu çöp base64'ü eler.
        if (k - t0 < kMinSchemeToken) {
            if (!basic_credential_token(s, t0, k))
                return false;
        } else {
            bool mixed = false;
            for (size_t q = t0; q < k; ++q) {
                const char c = s[q];
                const bool lower = c >= 'a' && c <= 'z';
                const bool upper = c >= 'A' && c <= 'Z';
                const bool digit = c >= '0' && c <= '9';
                if (!(lower || upper || digit || c == '+' || c == '/' || c == '=' || c == '-' ||
                      c == '_'))
                    return false;
                if (upper || digit || c == '+' || c == '/' || c == '=')
                    mixed = true;
            }
            if (!mixed && !basic_credential_token(s, t0, k))
                return false;
        }
    } else if (k - t0 < kMinSchemeToken) {
        return false;
    }
    if (s.compare(t0, kMarkerLen, kRedactedMarker) == 0) // idempotent
        return false;
    token_start = t0;
    token_end = k;
    return true;
}

// r20-K03: URL yetki bölümü YAPISAL olarak belirlenir. Eskiden e-posta istisnası
// (`email_at_end`, `url_target_after`), `host:port` sezgisi (`looks_like_host_port`)
// ve satır boyu geriye tırnak taraması (`has_opening_quote`, ters kaçış hatası)
// vardı; üçü de her turda yeni düz metin sızıntısı açtı. Yeni kural:
//   - Yetki bölümü `scheme://` sonrası başlar, ilk '/', '?', '#', boşluk/sekme/
//     satır sonu (ham satırda ayrıca JSON dizesini kapatan '"') ile biter.
//   - Yetki içindeki SON '@' işaretinden ÖNCEKİ HER ŞEY (kullanıcı:parola)
//     maskelenir; yol/port olsun olmasın, çoklu '@' dahil.
//   - Satırda daha önce bir tırnak/kesme işareti olması sonucu DEĞİŞTİRMEZ;
//     e-posta yanlış pozitif istisnası URL içinde UYGULANMAZ (şüphede maskele).
// `leaf`: metin çözülmüş JSON yaprağıdır; ham '"' ve '\' veridir. Ham satırda
// (leaf=false) `\"` / `\\` çiftleri atlanır ve tek `"` yalnız JSON dizesini
// gerçekten kapatıyorsa sınır sayılır; böylece JSON satırı geçerli kalır.
size_t skip_json_ws(const std::string &s, size_t p) {
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n'))
        ++p;
    return p;
}

bool json_delim_after_close(const std::string &s, size_t p) {
    const size_t n = s.size();
    while (p < n && (s[p] == ' ' || s[p] == '\t'))
        ++p;
    return p >= n || s[p] == ',' || s[p] == '}' || s[p] == ']' || s[p] == '\r' || s[p] == '\n';
}

bool json_token_followed_by_delim(const std::string &s, size_t p) {
    const size_t n = s.size();
    p = skip_json_ws(s, p);
    if (p >= n || s[p] == ',')
        return true;
    if (s[p] == '}' || s[p] == ']')
        return json_delim_after_close(s, p + 1);
    return false;
}

// Sayısal JSON değerinin başlangıcı ve token sonu doğrulanır. Yalnız rakam
// görmek yetmez: URL parolasındaki `",99@host` veya `",123]RealSecret99@host`
// gerçek JSON dizisi değildir.
bool json_number_value_at(const std::string &s, size_t p) {
    const size_t n = s.size();
    if (p < n && s[p] == '-')
        ++p;
    const size_t digits = p;
    while (p < n && s[p] >= '0' && s[p] <= '9')
        ++p;
    if (p == digits)
        return false;
    if (p < n && s[p] == '.') {
        ++p;
        const size_t frac = p;
        while (p < n && s[p] >= '0' && s[p] <= '9')
            ++p;
        if (p == frac)
            return false;
    }
    if (p < n && (s[p] == 'e' || s[p] == 'E')) {
        ++p;
        if (p < n && (s[p] == '+' || s[p] == '-'))
            ++p;
        const size_t exp = p;
        while (p < n && s[p] >= '0' && s[p] <= '9')
            ++p;
        if (p == exp)
            return false;
    }
    return json_token_followed_by_delim(s, p);
}

bool json_literal_value_at(const std::string &s, size_t p) {
    const size_t n = s.size();
    size_t len = 0;
    if (p + 4 <= n && s.compare(p, 4, "true") == 0)
        len = 4;
    else if (p + 5 <= n && s.compare(p, 5, "false") == 0)
        len = 5;
    else if (p + 4 <= n && s.compare(p, 4, "null") == 0)
        len = 4;
    else
        return false;
    return json_token_followed_by_delim(s, p + len);
}

// Sonraki JSON dize değerinin gerçekten kapandığını sabit O(1) pencere içinde
// doğrular: `https://admin:Secret","99@db.example.com/api` gibi tek tırnaklı
// parola parçalarında kapanış `"` yoktur ve ham JSON dizesi sanılmaz.
bool json_string_value_at(const std::string &s, size_t p) {
    const size_t n = s.size();
    if (p >= n || s[p] != '"')
        return false;
    const size_t limit = p + 256 < n ? p + 256 : n;
    size_t q = p + 1;
    while (q < limit) {
        const char c = s[q];
        if (c == '\r' || c == '\n')
            return false;
        if (c == '\\') {
            q += 2;
            continue;
        }
        if (c == '"') {
            size_t r = q + 1;
            while (r < n && (s[r] == ' ' || s[r] == '\t'))
                ++r;
            if (r >= n || s[r] == ',' || s[r] == ':' || s[r] == '\r' || s[r] == '\n')
                return true;
            if (s[r] == '}' || s[r] == ']')
                return json_delim_after_close(s, r + 1);
            return false;
        }
        ++q;
    }
    return q < n; // >256 baytlık uzun JSON dizesi: fail-safe geçerli say
}

bool quote_ends_json_string(const std::string &s, size_t k) {
    const size_t n = s.size();
    if (k >= n || s[k] != '"')
        return false;
    size_t p = k + 1;
    while (p < n && (s[p] == ' ' || s[p] == '\t'))
        ++p;
    if (p >= n || s[p] == '\r' || s[p] == '\n')
        return true;
    if (s[p] == ',' || s[p] == ':') {
        p = skip_json_ws(s, p + 1);
        if (p >= n)
            return false;
        const char v = s[p];
        if (v == '"')
            return json_string_value_at(s, p);
        if (v == '{' || v == '[')
            return true;
        if (v == 't' || v == 'f' || v == 'n')
            return json_literal_value_at(s, p);
        return v == '-' || (v >= '0' && v <= '9') ? json_number_value_at(s, p) : false;
    }
    if (s[p] == '}' || s[p] == ']')
        return json_delim_after_close(s, p + 1);
    return false;
}

bool span_ieq(const std::string &s, size_t a0, size_t a1, const char *lit) {
    size_t len = 0;
    while (lit[len] != '\0')
        ++len;
    if (a1 - a0 != len)
        return false;
    for (size_t i = 0; i < len; ++i)
        if (lower_c(s[a0 + i]) != lit[i])
            return false;
    return true;
}

bool spans_ieq(const std::string &s, size_t a0, size_t a1, size_t b0, size_t b1) {
    if (a1 - a0 != b1 - b0)
        return false;
    for (size_t i = 0; i < a1 - a0; ++i)
        if (lower_c(s[a0 + i]) != lower_c(s[b0 + i]))
            return false;
    return true;
}

bool is_port_span(const std::string &s, size_t p0, size_t p1) {
    if (p1 <= p0 || p1 - p0 > 5)
        return false;
    unsigned val = 0;
    for (size_t p = p0; p < p1; ++p) {
        if (s[p] < '0' || s[p] > '9')
            return false;
        val = val * 10u + (unsigned)(s[p] - '0');
    }
    return val > 0 && val <= 65535u;
}

bool is_ipv4_span(const std::string &s, size_t h0, size_t h1) {
    // Tam dört, boş olmayan, 0..255 sekizli (R25-U01: `...` IPv4 değildir).
    int octets = 0;
    size_t p = h0;
    while (p < h1) {
        unsigned val = 0;
        size_t digits = 0;
        while (p < h1 && s[p] >= '0' && s[p] <= '9') {
            val = val * 10u + (unsigned)(s[p] - '0');
            if (++digits > 3)
                return false;
            ++p;
        }
        if (digits == 0 || val > 255u)
            return false;
        ++octets;
        if (p < h1) {
            if (s[p] != '.' || octets == 4)
                return false;
            ++p;
            if (p == h1)
                return false;
        }
    }
    return octets == 4;
}

// `auth.example.com` ve `example.com`: e-posta alan adı URL hostunun kendisi
// ya da üst alan adıdır (alt alan + apex e-posta, R25-O01).
bool host_is_subdomain_of(const std::string &s, size_t u0, size_t u1, size_t h0, size_t h1) {
    if (h1 <= h0 || u1 <= u0)
        return false;
    const size_t hl = h1 - h0;
    const size_t ul = u1 - u0;
    if (ul <= hl + 1)
        return false;
    if (s[u1 - hl - 1] != '.')
        return false;
    return spans_ieq(s, u1 - hl, u1, h0, h1);
}

// R26: `1.2.3`, `999.1.1.1` geçersiz IPv4 alan adı sayılmaz.
bool span_has_alpha(const std::string &s, size_t p0, size_t p1) {
    for (size_t p = p0; p < p1; ++p)
        if ((s[p] >= 'a' && s[p] <= 'z') || (s[p] >= 'A' && s[p] <= 'Z'))
            return true;
    return false;
}

size_t count_dots(const std::string &s, size_t p0, size_t p1) {
    size_t c = 0;
    for (size_t p = p0; p < p1; ++p)
        if (s[p] == '.')
            ++c;
    return c;
}

bool is_known_host_span(const std::string &s, size_t h0, size_t h1) {
    if (h1 <= h0)
        return false;
    if (span_ieq(s, h0, h1, "localhost"))
        return true;
    size_t last_dot = std::string::npos;
    bool all_ip = true;
    for (size_t p = h0; p < h1; ++p) {
        const char c = s[p];
        if (c == '.')
            last_dot = p;
        else if (c < '0' || c > '9')
            all_ip = false;
    }
    if (last_dot == std::string::npos || last_dot + 1 >= h1)
        return false;
    if (all_ip)
        return true;
    const size_t t0 = last_dot + 1;
    const char *const kTlds[] = {"com", "org", "net", "io", "dev", "edu",
                                 "gov", "local", "internal", "co", "app"};
    for (size_t i = 0; i < sizeof(kTlds) / sizeof(kTlds[0]); ++i)
        if (span_ieq(s, t0, h1, kTlds[i]))
            return true;
    return false;
}

// `https://example.com:8443/users/alice@example.com(/profile)`,
// `https://example.com:8443 alice@example.com` ve `/?email=alice@example.com`
// gibi host:port + e-posta FP'lerini `john.doe:1234/RealSecret@db.example.com`'dan
// ayırır.
bool is_host_port_email_fp(const std::string &s, size_t user0, size_t colon, size_t delim,
                           size_t at, int at_count, size_t host0, size_t host1, bool host_port) {
    if (at_count != 1 || host_port || !is_port_span(s, colon + 1, delim))
        return false;
    const char dc = s[delim];
    if (dc == ' ' || dc == '\t')
        return spans_ieq(s, user0, colon, host0, host1) || is_known_host_span(s, user0, colon);
    if (dc != '/' && dc != '?' && dc != '#')
        return false;
    // `?to=//user:pass@...`, `/fetch/admin:pass@...`: yol/sorgu içinde ikinci
    // kimlik bilgisi var; e-posta FP değildir (R24-K01).
    // `10:30` gibi saat damgası (rakam:rakam) kimlik bilgisi değildir (R25 FP).
    for (size_t p = delim + 1; p < at; ++p) {
        if (s[p] == ':' && !(p > delim + 1 && p + 1 < at && s[p - 1] >= '0' &&
                             s[p - 1] <= '9' && s[p + 1] >= '0' && s[p + 1] <= '9'))
            return false;
        if (s[p] == '/' && p + 1 < at && s[p + 1] == '/')
            return false;
    }
    if (spans_ieq(s, user0, colon, host0, host1))
        return true;
    // Yol/sorgu FP'si: localhost, IPv4, e-posta alan adının alt alanı olan host
    // ya da en az üç etiketli bilinen host (`auth.example.com`, `npm.corp.com`).
    // İki etiketli `svc.app`, `admin.dev`, `svc.internal` servis kullanıcısı
    // olabilir; alan adı sayılmaz (R24-K01, R25-O01).
    if (!span_ieq(s, user0, colon, "localhost") && !is_ipv4_span(s, user0, colon) &&
        !host_is_subdomain_of(s, user0, colon, host0, host1) &&
        !(count_dots(s, user0, colon) >= 2 && is_known_host_span(s, user0, colon) &&
          span_has_alpha(s, user0, colon)))
        return false;
    if (dc == '/') {
        for (size_t p = delim + 1; p < at; ++p)
            if (s[p] == '/' || s[p] == '?' || s[p] == '#')
                return true;
        return false;
    }
    if (dc == '?') {
        for (size_t p = delim + 1; p < at; ++p)
            if (s[p] == '=')
                return true;
        return false;
    }
    return false;
}

bool match_url_credentials(const std::string &s, size_t i, size_t &start, size_t &end,
                           bool leaf, size_t &no_at_until, size_t &schemeless_skip_until) {
    const size_t n = s.size();
    if (i < no_at_until)
        return false;
    if (i + 2 >= n || s[i] != ':' || s[i + 1] != '/' || s[i + 2] != '/')
        return false;
    const size_t j = i + 3;
    size_t at = std::string::npos;
    size_t first_delim = std::string::npos;
    size_t credential_colon = std::string::npos;
    size_t any_colon = std::string::npos;
    bool dot_before = false;
    int space_count = 0;
    bool stopped_at_scheme = false;
    size_t k = j;
    while (k < n) {
        const char c = s[k];
        if (c == '\r' || c == '\n')
            break;
        if (c == '\\' && !leaf && k + 1 < n && (s[k + 1] == '"' || s[k + 1] == '\\')) {
            k += 2;
            continue;
        }
        if (c == '"' && !leaf && quote_ends_json_string(s, k))
            break;
        if (c == ':' && k + 2 < n && s[k + 1] == '/' && s[k + 2] == '/') {
            stopped_at_scheme = true;
            break; // başka bir URL şeması başladı
        }
        if ((c == '&' && k + 1 < n && s[k + 1] == '&') ||
            (c == '|' && k + 1 < n && s[k + 1] == '|'))
            break; // kabuk komut ayırıcısı
        if (c == '@') {
            at = k; // aynı yetki içindeki SON '@'
            ++k;
            continue;
        }
        if (c == ' ' || c == '\t') {
            if (at != std::string::npos || space_count >= 2 ||
                credential_colon == std::string::npos)
                break;
            // Kodlanmamış en çok 2 boşluklu parola için devam (r22 URL_TWO_SPACES_PASS);
            // tekrarlı URL'lerde ikinci `://` zaten taramayı O(1) baytta keser.
            ++space_count;
            ++k;
            continue;
        }
        if (c == '/' || c == '?' || c == '#') {
            if (at != std::string::npos || credential_colon == std::string::npos)
                break;
            if (first_delim == std::string::npos)
                first_delim = k;
            // `admin:p/Real@host` gibi kodlanmamış ayırıcı: öncesinde gerçek
            // kullanıcı:parola iki noktası varsa son '@'a kadar fail-closed.
            ++k;
            continue;
        }
        if (c == '.' && any_colon == std::string::npos && first_delim == std::string::npos &&
            space_count == 0)
            dot_before = true;
        if (c == ':' && credential_colon == std::string::npos && first_delim == std::string::npos &&
            space_count == 0) {
            if (any_colon == std::string::npos)
                any_colon = k;
            const bool next_digit = k + 1 < n && s[k + 1] >= '0' && s[k + 1] <= '9';
            const bool is_local = span_ieq(s, j, k, "localhost");
            // `example.com:8443/path` ve `localhost:8080/path` host:port;
            // noktasız ve localhost olmayan kullanıcı (`admin:1234/...`) ile
            // rakam dışı parola (`user:pass`) doğrudan credential_colon açar (R23-K01).
            if (!next_digit || (!dot_before && !is_local))
                credential_colon = k;
        }
        ++k;
    }
    if (at == std::string::npos) {
        // Noktalı kullanıcı + sayısal parola belirsizliğinde (`john.doe:1234/...`)
        // tek URL sınırı içinde kalan SON '@' taranır; ikinci URL şeması,
        // ham JSON dizesi kapanışı, `&&`/`||` ve yol sonrası boşluk aşılmaz (R23-K01).
        bool fallback_saw_at = false;
        size_t scan_end = k;
        if (!stopped_at_scheme && any_colon != std::string::npos && any_colon > j &&
            k > any_colon && k < n && s[k] != '\r' && s[k] != '\n' &&
            !(s[k] == '"' && !leaf && quote_ends_json_string(s, k))) {
            const bool delim_is_ws = s[k] == ' ' || s[k] == '\t';
            size_t p = k;
            size_t last_at = std::string::npos;
            int at_count = 0;
            int fb_spaces = 0;
            bool fb_stopped_at_scheme = false;
            while (p < n) {
                const char c = s[p];
                if (c == '\r' || c == '\n')
                    break;
                if (c == '\\' && !leaf && p + 1 < n && (s[p + 1] == '"' || s[p + 1] == '\\')) {
                    p += 2;
                    continue;
                }
                if (c == '"' && !leaf && quote_ends_json_string(s, p))
                    break;
                if (c == ':' && p + 2 < n && s[p + 1] == '/' && s[p + 2] == '/') {
                    fb_stopped_at_scheme = true;
                    break;
                }
                if ((c == '&' && p + 1 < n && s[p + 1] == '&') ||
                    (c == '|' && p + 1 < n && s[p + 1] == '|'))
                    break;
                if (c == ' ' || c == '\t') {
                    if (last_at != std::string::npos || !delim_is_ws || fb_spaces >= 2)
                        break;
                    ++fb_spaces;
                    ++p;
                    continue;
                }
                if ((c == '/' || c == '?' || c == '#') && last_at != std::string::npos)
                    break;
                if (c == '@') {
                    fallback_saw_at = true;
                    last_at = p;
                    ++at_count;
                }
                ++p;
            }
            scan_end = p;
            if (fb_stopped_at_scheme)
                stopped_at_scheme = true;
            if (last_at != std::string::npos && last_at > j) {
                const size_t host = last_at + 1;
                bool host_dot = false;
                bool host_port = false;
                size_t h = host;
                while (h < n) {
                    const char hc = s[h];
                    if (hc == ' ' || hc == '\t' || hc == '\r' || hc == '\n' || hc == '/' ||
                        hc == '?' || hc == '#' || (hc == '"' && !leaf))
                        break;
                    if (hc == '.')
                        host_dot = true;
                    else if (hc == ':' && h + 1 < n && s[h + 1] >= '0' && s[h + 1] <= '9')
                        host_port = true;
                    ++h;
                }
                // `curl http://localhost:3000 -x user:pass@proxy`: URL gerçek bir
                // host:port (localhost, IPv4 ya da en az üç etiketli bilinen host),
                // son belirteç tek '@'lı ayrı `user:pass@host`; yalnız o belirtecin
                // parolası maskelenir, bayrak ve URL yutulmaz (R24/R25-K01, K02).
                // `svc.app:1234 pass:x@db` gibi iki etiketli belirsiz kullanıcıda ve
                // çok '@'lı parolada eski fail-closed yutma sürer.
                size_t ws_tok_colon = std::string::npos;
                if (delim_is_ws && at_count == 1 && is_port_span(s, any_colon + 1, k) &&
                    (span_ieq(s, j, any_colon, "localhost") || is_ipv4_span(s, j, any_colon) ||
                     (count_dots(s, j, any_colon) >= 2 && is_known_host_span(s, j, any_colon)))) {
                    size_t ts = last_at;
                    while (ts > k && s[ts - 1] != ' ' && s[ts - 1] != '\t')
                        --ts;
                    // `-H X-User:alice@example.com` başlık değeridir, kimlik bilgisi değil.
                    size_t pe = ts;
                    while (pe > k && (s[pe - 1] == ' ' || s[pe - 1] == '	'))
                        --pe;
                    size_t pb = pe;
                    while (pb > k && s[pb - 1] != ' ' && s[pb - 1] != '	')
                        --pb;
                    // R26-O01: birleşik `-HX-User:...` ve `--header=X-User:...` de başlıktır.
                    const bool header_flag = (pe - pb == 2 && ieq_at(s, pb, "-h")) ||
                                             (pe - pb == 8 && ieq_at(s, pb, "--header")) ||
                                             ieq_at(s, ts, "--header=") ||
                                             (s[ts] == '-' && ts + 2 < last_at &&
                                              (s[ts + 1] == 'H' || s[ts + 1] == 'h') &&
                                              s[ts + 2] != ' ');
                    if (!header_flag)
                        for (size_t q = ts; q < last_at; ++q)
                            if (s[q] == ':') {
                                ws_tok_colon = q;
                                break;
                            }
                }
                if (ws_tok_colon != std::string::npos && ws_tok_colon + 1 < last_at) {
                    start = ws_tok_colon + 1;
                    end = last_at;
                    return true;
                } else if (h > host && (host_dot || host_port)) {
                    if (!is_host_port_email_fp(s, j, any_colon, k, last_at, at_count, host, h,
                                               host_port)) {
                        start = j;
                        end = last_at;
                        return true;
                    }
                    // host:port + yol/sorgu içi e-posta FP olarak reddedildi:
                    // `:port` konumunu şemasız kimlik bilgisi tarayıcısından koru.
                    // Yalnız `:port` iki noktası korunur; boşluk/yol ötesindeki
                    // `user:pass@proxy` kendi konumunda maskelenir (R24-K01).
                    if (any_colon + 1 > schemeless_skip_until)
                        schemeless_skip_until = any_colon + 1;
                }
            }
        }
        if (!fallback_saw_at && !stopped_at_scheme && scan_end > no_at_until)
            no_at_until = scan_end;
        return false;
    }
    if (at <= j)
        return false;
    if (at - j == kMarkerLen && s.compare(j, kMarkerLen, kRedactedMarker) == 0)
        return false;
    start = j;
    end = at;
    return true;
}

// Sabit uzunluklu (`contact`, `mailto`) şemasız FP dışlaması; geriye dönük
// sınırsız tarama yoktur.
bool preceding_word_ieq(const std::string &s, size_t colon, const char *word) {
    const size_t len = std::strlen(word);
    if (colon < len)
        return false;
    const size_t p = colon - len;
    if (p > 0 && is_ident_char(s[p - 1]))
        return false;
    return ieq_at(s, p, word);
}

// `//user:pass@host`, `user:pass@host:port` ve Oracle JDBC. Düz e-posta ve
// `mailto:`/`contact:` korunur; sonuçta yalnız parola (protokol-göreli ise
// kullanıcı dahil userinfo) maskelenir.
bool match_schemeless_credentials(const std::string &s, size_t i, size_t &start, size_t &end,
                                  bool leaf, size_t &no_at_until) {
    const size_t n = s.size();
    if (i < no_at_until)
        return false;
    const bool protocol_relative = i + 1 < n && s[i] == '/' && s[i + 1] == '/';
    size_t j = 0;
    bool have_colon = false;
    if (protocol_relative) {
        // `https://...` içindeki `//` ayrı bir şemasız aday değildir; URL
        // tarayıcısı yetkiyi yapısal olarak zaten ele alır (r22-O03).
        if (i > 0 && s[i - 1] == ':')
            return false;
        j = i + 2;
    } else {
        if (s[i] != ':' || i == 0 || !is_ident_char(s[i - 1]) || i + 1 >= n ||
            s[i + 1] == '/' || preceding_word_ieq(s, i, "contact") ||
            preceding_word_ieq(s, i, "mailto"))
            return false;
        j = i + 1;
        have_colon = true;
    }
    size_t at = std::string::npos;
    size_t first_dslash = std::string::npos;
    size_t k = j;
    while (k < n) {
        const char c = s[k];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
            (protocol_relative && (c == '/' || c == '?' || c == '#')))
            break;
        if (c == '\\' && !leaf && k + 1 < n && (s[k + 1] == '"' || s[k + 1] == '\\')) {
            k += 2;
            continue;
        }
        if (c == '"' && !leaf && quote_ends_json_string(s, k))
            break;
        if (!protocol_relative && first_dslash == std::string::npos && c == '/' && k + 1 < n &&
            s[k + 1] == '/')
            first_dslash = k;
        if (c == ':' && at == std::string::npos)
            have_colon = true;
        if (c == '@')
            at = k;
        ++k;
    }
    if (at == std::string::npos) {
        if (k > no_at_until)
            no_at_until = k;
        return false;
    }
    if (at <= j || !have_colon || at + 1 >= n)
        return false;

    const size_t host = at + 1;
    size_t host_end = host;
    bool host_dot = false;
    bool host_port = false;
    while (host_end < n) {
        const char c = s[host_end];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '/' || c == '?' || c == '#')
            break;
        if (c == '.')
            host_dot = true;
        if (c == ':' && host_end + 1 < n && s[host_end + 1] >= '0' && s[host_end + 1] <= '9')
            host_port = true;
        ++host_end;
    }
    const bool host_path = host_end < n && s[host_end] == '/';
    // R25-K01: açık proxy bağlamında (`-x`, `--proxy`, `*_PROXY=`, `proxy=`)
    // `user:pass@proxy.example.com` yol/port olmadan da kimlik bilgisidir.
    bool proxy_ctx = false;
    if (!protocol_relative && host_end > host) {
        size_t t = i; // iki noktadan geriye: kullanıcı adının başı
        while (t > 0 && s[t - 1] != ' ' && s[t - 1] != '\t' && s[t - 1] != '\n' &&
               s[t - 1] != '"' && s[t - 1] != '\'' && s[t - 1] != '=')
            --t;
        // R26-K01: `HTTPS_PROXY="user:pass@h"`, `--proxy='user:pass@h'`: açılış
        // tırnağı (JSON içinde `\"` dahil) atlanır.
        size_t q = t;
        if (q > 0 && (s[q - 1] == '"' || s[q - 1] == '\''))
            --q;
        if (q > 0 && s[q - 1] == '\\')
            --q;
        if (q > 0 && s[q - 1] == '=') {
            size_t w = q - 1;
            if (w >= 5 && ieq_at(s, w - 5, "proxy"))
                proxy_ctx = true;
        } else if (q > 0) {
            size_t e = q - 1;
            while (e > 0 && (s[e] == ' ' || s[e] == '\t' || s[e] == '"' || s[e] == '\''))
                --e;
            size_t b = e + 1;
            while (b > 0 && s[b - 1] != ' ' && s[b - 1] != '\t' && s[b - 1] != '\n' &&
                   s[b - 1] != '"')
                --b;
            // `-x`, `--proxy`, `git config http.proxy` (adı `proxy` ile biten anahtar).
            const size_t len = e + 1 - b;
            if ((len == 2 && ieq_at(s, b, "-x")) || (len >= 5 && ieq_at(s, e - 4, "proxy")))
                proxy_ctx = true;
        }
    }
    // Docker/K8s/yerel geliştirme: `proxy:8080`, `localhost:5432`,
    // `redis:6379` tek etiketli olsa da host:port yapısı yeterlidir.
    // R26-K01: açık proxy bağlamında tek etiketli `proxy` de host sayılır.
    if ((!host_dot && !host_port && !proxy_ctx) ||
        (!protocol_relative && !host_port && !host_path && !proxy_ctx)) {
        // Aynı boşluksuz belirteçteki sonraki ':' konumları da aynı geçersiz
        // son '@' hedefine varır; O(N^2) taramayı önle (satır sonu '@' sınırı).
        if (!protocol_relative) {
            size_t skip = first_dslash != std::string::npos ? first_dslash : at + 1;
            // R26-K01: `$env:HTTPS_PROXY="user:pass@h"`: `=` sonrasındaki aday
            // kendi bağlamıyla yeniden taranır (atlama yalnız son `=`'e kadar).
            for (size_t e = at; e > j; --e)
                if (s[e - 1] == '=') {
                    if (e - 1 >= 5 && ieq_at(s, e - 6, "proxy") && e - 1 < skip)
                        skip = e - 1;
                    break;
                }
            if (skip > no_at_until)
                no_at_until = skip;
        }
        return false;
    }
    if (at - j == kMarkerLen && s.compare(j, kMarkerLen, kRedactedMarker) == 0)
        return false;
    start = j;
    end = at;
    return true;
}

// Değer bir auth şemasıyla (`Bearer|Basic|Token`) başlıyor mu? Dönüş: 0 = şema
// yok, 1 = şema var ama maskelenecek belirteç yok (boş / yalnız tırnak / zaten
// `[REDACTED]`), 2 = şema + belirteç var.
int scheme_value_state(const std::string &s, size_t vs, size_t ve) {
    size_t j = vs;
    size_t scheme_len = 0;
    if (ieq_at(s, j, "bearer"))
        scheme_len = 6; // strlen("bearer")
    else if (ieq_at(s, j, "basic"))
        scheme_len = 5; // strlen("basic")
    else if (ieq_at(s, j, "token"))
        scheme_len = 5; // strlen("token")
    if (scheme_len == 0)
        return 0;
    j += scheme_len;
    if (j < ve && is_ident_char(s[j]))
        return 0; // "BasicAuth", "Tokenization"
    while (j < ve &&
           (s[j] == ' ' || s[j] == '\t' || s[j] == '"' || s[j] == '\'' || s[j] == '\\'))
        ++j;
    if (j >= ve)
        return 1; // "Bearer "
    if (s.compare(j, kMarkerLen, kRedactedMarker) == 0)
        return 1; // "Bearer [REDACTED]"
    return 2;
}

// Authorization / Proxy-Authorization ailesi mi? (son sözcük "authorization").
bool is_authorization_key(const std::string &key) {
    KeyWords w;
    split_key_words(key, w);
    return !w.empty() && w.back() == "authorization";
}

// Atama ';' ile ayrılmış bir ODBC/ADO bağlantı dizesi listesinin parçası mı?
// (r16-K03, r17-K01/1): anahtarın hemen önü ';' ise listenin üyesidir; sonda
// ikinci bir ';' GEREKMEZ (parola çoğu kez son öğedir). Satır başındaki atama
// için aynı satırda '=' sonrasında bir ';' aranır. `.env` satırındaki
// `PWD=/home/deniz` gibi parolasız ortam değişkeni eşleşmez.
bool assignment_in_semicolon_list(const std::string &s, size_t key_start) {
    size_t p = key_start;
    while (p > 0 && (s[p - 1] == ' ' || s[p - 1] == '\t'))
        --p;
    const bool after_sep = p > 0 && s[p - 1] == ';';
    if (after_sep)
        return true;
    const bool line_start = p == 0 || s[p - 1] == '\n' || s[p - 1] == '\r';
    if (!line_start)
        return false;
    bool seen_eq = false;
    for (size_t q = key_start; q < s.size() && s[q] != '\n' && s[q] != '\r'; ++q) {
        if (s[q] == '=')
            seen_eq = true;
        else if (seen_eq && s[q] == ';')
            return true;
    }
    return false;
}

// Değer bir dosya yolu mu? (`PWD=/home/deniz`, `PWD=C:\Users\deniz` — kabuk
// ortam değişkeni, sır değil; r17-O01/4).
bool value_is_path(const std::string &s, size_t vs, size_t ve) {
    if (vs >= ve)
        return false;
    const char c = s[vs];
    if (c == '/' || c == '\\') {
        // `/home/deniz` gerçek yol; `/RealSecret99` ise çıplak Pwd altında
        // yol varsayılarak sırrı açığa çıkarmaz (r21-U01 sınırı).
        for (size_t p = vs + 1; p < ve; ++p)
            if (s[p] == '/' || s[p] == '\\')
                return true;
        return false;
    }
    return ve - vs >= 3 && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) && s[vs + 1] == ':' &&
           (s[vs + 2] == '\\' || s[vs + 2] == '/');
}

// Değer tek belirteç mi? (boşluk/sekme yok — `token = 5 in the docs` düz metni
// sır sayılmaz; r17-O01/4).
bool value_is_single_token(const std::string &s, size_t vs, size_t ve) {
    for (size_t i = vs; i < ve; ++i)
        if (s[i] == ' ' || s[i] == '\t')
            return false;
    return true;
}

// i konumunda `AD=değer`, `AD: değer` ya da JSON `"AD": "değer"` ataması varsa
// değer aralığını verir. `leaf`: metin çözülmüş bir JSON yaprağıdır (ham '"'
// sınır değil).
bool match_assignment(const std::string &s, size_t i, size_t &value_start, size_t &value_end,
                      bool leaf) {
    const size_t n = s.size();
    size_t j = i;
    // Anahtar adı tire ve nokta da içerebilir (`X-API-Key`, `app.api.key`).
    // Aynı zincirin iç konumlarını yeniden taramama işi scan_patterns'in ilerleyen
    // imleç bariyerindedir; burada geriye tarama yoktur (r21-O02).
    while (j < n && (is_ident_char(s[j]) || s[j] == '-' || s[j] == '.'))
        ++j;
    if (j == i)
        return false;
    const bool conn_list = assignment_in_semicolon_list(s, i);
    // r17-K01/1 + r21-K01: `User Password=`, `API Key:`, `Auth Token=`,
    // `Database URL:` gibi en çok üç sözcüklü adlar conn_list dışında da birleşir.
    // Önceki atamanın DEĞERİNDE başlayan sözcük (`User=sa Password=...` içindeki
    // `sa Password`) anahtara çevrilmez; r20-U01'in prose/path korumaları da
    // aşağıdaki dar `is_explicit_multiword_secret` denetimiyle korunur.
    const bool after_assignment_value = i > 0 && (s[i - 1] == '=' || s[i - 1] == ':');
    bool merged = false;
    if (!after_assignment_value) {
        for (int words = 1; words < 3; ++words) {
            if (j + 1 >= n || s[j] != ' ' || !is_ident_char(s[j + 1]))
                break;
            size_t k = j + 1;
            while (k < n && (is_ident_char(s[k]) || s[k] == '-' || s[k] == '.'))
                ++k;
            if (!word_can_make_secret_tail(std::string(s, j + 1, k - (j + 1))))
                break; // sıradan metin: anahtar birleştirmesi yok
            j = k;
            merged = true;
        }
    }
    // Sıcak yol: en kısa sır adı 3 karakterdir (`pwd`, `dsn`, `jwt`); 1-2
    // karakterlik anahtarlar hiçbir listeye girmez.
    if (j - i < 3)
        return false;
    const std::string key = s.substr(i, j - i);
    // r22-K01: nesne/yapılandırma zincirinde son bileşen gerçek anahtardır
    // (`self.token` -> `token`, `foo--PWD` -> `PWD`). `_` ve tek `-` burada
    // ayırıcı değildir; `next_page_token` gibi zararsız adlar gevşetilmez.
    std::string key_tail = key;
    const size_t last_dot = key.rfind('.');
    const size_t last_ddash = key.rfind("--");
    size_t tail_sep = std::string::npos;
    size_t tail_sep_len = 0;
    if (last_dot != std::string::npos) {
        tail_sep = last_dot;
        tail_sep_len = 1;
    }
    if (last_ddash != std::string::npos &&
        (tail_sep == std::string::npos || last_ddash + 1 > tail_sep)) {
        tail_sep = last_ddash;
        tail_sep_len = 2;
    }
    if (tail_sep != std::string::npos && tail_sep + tail_sep_len < key.size())
        key_tail = key.substr(tail_sep + tail_sep_len);
    // Anahtarın kapanış tırnağı: `"KEY": ...`, kaçışlı `\"KEY\": ...` ya da
    // tek tırnaklı `'KEY': ...` (Python sözlüğü / curl çıktısı).
    bool quoted = false;
    if (j + 1 < n && s[j] == '\\' && s[j + 1] == '"') {
        quoted = true;
        j += 2;
    } else if (j < n && s[j] == '"') {
        quoted = true;
        ++j;
    } else if (j < n && s[j] == '\'') {
        quoted = true;
        ++j;
    }
    // Ayırıcı çevresinde boşluk (`.env` / `set` / JSON biçimleri).
    while (j < n && (s[j] == ' ' || s[j] == '\t'))
        ++j;
    if (j >= n)
        return false;
    bool colon = false;
    if (s[j] == '=') {
        ++j;
    } else if (s[j] == ':') {
        colon = true;
        ++j;
    } else {
        return false;
    }
    bool secret = is_secret_key(key, quoted || colon, conn_list);
    if (secret && merged && !conn_list && !is_explicit_multiword_secret(key))
        secret = false;
    if (!secret && key_tail != key) {
        secret = is_secret_key(key_tail, quoted || colon, conn_list);
        if (secret && merged && !conn_list && !is_explicit_multiword_secret(key_tail))
            secret = false;
    }
    // Sıcak yol: ad ne sır ne de çıplak sır sözcüğü ise değer hiç taranmaz.
    const bool bare = !secret && (is_bare_secret_key_name(key) ||
                                  (key_tail != key && is_bare_secret_key_name(key_tail)));
    const bool bare_strong = bare && (is_bare_password_family(key) ||
                                      (key_tail != key && is_bare_password_family(key_tail)));
    if (!secret && !bare)
        return false;
    while (j < n && (s[j] == ' ' || s[j] == '\t'))
        ++j;
    if (j >= n)
        return false;
    size_t vs = 0;
    bool hit_ws = false;
    bool quoted_value = false;
    // r18-O01: ZAYIF çıplak yolda (`token =`, `pwd =`) değer ilk boşlukta durur;
    // düz metin cümlesi sır sayılmaz (`token = 5 in the docs`).
    // r20-U01: GÜÇLÜ çıplak ailede (`Password=`, `secret=`, `api_key=`...) değer
    // yapısal olarak satır/yaprak sonuna kadar maskelenir — değerin içinde
    // boşluk/tırnak sınırı aramak `Password=My Secret Pass 99` sızıntısını açıyordu.
    const bool stop_on_ws = bare && !bare_strong;
    const size_t ve = find_value_end(s, j, vs, leaf, conn_list, stop_on_ws, hit_ws, quoted_value);
    if (ve == std::string::npos || ve == vs)
        return false; // boş değer: maskeleyecek gizli yok
    if (!secret) {
        if (quoted_value) {
            secret = true; // tırnaklı çıplak değer: `Password="My Secret Pass 99"`
        } else if (bare_strong) {
            secret = true; // yapısal: değerin tamamı sırdır (satır/yaprak sonuna kadar)
        } else if (!hit_ws && value_is_single_token(s, vs, ve)) {
            secret = true; // r17-O01/4: `Password=`, `password=`, `Pwd=` ...
        } else {
            return false;
        }
    }
    // r17-O01/4: kabuk `PWD=` ortam değişkeni dosya yolu taşır; bağlantı dizesi
    // üyesi (`;Pwd=`) bu kuralın dışındadır.
    if (!conn_list && key_ieq(key_tail, "pwd") && value_is_path(s, vs, ve))
        return false;
    // Zaten maskelenmiş değeri tekrar maskeleme (idempotent).
    if (ve - vs >= kMarkerLen && s.compare(vs, kMarkerLen, kRedactedMarker) == 0)
        return false;
    // Authorization ailesinde değer bir auth şemasıyla başlıyorsa şema adı
    // KORUNUR (r11 sözleşmesi): maskelenen yalnız belirteçtir (match_bearer /
    // match_scheme_value). Belirteç yoksa (boş, `''`, `[REDACTED]`) değer
    // olduğu gibi kalır; belirteç varsa değerin tamamı maskelenir (r13-O01/4).
    if (scheme_value_state(s, vs, ve) == 1 && is_authorization_key(key))
        return false;
    value_start = vs;
    value_end = ve;
    return true;
}

// i konumunda uzun `sk-...` / `sk_...` anahtar kalıbı varsa aralığını verir.
bool match_sk(const std::string &s, size_t i, size_t &start, size_t &end) {
    const size_t n = s.size();
    if (i + 3 > n || s[i] != 's' || s[i + 1] != 'k' || (s[i + 2] != '-' && s[i + 2] != '_'))
        return false;
    if (!ident_boundary(s, i))
        return false;
    size_t j = i + 3;
    while (j < n) {
        const char c = s[j];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              c == '-' || c == '_'))
            break;
        ++j;
    }
    if (j - (i + 3) < kMinSkToken)
        return false;
    start = i;
    end = j;
    return true;
}

// i konumunda `-----BEGIN ... PRIVATE KEY-----` bloğu varsa tümünü kapsayan
// aralığı verir (kapanış satırı yoksa metin sonuna kadar: fail-closed).
bool match_private_key_block(const std::string &s, size_t i, size_t &start, size_t &end) {
    const size_t n = s.size();
    if (!ieq_at(s, i, "-----begin "))
        return false;
    const size_t head_limit = i + 11 + 48;
    size_t k = i + 11;
    bool is_private = false;
    while (k < n && k < head_limit) {
        if (ieq_at(s, k, "private key")) {
            is_private = true;
            break;
        }
        ++k;
    }
    if (!is_private)
        return false;
    start = i;
    size_t e = k + 11; // strlen("private key")
    while (e < n) {
        if (ieq_at(s, e, "-----end "))
            break;
        ++e;
    }
    if (e >= n) {
        end = n; // kapanış yok: kesilmiş blok, metin sonuna kadar maskele
        return true;
    }
    size_t t = e + 9; // strlen("-----end ")
    while (t < n) {
        if (ieq_at(s, t, "-----")) {
            end = t + 5;
            return true;
        }
        if (s[t] == '\n' || s[t] == '\r')
            break; // kapanış satırı yarım: metin sonuna kadar maskele
        ++t;
    }
    end = n;
    return true;
}

std::string scan_patterns(const std::string &s, bool leaf) {
    std::string out;
    out.reserve(s.size());
    const size_t n = s.size();
    size_t i = 0;
    // Başarısız bir atama denemesinde anahtar zincirinin sonu. İç konumlarda
    // match_assignment yeniden çağrılmaz; match_sk yine çalışır. Böylece
    // `a--a--…` / `a---a---…` için geriye dönük veya karesel tarama oluşmaz.
    size_t assignment_block_until = 0;
    // URL ve şemasız taramada '@' bulunmayan veya reddedilmiş bölgeler yalnız
    // bir kez taranır (r22-O01 / r23 trailing-@ O(N)). İki bariyer ayrı tutulur
    // ki birinin reddi diğerinin meşru adayını atlatmasın.
    size_t url_no_at_until = 0;
    size_t schemeless_skip_until = 0;
    while (i < n) {
        size_t a = 0, b = 0;
        if (s[i] == '-' && match_private_key_block(s, i, a, b)) {
            out.append(s, i, a - i);
            out.append(kRedactedMarker);
            i = b;
            continue;
        }
        if (s[i] == ':' &&
            match_url_credentials(s, i, a, b, leaf, url_no_at_until, schemeless_skip_until)) {
            out.append(s, i, a - i);
            out.append(kRedactedMarker);
            i = b;
            continue;
        }
        if ((s[i] == ':' || s[i] == '/') &&
            match_schemeless_credentials(s, i, a, b, leaf, schemeless_skip_until)) {
            out.append(s, i, a - i);
            out.append(kRedactedMarker);
            i = b;
            continue;
        }
        if (match_bearer(s, i, a, b)) {
            out.append(s, i, a - i);
            out.append(kRedactedMarker);
            i = b;
            continue;
        }
        if (match_scheme_value(s, i, a, b)) {
            out.append(s, i, a - i);
            out.append(kRedactedMarker);
            i = b;
            continue;
        }
        if (is_ident_char(s[i]) && ident_boundary(s, i)) {
            if (i >= assignment_block_until && match_assignment(s, i, a, b, leaf)) {
                out.append(s, i, a - i);
                out.append(kRedactedMarker);
                i = b;
                continue;
            }
            if (match_sk(s, i, a, b)) {
                out.append(kRedactedMarker);
                i = b;
                continue;
            }
            if (i >= assignment_block_until) {
                size_t j = i;
                while (j < n && (is_ident_char(s[j]) || s[j] == '-' || s[j] == '.'))
                    ++j;
                assignment_block_until = j;
            }
        }
        out.push_back(s[i]);
        ++i;
    }
    return out;
}

// Ortak çekirdek: bilinen değerler + kalıp taraması. `leaf` yalnız URL kimlik
// bilgisi taramasında ham '"' / '\' sınırı için kullanılır (yapısal JSON yolu).
std::string redact_secrets_core(const std::string &text,
                                const std::vector<std::string> &known_secrets, bool leaf) {
    // 1) Bilinen gizli değerler: düz ve JSON kaçışlı biçimleri.
    std::string stage = text;
    for (size_t i = 0; i < known_secrets.size(); ++i) {
        const std::string &sec = known_secrets[i];
        if (sec.size() < kMinKnownSecret)
            continue;
        stage = replace_all(stage, sec, kRedactedMarker);
        const std::string esc = json_escape_for_match(sec);
        if (esc != sec && esc.size() >= kMinKnownSecret)
            stage = replace_all(stage, esc, kRedactedMarker);
    }
    // 2) Bilinen kalıplar: PEM blokları, URL kimlik bilgisi, Authorization
    //    şemaları, .env/set/JSON atamaları, sk- anahtarları.
    return scan_patterns(stage, leaf);
}

} // namespace

std::string redact_secrets(const std::string &text, const std::vector<std::string> &known_secrets) {
    if (text.empty())
        return std::string();
    return redact_secrets_core(text, known_secrets, false);
}

std::string redact_secrets(const std::string &text, const std::string &known_secret) {
    std::vector<std::string> v;
    if (!known_secret.empty())
        v.push_back(known_secret);
    return redact_secrets(text, v);
}

// ------------------------------------------------------- yapısal redaksiyon (r11)

namespace {

// Bir metin yaprağının içine gömülü JSON için en fazla bu kadar kez özyinele.
const int kMaxNestedJsonDepth = 4;

// Satır çözülemediğinde/güvenli biçime getirilemediğinde yazılan kayıt. Oturum
// satırı yazıcısı (encode_msg_line) geçerli bir "role" beklediği için güvenli kayıt
// yalnız sabit metinli bir sistem mesajıdır; gizli değer asla içine girmez.
const char *const kRedactionErrorLine =
    "{\"role\":\"system\",\"content\":\"[REDACTED] oturum satiri redakte edilemedi\","
    "\"redaction_error\":true}";

// Metnin TAMAMI tek bir JSON değeri mi? (Sondaki boşluklar kabul.)
cJSON *parse_whole_json(const std::string &s) {
    if (s.empty())
        return 0;
    return cJSON_ParseWithLengthOpts(s.c_str(), s.size() + 1, 0, 1);
}

// Metin (boşluklardan sonra) bir JSON nesnesi/dizisi gibi mi başlıyor?
bool looks_like_json_container(const std::string &s) {
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            continue;
        return c == '{' || c == '[';
    }
    return false;
}

// `failed`: değiştirme sırasında bellek yetersizliği gibi bir nedenle gizli değer
// yerinde bırakılamadı → çağıran FAIL-CLOSED davranır (satır güvenli kayda döner).
bool redact_json_strings(cJSON *item, const std::vector<std::string> &secrets, int depth,
                         bool force, bool &failed);

// Tek bir metin yaprağını redakte eder. Yaprak kendi başına geçerli bir JSON
// nesnesi/dizisi ise (tool sonucu `{"ok":true,"content":"..."}`) o da gezilir ve
// yeniden serileştirilir; böylece çift kaçış (\n, \") sorunu ortadan kalkar.
// `force`: anahtar adı gizli (`{"db_password": ...}`) → değer tamamen maskelenir.
// Dönüş: değer değişti mi?
bool redact_string_value(std::string &val, const std::vector<std::string> &secrets, int depth,
                         bool force) {
    if (force) {
        if (val.empty() || val == kRedactedMarker)
            return false;
        val.assign(kRedactedMarker);
        return true;
    }
    if (depth < kMaxNestedJsonDepth && looks_like_json_container(val)) {
        cJSON *inner = parse_whole_json(val);
        if (inner != 0) {
            const bool container = cJSON_IsObject(inner) != 0 || cJSON_IsArray(inner) != 0;
            if (container) {
                bool inner_failed = false;
                const bool inner_changed =
                    redact_json_strings(inner, secrets, depth + 1, false, inner_failed);
                if (inner_failed) {
                    // Yerinde maskeleme yapılamadı: yaprağın TAMAMI maskelenir.
                    cJSON_Delete(inner);
                    if (val == kRedactedMarker)
                        return false;
                    val.assign(kRedactedMarker);
                    return true;
                }
                if (!inner_changed) {
                    cJSON_Delete(inner);
                    return false; // değişiklik yok: biçim bayt bayt korunur
                }
                char *txt = cJSON_PrintUnformatted(inner);
                cJSON_Delete(inner);
                if (txt == 0) {
                    // Bellek yetersiz: içte sır bulundu ama yeniden serileştirilemedi.
                    // Fail-closed: yaprağın TAMAMI maskelenir (ham değer asla kalmaz).
                    val.assign(kRedactedMarker);
                    return true;
                }
                val.assign(txt);
                cJSON_free(txt);
                return true;
            }
            cJSON_Delete(inner);
        }
    }
    // Yaprak metin: ham '"' ve '\' JSON yapısı değil, veridir (r16-K03/2).
    const std::string red = redact_secrets_core(val, secrets, true);
    if (red == val)
        return false;
    val = red;
    return true;
}

bool key_is_secret(const cJSON *it) {
    return it->string != 0 && is_secret_key(std::string(it->string), true);
}

// Anahtar ADI kendisi gizli değer taşıyor mu? r12-O02: anahtar-değer
// eşlemesinde sır anahtar adına yazılmış olabilir (`{"<api_key>":"owner1"}`).
// r13-O01/3: ada TAM düz metin redaktörü uygulanır; ad değişiyorsa (bilinen
// etkin anahtar, `sk-`, `Authorization: Bearer ...`, PEM bloğu, `Basic ...`)
// ad sır taşıyordur.
bool key_name_leaks(const std::string &key, const std::vector<std::string> &secrets) {
    // cJSON anahtarı zaten çözülmüş bir metin yaprağıdır; ham JSON tırnakları
    // burada sınır değildir (URL parolasındaki `\",` dahil).
    return redact_secrets_core(key, secrets, true) != key;
}

// `[REDACTED_KEY_<n>]` biçiminde güvenli anahtar adı üretir.
std::string key_marker_name(size_t n) {
    char digits[24];
    size_t len = 0;
    do {
        digits[len++] = (char)('0' + (int)(n % 10));
        n /= 10;
    } while (n != 0);
    std::string out("[REDACTED_KEY_");
    while (len > 0)
        out.push_back(digits[--len]);
    out.push_back(']');
    return out;
}

bool object_has_key(const cJSON *obj, const char *name) {
    for (const cJSON *c = obj != 0 ? obj->child : 0; c != 0; c = c->next) {
        if (c->string != 0 && std::strcmp(c->string, name) == 0)
            return true;
    }
    return false;
}

// Anahtar adını yerinde değiştirir (bellek cJSON ayırıcısıyla ayrılır).
bool set_key_name(cJSON *it, const std::string &name) {
    char *dup = (char *)cJSON_malloc(name.size() + 1);
    if (dup == 0)
        return false;
    std::memcpy(dup, name.c_str(), name.size() + 1);
    if (it->string != 0)
        cJSON_free(it->string);
    it->string = dup;
    return true;
}

// Gizli adlı anahtarın sayı/bool/nesne/dizi değerini metin maskesine çevirir.
// Pointer tabanlı değiştirme: yinelenen anahtarın HER örneği ve dizi üyesi
// doğru düğümü değiştirir (ada göre arama yalnız ilkini bulurdu). Anahtar adı
// yeni öğeye taşınır.
bool replace_member_with_marker(cJSON *parent, cJSON *it) {
    cJSON *rep = cJSON_CreateString(kRedactedMarker);
    if (rep == 0)
        return false;
    if (it->string != 0) {
        const size_t len = std::strlen(it->string);
        char *dup = (char *)cJSON_malloc(len + 1);
        if (dup == 0) {
            cJSON_Delete(rep);
            return false;
        }
        std::memcpy(dup, it->string, len + 1);
        rep->string = dup;
    }
    if (cJSON_ReplaceItemViaPointer(parent, it, rep) != 0)
        return true;
    cJSON_Delete(rep);
    return false;
}

// Nesne/dizideki tüm metin yapraklarını (iç içe olanlar dahil) redakte eder.
// Gizli adlı anahtarın değeri (sayı/bool/nesne/dizi) bütünüyle maskelenir;
// anahtar adı gizli değer taşıyorsa ad da güvenli, benzersiz bir adla değişir.
bool redact_json_strings(cJSON *item, const std::vector<std::string> &secrets, int depth,
                         bool force, bool &failed) {
    bool changed = false;
    cJSON *it = item != 0 ? item->child : 0;
    while (it != 0) {
        cJSON *next = it->next;
        // Anahtar adı sır taşıyorsa önce güvenli ada çevrilir; bu durumda ad
        // "sır taşıyan ad"dır, "sır alanı" değildir: değer korunur (r12 kuralı).
        bool renamed = false;
        if (it->string != 0 && key_name_leaks(std::string(it->string), secrets)) {
            size_t idx = 1;
            std::string name = key_marker_name(idx);
            while (object_has_key(item, name.c_str()))
                name = key_marker_name(++idx);
            if (set_key_name(it, name)) {
                changed = true;
                renamed = true;
            } else {
                failed = true; // ad değiştirilemedi: gizli ad satırda kalmasın
            }
        }
        const bool child_force = force || (!renamed && key_is_secret(it));
        if (cJSON_IsString(it) != 0 && it->valuestring != 0) {
            std::string val(it->valuestring);
            if (redact_string_value(val, secrets, depth, child_force)) {
                if (cJSON_SetValuestring(it, val.c_str()) == 0) {
                    // Bellek yetersiz: eski (gizli değer taşıyan) dize bırakılmaz.
                    if (it->valuestring != 0)
                        it->valuestring[0] = '\0';
                }
                changed = true;
            }
        } else if (child_force && cJSON_IsNull(it) == 0) {
            // Gizli adlı anahtarın sayı/bool/nesne/dizi değeri: bütünüyle maskelenir.
            if (replace_member_with_marker(item, it))
                changed = true;
            else
                failed = true; // değer maskelenemedi: FAIL-CLOSED
        } else if (cJSON_IsObject(it) != 0 || cJSON_IsArray(it) != 0) {
            if (redact_json_strings(it, secrets, depth, child_force, failed))
                changed = true;
        }
        it = next;
    }
    return changed;
}

} // namespace

std::string redact_message_json(const std::string &message_json,
                                const std::vector<std::string> &known_secrets) {
    if (message_json.empty())
        return message_json;
    // 1) Yapısal yol: mesaj JSON'u çöz, her metin yaprağını redakte et, yeniden
    //    serileştir. Satırın yapısı ve diğer alanlar korunur.
    cJSON *root = parse_whole_json(message_json);
    if (root != 0) {
        const bool container = cJSON_IsObject(root) != 0 || cJSON_IsArray(root) != 0;
        if (container) {
            bool failed = false;
            const bool changed = redact_json_strings(root, known_secrets, 0, false, failed);
            if (failed) {
                // Yerinde maskeleme yapılamadı: satır hiç yazılmaz, güvenli kayıt döner.
                cJSON_Delete(root);
                return std::string(kRedactionErrorLine);
            }
            // Değişiklik yoksa satır bayt bayt aynı kalır (yeniden serileştirme yok).
            if (!changed) {
                cJSON_Delete(root);
                return message_json;
            }
            char *txt = cJSON_PrintUnformatted(root);
            cJSON_Delete(root);
            if (txt != 0) {
                std::string out(txt);
                cJSON_free(txt);
                cJSON *check = parse_whole_json(out);
                if (check != 0) {
                    cJSON_Delete(check);
                    return out;
                }
            }
        } else {
            cJSON_Delete(root);
        }
    }
    // 2) FAIL-CLOSED: satır çözülemedi. Düz metin redaktörü tüm satıra uygulanır;
    //    sonuç geçerli JSON kalmıyorsa güvenli kayıt yazılır.
    const std::string flat = redact_secrets(message_json, known_secrets);
    cJSON *check = parse_whole_json(flat);
    if (check != 0) {
        cJSON_Delete(check);
        return flat;
    }
    return std::string(kRedactionErrorLine);
}

std::string redact_message_json(const std::string &message_json, const std::string &known_secret) {
    std::vector<std::string> v;
    if (!known_secret.empty())
        v.push_back(known_secret);
    return redact_message_json(message_json, v);
}

} // namespace rasat
