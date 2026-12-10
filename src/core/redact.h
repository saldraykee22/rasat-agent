// Rasat Agent — gizli değer redaksiyonu (r10 K05, r11 O01/O02).
// SAF katman: <windows.h> yok, dosya erişimi yok, saat okumaz, istisna fırlatmaz.
// Yalnız DİSKE yazılan oturum satırı için kullanılır; RAM'deki (modele giden)
// geçmiş değiştirilmez.
//
// Kural (düz metin redaktörü):
//  - Bilinen gizli değerler (ör. etkin API anahtarı) her geçtiği yerde maskelenir.
//  - `Authorization: Bearer|Basic|Token <x>` başlığı korunur, yalnız token maskelenir.
//  - r13-O01/4: değer `Bearer|Basic|Token` + en az 16 baytlık belirteçle
//    başlıyorsa, önünde `authorization` sözcüğü OLMASA DA belirteç maskelenir
//    (JSON değer yaprakları, HAR/curl çıktıları). Kısa belirteçler ve sıradan
//    metin ("Bearer semasi anlatildi.") korunur.
//  - r14-O02: şema sözcüğünden hemen sonra EN AZ BİR boşluk/sekme gelmeli;
//    `token-based-authentication`, `basic.configuration.json`, `basic:...`,
//    `bearer-token-validation` maskelenmez. `http(s)://` ile başlayan değer ve
//    tamamen küçük harfli düz sözcük (`authentication_handler`) belirteç
//    sayılmaz.
//  - r14-O01/1: kısaltmalı camelCase adlar sözcüklere ayrılır: `DBPassword` ->
//    db,password; `APIKeys` -> api,keys; `SSHKey` -> ssh,key; `ClientIDSecret`
//    -> client,id,secret. Büyük harf dizisi sonu gelmiyorsa (KEYBOARD) bölünmez.
//  - r14-O01/2: `jwt`, `passphrase`, `bearer`, `auth_header`, `connection_string`,
//    `database_url`, `dsn` sırdır; `pass` yalnız güvenlik bağlamlı önekle
//    (`db_pass`, `smtp_pass`, `mysql_pass`, `pg_pass`, `redis_pass`); tek başına
//    `pass` / `bypass` / `compass` değildir.
//  - r14-O01/3: herhangi bir metinde `scheme://user:PAROLA@host` yalnız PAROLA
//    bölümü maskelenir (kullanıcı adı kalır); `scheme://TOKEN@host` tek parça
//    >=16 bayt ise tamamı maskelenir. Yol içindeki `@` / port dokunulmaz.
//  - `.env` / `set` / log atamaları (`AD=değer`, `AD: değer`, JSON `"AD": "değer"`)
//    maskelenir. Anahtar adları: `*_API_KEY`, `*_KEY` (ACCESS_KEY, SECRET_KEY,
//    PRIVATE_KEY dahil), `*_TOKEN`, `*_SECRET`, `*_PASSWORD`, `*_PASSWD`, `*_PWD`
//    (büyük/küçük harf duyarsız) ve çıplak `API_KEY`, `PRIVATE_KEY`, `PASSWORD`,
//    `PASSWD`, `PWD`, `TOKEN`, `SECRET`, `PASSPHRASE`, `JWT`, `CREDENTIAL`.
//  - r13-O01/1: `Authorization`, `Proxy-Authorization`, `Cookie`, `Set-Cookie`,
//    `X-Api-Key`, `X-Auth-Token` gizli başlıklardır; değerin TAMAMI maskelenir.
//  - r13-O01/2: çoğul ve sonekli adlar sözcük dizisi temellidir: `api_keys`,
//    `access_tokens`, `db_passwords`, `client_secrets`, `api_key_v2`,
//    `secret_value`, `password_hash`, `db_password_old` gizlidir;
//    `max_tokens`, `prompt_tokens`, `completion_tokens`, `total_tokens`,
//    `num_tokens` KORUNUR.
//  - r13-O02: `key` / `token` / `pwd` son sözcüğü TEK BAŞINA yetmez; önceki
//    sözcük güvenlik bağlamlı olmalı (api, access, secret, private, auth,
//    session, refresh, bearer, client, signing, encryption, master, admin, db,
//    user, aws, github, opencode ...). Bu yüzden `primary_key`, `foreign_key`,
//    `sort_key`, `cache_key`, `partition_key`, `public_key`, `shortcut_key`,
//    `hot_key`, `unique_key`, `next_page_token`, `stop_token`, `pad_token`,
//    `eos_token`, `current_pwd`, `old_pwd` MASKELENMEZ.
//  - Ad eşleşmesi büyük/küçük harf, `-`, `_` ve camelCase farkını yok sayar
//    (r12-O02): `apiKey`, `api-key`, `API_KEY`, `x-api-key`, `accessToken`,
//    `dbPassword`, `clientSecret`, `secretKey`, `refreshToken` ... aynı sayılır;
//    eşleşme sözcük soneki temellidir (`KEYBOARD`, `monkey`, `tokenizer`,
//    `passage` maskelenmez).
//  - Tek tırnaklı başlık/atama biçimleri de maskelenir: `'Authorization':
//    'Bearer <x>'`, `Authorization: Basic '<x>'`, `'api_key': '<x>'`.
//  - Kapanmamış tırnakta değer satır/metin sonuna kadar maskelenir (fail-closed).
//  - `-----BEGIN ... PRIVATE KEY-----` blokları bütünüyle maskelenir.
//  - `sk-` / `sk_` ile başlayan uzun anahtar kalıpları maskelenir.
//  - JSON satırındaki kaçışlı biçim (`\"`) bozulmadan çalışır; çıktı geçerli JSON
//    satırı kalır (maske metni tırnak/ters bölü içermez).
//
// Yapısal redaksiyon (r11-O02): `redact_message_json` mesajı cJSON ile ayrıştırır,
// tüm metin yapraklarını redakte eder; bir yaprak kendi başına geçerli bir JSON
// nesnesi/dizisi ise (araç sonucu `{"ok":true,"content":"..."}`) o da özyinelemeli
// (derinlik sınırı 4) gezilir ve yeniden serileştirilir. Böylece çift kaçışlı
// (`\\n`, `\\\"`) araç çıktısı satırın kalanını yutmaz ve diğer satırlar korunur.
// r12-O02: JSON ANAHTAR ADLARI da taranır (bilinen gizli değer ya da `sk-` kalıbı
// içeren ad, nesnede benzersiz `[REDACTED_KEY_<n>]` adına çevrilir); gizli adlı
// anahtarın altındaki TÜM değer tipleri (string, sayı, bool, dizi, nesne) ve
// yinelenen anahtarların HER örneği maskelenir (pointer tabanlı değiştirme).
// r13-O01/3: anahtar adına TAM düz metin redaktörü uygulanır — `Authorization:
// Bearer ...`, `Basic ...`, PEM bloğu, `sk-` ya da bilinen anahtar içeren ad
// güvenli ada çevrilir. Adı yalnız sır TAŞIYAN (kendisi sır alanı olmayan)
// anahtarın değeri korunur (r12 sözleşmesi).
// Ayrıştırma başarısızsa düz metin redaktörü tüm satıra uygulanır (fail-closed);
// sonuç geçerli JSON kalmıyorsa ya da maskeleme yerinde yapılamıyorsa güvenli bir
// kayıt döner (`redaction_error:true`).
#ifndef RASAT_CORE_REDACT_H
#define RASAT_CORE_REDACT_H

#include <string>
#include <vector>

namespace rasat {

// Gizli değerin yerine yazılan metin (tırnak/ters bölü/kontrol karakteri içermez).
extern const char *const kRedactedMarker;

// Metindeki bilinen gizli değerleri ve gizli kalıplarını maskeler. Girdi değişmez.
std::string redact_secrets(const std::string &text, const std::vector<std::string> &known_secrets);
// Tek gizli değerli kısayol (boş ya da 8 bayttan kısa değer yok sayılır).
std::string redact_secrets(const std::string &text, const std::string &known_secret);

// Diske yazılacak tek bir OpenAI mesaj JSON'unu yapısal olarak redakte eder.
// Çıktı her durumda geçerli JSON nesnesidir; girdi çözülemezse ve güvenli biçime
// getirilemezse sabit bir "redaction_error" kaydı döner.
std::string redact_message_json(const std::string &message_json,
                                const std::vector<std::string> &known_secrets);
std::string redact_message_json(const std::string &message_json, const std::string &known_secret);

} // namespace rasat

#endif
