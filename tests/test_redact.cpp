// r10-K05 / r11-O01-O02: gizli değer redaksiyonu birim testleri (saf katman;
// platform yok). Kapsam: bilinen API anahtarı, Authorization: Bearer|Basic|Token,
// .env / set atamaları (tırnaklı/tırnaksız/kapanmamış), JSON `"KEY": "..."` biçimi,
// PEM private key blokları, sk- uzun anahtar, yanlış pozitif (normal metin
// değişmez), yapısal (çift kaçışlı) mesaj redaksiyonu ve çıktının geçerli JSON
// kalması.
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "cJSON.h"

#include "../src/core/redact.h"

static int g_checks = 0;
static int g_fail = 0;

static void check_impl(bool ok, const char *what, int line) {
    ++g_checks;
    if (!ok) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n", line, what);
    }
}

static void check_str(const std::string &got, const std::string &want, const char *what, int line) {
    ++g_checks;
    if (got != want) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n  beklenen: \"%s\"\n  gelen  : \"%s\"\n", line, what,
                    want.c_str(), got.c_str());
    }
}

#define CHECK(x) check_impl((x), #x, __LINE__)
#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)

void redact_corpus_monotonic_check(int &checks, int &fail);

namespace {

const char *const kMarker = "[REDACTED]";

std::string one(const std::string &text, const char *secret) {
    return rasat::redact_secrets(text, std::string(secret));
}

std::string many(const std::string &text, const std::vector<std::string> &secrets) {
    return rasat::redact_secrets(text, secrets);
}

// JSON nesnesi geçerli mi?
bool valid_json_object(const std::string &s) {
    const char *end = 0;
    cJSON *o = cJSON_ParseWithLengthOpts(s.c_str(), s.size() + 1, &end, 1);
    const bool ok = o != 0 && cJSON_IsObject(o) != 0;
    if (o != 0)
        cJSON_Delete(o);
    return ok;
}

// JSON nesnesi ya da dizisi geçerli mi?
bool valid_json_container(const std::string &s) {
    const char *end = 0;
    cJSON *o = cJSON_ParseWithLengthOpts(s.c_str(), s.size() + 1, &end, 1);
    const bool ok = o != 0 && (cJSON_IsObject(o) != 0 || cJSON_IsArray(o) != 0);
    if (o != 0)
        cJSON_Delete(o);
    return ok;
}

// JSON nesnesinde üst düzey metin alanı.
std::string json_field(const std::string &s, const char *key) {
    cJSON *o = cJSON_Parse(s.c_str());
    if (o == 0)
        return std::string("<parse-hatasi>");
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(o, key);
    std::string out = cJSON_IsString(it) ? std::string(it->valuestring) : std::string("<yok>");
    cJSON_Delete(o);
    return out;
}

// ---------------------------------------------------------------- testler

void test_known_secret_everywhere() {
    const char *secret = "SECRETKEY123456";
    CHECK_STR(one("api=SECRETKEY123456 ve tekrar SECRETKEY123456 son", secret),
              std::string("api=") + kMarker + " ve tekrar " + kMarker + " son");
    // İki bilinen değer birden.
    std::vector<std::string> v;
    v.push_back("SECRETKEY123456");
    v.push_back("ANOTHER-TOKEN-99");
    CHECK_STR(many("a=SECRETKEY123456 b=ANOTHER-TOKEN-99", v),
              std::string("a=") + kMarker + " b=" + kMarker);
    // 8 bayttan kısa ya da boş bilinen değer yok sayılır (normal metni bozmaz).
    CHECK_STR(one("abc burada", "abc"), std::string("abc burada"));
    CHECK_STR(one("metin", ""), std::string("metin"));
    // Eşleşme yoksa metin bayt bayt aynı kalır.
    const std::string normal = "Sade bir cumle; iki nokta: ve virgul, soru?";
    CHECK_STR(one(normal, "BASKABIRSEY123"), normal);
}

void test_authorization_bearer() {
    CHECK_STR(one("Authorization: Bearer abc123tok", ""),
              std::string("Authorization: Bearer ") + kMarker);
    // JSON içinde düz metin başlık satırı.
    const std::string json = "{\"role\":\"user\",\"content\":\"Authorization: Bearer abc123tok\"}";
    const std::string out = one(json, "");
    CHECK(valid_json_object(out));
    CHECK_STR(json_field(out, "content"), std::string("Authorization: Bearer ") + kMarker);
    CHECK(out.find("abc123tok") == std::string::npos);

    // JSON kaçışlı biçim: "Authorization":"Bearer <x>".
    const std::string esc =
        "{\"headers\":{\"Authorization\":\"Bearer abc123tok\"},\"ok\":true}";
    const std::string esc_out = one(esc, "");
    CHECK(valid_json_object(esc_out));
    CHECK(esc_out.find("abc123tok") == std::string::npos);
    CHECK(esc_out.find(std::string("Bearer ") + kMarker) != std::string::npos);

    // Küçük/büyük harf toleransı (başlık adı ve şema).
    CHECK_STR(one("authorization: bearer tok-1", ""),
              std::string("authorization: bearer ") + kMarker);
    // Boş token: değişiklik yok (yanlış pozitif yok).
    CHECK_STR(one("Authorization: Bearer ", ""), std::string("Authorization: Bearer "));
    // Bilinen değer önce maskelenirse Bearer kuralı onu ikinci kez maskelemez.
    CHECK_STR(one("Authorization: Bearer SECRETKEY123456", "SECRETKEY123456"),
              std::string("Authorization: Bearer ") + kMarker);
}

void test_env_and_set_assignments() {
    const char *secret = "abcd1234efgh5678";
    CHECK_STR(one(std::string("OPENCODE_API_KEY=") + secret, ""),
              std::string("OPENCODE_API_KEY=") + kMarker);
    // Tırnaklı .env satırı: tırnaklar korunur, yalnız değer maskelenir.
    CHECK_STR(one(std::string("OPENCODE_API_KEY=\"") + secret + "\"", ""),
              std::string("OPENCODE_API_KEY=\"") + kMarker + "\"");
    // set çıktısı biçimleri (_API_KEY / _TOKEN / _SECRET).
    CHECK_STR(one("SOMETHING_API_KEY=value12345", ""),
              std::string("SOMETHING_API_KEY=") + kMarker);
    CHECK_STR(one("GITHUB_TOKEN=ghp_deadbeefcafe", ""),
              std::string("GITHUB_TOKEN=") + kMarker);
    CHECK_STR(one("APP_SECRET=s3cr3tvalue", ""), std::string("APP_SECRET=") + kMarker);
    // '=' çevresinde boşluk, 'export' öneki ve tek tırnak.
    CHECK_STR(one("export MY_API_KEY = 'spaced value'", ""),
              std::string("export MY_API_KEY = '") + kMarker + "'");
    // Küçük harfli adlar da (suffix eşleşmesi büyük/küçük harf duyarsız).
    CHECK_STR(one("opencode_api_key=abc123def", ""),
              std::string("opencode_api_key=") + kMarker);

    // JSON kaçışlı .env satırı: içerik geçerli JSON kalır.
    const std::string json =
        "{\"role\":\"tool\",\"content\":\"export OPENCODE_API_KEY=\\\"sk-abcdefghijklmnopqrstuvwxyz012345\\\"\"}";
    const std::string out = one(json, "");
    CHECK(valid_json_object(out));
    CHECK_STR(json_field(out, "content"), std::string("export OPENCODE_API_KEY=\"") + kMarker + "\"");
    CHECK(out.find("sk-abcdefghijklmnopqrstuvwxyz") == std::string::npos);

    // Tırnaksız çok sözcüklü değer satır sonuna kadar maskelenir (`set` çıktısı).
    CHECK_STR(one("PASSWORD_TOKEN=one two  three", ""),
              std::string("PASSWORD_TOKEN=") + kMarker);
    CHECK_STR(one("A_API_KEY=ilk satir\nGORUNUR=ikinci", ""),
              std::string("A_API_KEY=") + kMarker + "\nGORUNUR=ikinci");
    // JSON satırında kaçışlı satır sonu değeri bitirir; sonraki satır bozulmaz.
    const std::string multi =
        "{\"role\":\"tool\",\"content\":\"OPENCODE_API_KEY=abc def\\r\\nsonraki satir\"}";
    const std::string mout = one(multi, "");
    CHECK(valid_json_object(mout));
    CHECK(mout.find("abc def") == std::string::npos);
    CHECK_STR(json_field(mout, "content"),
              std::string("OPENCODE_API_KEY=") + kMarker + "\r\nsonraki satir");
}

void test_sk_patterns() {
    CHECK_STR(one("anahtar sk-abcdefghijklmnopqrstuvwxyz012345 burada", ""),
              std::string("anahtar ") + kMarker + " burada");
    // JSON kaçışlı biçimde de.
    const std::string json = "{\"content\":\"key=sk-proj-abcdefghijklmnopqrstuvwxyz\"}";
    const std::string out = one(json, "");
    CHECK(valid_json_object(out));
    CHECK(out.find("sk-proj-abcdefghijklmnopqrstuvwxyz") == std::string::npos);
    CHECK_STR(json_field(out, "content"), std::string("key=") + kMarker);
}

void test_false_positives() {
    const char *normal[] = {
        "Authorization basligi zorunlu; Bearer semasi anlatildi.",
        "The tokenization step is fast and tokenizer-safe.",
        "OPENCODE_API_KEY adli ortam degiskeni belgelenmis.",
        "path=sk-kisa",                       // sk- ama anahtar uzunlugu yetmiyor
        "task-list-and-more-text-here",       // sk- oneki kelime ortasinda degil
        "https://example.com/api_key/docs",   // atama (=) yok
        "denklem: x = 5, y = 6 ve z = 7",     // sir olmayan atama adlari
        "token = 5 in the docs",              // kucuk harf 'token': anahtar degil
    };
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

void test_known_secret_json_escaped() {
    // Ters bölü / tırnak içeren bilinen değer JSON içinde kaçışlı durur.
    const std::string secret = "ab\"cd\\ef12";
    const std::string json = "{\"content\":\"ab\\\"cd\\\\ef12\"}";
    CHECK(valid_json_object(json));
    const std::string out = one(json, secret.c_str());
    CHECK(valid_json_object(out));
    CHECK_STR(json_field(out, "content"), kMarker);
    // Ham (kaçışsız) geçtiği yer de maskelenir.
    CHECK_STR(one("x=" + secret + " y", secret.c_str()), std::string("x=") + kMarker + " y");
}

// ------------------------------------------------- r11-O01 düz metin redaktörü

// Kapanmamış tırnak: değer satır/metin sonuna kadar maskelenir (fail-closed).
void test_r11_unclosed_quote() {
    // Çift tırnak
    const std::string dq = one("OPENCODE_API_KEY=\"unclosed_secret_12345", "");
    CHECK(dq.find("unclosed_secret_12345") == std::string::npos);
    // Tek tırnak
    const std::string sq = one("OPENCODE_API_KEY='unclosed_secret_12345", "");
    CHECK(sq.find("unclosed_secret_12345") == std::string::npos);
    // JSON kaçışlı tırnak: dış JSON dizesinin ham '"' kapanışına kadar maskelenir,
    // sonuç geçerli JSON kalır.
    const std::string ej =
        "{\"content\":\"OPENCODE_API_KEY=\\\"unclosed_secret_12345\"}";
    const std::string ej_out = one(ej, "");
    CHECK(ej_out.find("unclosed_secret_12345") == std::string::npos);
    CHECK(valid_json_object(ej_out));
    // Kapanmamış tırnak satır sonunda durur: sonraki satır korunur.
    const std::string multi = one("A_API_KEY=\"unclosed_eline\nGORUNUR=ikinci", "");
    CHECK(multi.find("unclosed_eline") == std::string::npos);
    CHECK(multi.find("GORUNUR=ikinci") != std::string::npos);
}

// Gerçek .env adları: *_PASSWORD, *_PASSWD, *_PWD, *_KEY (AWS_SECRET_ACCESS_KEY,
// PRIVATE_KEY, SECRET_KEY ...).
void test_r11_secret_key_names() {
    struct Case {
        const char *line;
        const char *secret;
    };
    const Case cases[] = {
        {"DB_PASSWORD=my_db_password_12345", "my_db_password_12345"},
        {"AWS_SECRET_ACCESS_KEY=wJalrXUtnFEMI123456", "wJalrXUtnFEMI123456"},
        {"PRIVATE_KEY=priv_secret_value_1234567890", "priv_secret_value_1234567890"},
        {"AUTH_PASSWD=passwd_value_9876", "passwd_value_9876"},
        {"USER_PWD=pwd_value_54321", "pwd_value_54321"},
        {"SIGNING_SECRET_KEY=signing_value_abc123", "signing_value_abc123"},
        {"db_password=lower_case_value_42", "lower_case_value_42"},
        {"Api_Secret_Key=camel_value_7777", "camel_value_7777"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const std::string out = one(cases[i].line, "");
        CHECK(out.find(cases[i].secret) == std::string::npos);
        CHECK(out.find(kMarker) != std::string::npos);
    }
}

// JSON `"KEY": "..."` biçimi, ':' ayırıcısı ve Authorization şemaları.
void test_r11_json_colon_and_auth_schemes() {
    const char *json_cases[] = {
        "{\"OPENCODE_API_KEY\": \"colon_secret_987654321\"}",
        "{\"db_password\": \"json_db_secret_123456\"}",
        "{\"token\": \"json_token_secret_999\",\"ok\":true}",
        "{\"private_key\": \"json_private_key_secret_42\"}",
        "{\"API_KEY\":\"no_space_secret_13579\"}",
    };
    const char *json_secrets[] = {"colon_secret_987654321", "json_db_secret_123456",
                                  "json_token_secret_999", "json_private_key_secret_42",
                                  "no_space_secret_13579"};
    for (size_t i = 0; i < sizeof(json_cases) / sizeof(json_cases[0]); ++i) {
        const std::string out = one(json_cases[i], "");
        CHECK(out.find(json_secrets[i]) == std::string::npos);
        CHECK(valid_json_object(out));
    }

    // ':' ayırıcılı düz metin (config / log satırı).
    CHECK(one("db_password: hunter2hunter2", "").find("hunter2hunter2") == std::string::npos);

    // Authorization: Basic / Token / Proxy-Authorization.
    CHECK(one("Authorization: Basic dXNlcjpwYXNzMTIzNDU=", "").find("dXNlcjpwYXNzMTIzNDU=") ==
          std::string::npos);
    CHECK(one("Authorization: Token tok_live_abcdef123456", "")
              .find("tok_live_abcdef123456") == std::string::npos);
    CHECK(one("Proxy-Authorization: Bearer proxy_tok_12345678", "")
              .find("proxy_tok_12345678") == std::string::npos);
    CHECK_STR(one("Authorization: Basic dXNlcjpwYXNzMTIzNDU=", ""),
              std::string("Authorization: Basic ") + kMarker);
}

// PEM private key blokları bütünüyle maskelenir; blok sonrası metin korunur.
void test_r11_pem_block() {
    const std::string pem =
        "once\n-----BEGIN RSA PRIVATE KEY-----\n"
        "MIIEowIBAAKCAQEA1234567890abcdef\nGHIJKLMNOP\n"
        "-----END RSA PRIVATE KEY-----\nsonra gorunur";
    const std::string out = one(pem, "");
    CHECK(out.find("MIIEowIBAAKCAQEA1234567890abcdef") == std::string::npos);
    CHECK(out.find("GHIJKLMNOP") == std::string::npos);
    CHECK(out.find("sonra gorunur") != std::string::npos);
    CHECK(out.find("BEGIN RSA PRIVATE KEY") == std::string::npos);

    // Kapanış satırı kesilmiş (araç çıktısı budanmış) blok da maskelenir.
    const std::string cut = "-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXktdjEAAAAA";
    const std::string cut_out = one(cut, "");
    CHECK(cut_out.find("b3BlbnNzaC1rZXktdjEAAAAA") == std::string::npos);
}

// Yanlış pozitif sınırı: normal metin, KEYBOARD=, monkey: banana değişmez.
void test_r11_false_positive_boundary() {
    const char *normal[] = {
        "KEYBOARD=us-layout",
        "monkey: banana",
        "keyboard layout secimi",
        "Bu cumlede sifre yok; sadece normal Turkce metin var.",
        "The password rotation policy is documented in the handbook.",
        "cagri: iki nokta ve virgul, soru isareti?",
        "path=sk-kisa",
        "denklem: x = 5, y = 6 ve z = 7",
        "token = 5 in the docs",
    };
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// ------------------------------------------------- r11-O02 yapısal redaksiyon

// Gerçek AgentSession yazımıyla aynı biçim: tool sonucu JSON'u `content`
// alanında ÇİFT kaçışlı (\\n, \\\") durur.
std::string tool_message_env() {
    const std::string inner =
        "{"
        "\"ok\":true,\"path\":\".env\","
        "\"content\":\"1|OPENCODE_API_KEY=sk-live-abcdefghijklmnopqrstuvwxyz\\n"
        "2|NORMAL_AFTER=must_survive\\n"
        "3|DB_PASSWORD=super_secret_db_pass_999\\n"
        "4|CLOSING_LINE=kept\""
        "}";
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "tool");
    cJSON_AddStringToObject(m, "tool_call_id", "call_1");
    cJSON_AddStringToObject(m, "content", inner.c_str());
    char *txt = cJSON_PrintUnformatted(m);
    std::string out = txt != 0 ? std::string(txt) : std::string();
    if (txt != 0)
        cJSON_free(txt);
    cJSON_Delete(m);
    return out;
}

void test_r11_structural_double_escape() {
    const std::string msg = tool_message_env();
    CHECK(valid_json_object(msg));
    // Çift kaçış gerçekten var (test kendini doğrulasın).
    CHECK(msg.find("\\\\n") != std::string::npos);

    const std::string out = rasat::redact_message_json(msg, std::string("aktif_anahtar_123456"));
    CHECK(valid_json_object(out));
    // Hiçbir gizli değer kalmadı.
    CHECK(out.find("sk-live-abcdefghijklmnopqrstuvwxyz") == std::string::npos);
    CHECK(out.find("super_secret_db_pass_999") == std::string::npos);
    // Diğer satırlar ve iç JSON kapanışı korunur (eski hata bunları yutuyordu).
    CHECK(out.find("NORMAL_AFTER") != std::string::npos);
    CHECK(out.find("CLOSING_LINE") != std::string::npos);
    CHECK(out.find("must_survive") != std::string::npos);

    // İç içe JSON hâlâ çözülebilir ve içerik metni sağlam.
    const std::string content = json_field(out, "content");
    CHECK(content != "<parse-hatasi>");
    CHECK(valid_json_object(content));
    const std::string text = json_field(content, "content");
    CHECK(text != "<parse-hatasi>");
    CHECK(text.find("1|OPENCODE_API_KEY=" + std::string(kMarker)) != std::string::npos);
    CHECK(text.find("NORMAL_AFTER=must_survive") != std::string::npos);
    CHECK(text.find("3|DB_PASSWORD=" + std::string(kMarker)) != std::string::npos);
    CHECK(text.find("4|CLOSING_LINE=kept") != std::string::npos);
    CHECK(json_field(content, "ok") == "<yok>"); // bool alan: metin değil

    // Idempotent: ikinci geçiş aynı çıktıyı verir.
    CHECK_STR(rasat::redact_message_json(out, std::string("aktif_anahtar_123456")), out);
}

void test_r11_structural_broken_line_keeps_later_lines() {
    // Araç çıktısında kapanmamış tırnaklı satır (denetim 5b BROKEN_API_KEY vakası):
    // yalnız o satırın değeri maskelenir, SONRAKİ satırlar korunur.
    const std::string inner =
        "{"
        "\"ok\":true,"
        "\"content\":\"1|OPENCODE_API_KEY=sk-live-abcdefghijklmnopqrstuvwxyz\\n"
        "2|BROKEN_API_KEY=\\\"unclosed_secret_12345\\n"
        "3|AFTER_BROKEN=must_survive\""
        "}";
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "tool");
    cJSON_AddStringToObject(m, "tool_call_id", "call_2");
    cJSON_AddStringToObject(m, "content", inner.c_str());
    char *txt = cJSON_PrintUnformatted(m);
    const std::string msg = txt != 0 ? std::string(txt) : std::string();
    if (txt != 0)
        cJSON_free(txt);
    cJSON_Delete(m);

    const std::string out = rasat::redact_message_json(msg, std::string());
    CHECK(valid_json_object(out));
    CHECK(out.find("unclosed_secret_12345") == std::string::npos);
    CHECK(out.find("sk-live-abcdefghijklmnopqrstuvwxyz") == std::string::npos);
    CHECK(out.find("AFTER_BROKEN") != std::string::npos);
    CHECK(out.find("must_survive") != std::string::npos);
    const std::string content = json_field(out, "content");
    CHECK(valid_json_object(content));
    const std::string text = json_field(content, "content");
    CHECK(text.find("3|AFTER_BROKEN=must_survive") != std::string::npos);
}

void test_r11_structural_json_file_content() {
    // `read_file("config.json")`: araç sonucunun içeriği kendisi bir JSON nesnesi.
    // Yapısal yol çift kaçışlı `\"db_password\": \"...\"` biçimini de maskeler;
    // tek katmanlı düz metin yolu bu biçimi kaçırıyordu (r11-O02).
    const std::string inner =
        "{"
        "\"ok\":true,\"path\":\"config.json\","
        "\"content\":\"{\\\"db_password\\\": \\\"nested_json_secret_998877\\\", "
        "\\\"api_token\\\": 123456789, \\\"title\\\": \\\"keep me\\\"}\""
        "}";
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "tool");
    cJSON_AddStringToObject(m, "tool_call_id", "call_3");
    cJSON_AddStringToObject(m, "content", inner.c_str());
    char *txt = cJSON_PrintUnformatted(m);
    const std::string msg = txt != 0 ? std::string(txt) : std::string();
    if (txt != 0)
        cJSON_free(txt);
    cJSON_Delete(m);

    // Düz metin yolu (tek katman) bu biçimde SIZDIRIR: yapısal yolun ayırt edici kanıtı.
    CHECK(rasat::redact_secrets(msg, std::string()).find("nested_json_secret_998877") !=
          std::string::npos);

    const std::string out = rasat::redact_message_json(msg, std::string());
    CHECK(valid_json_object(out));
    CHECK(out.find("nested_json_secret_998877") == std::string::npos);
    CHECK(out.find("keep me") != std::string::npos);
    const std::string content = json_field(out, "content");
    CHECK(valid_json_object(content));
    const std::string file_text = json_field(content, "content");
    CHECK(valid_json_object(file_text));
    CHECK(json_field(file_text, "db_password") == std::string(kMarker));
    CHECK(json_field(file_text, "api_token") == std::string(kMarker));
    CHECK(json_field(file_text, "title") == std::string("keep me"));
}

void test_r11_structural_nested_array_and_known_secret() {
    const std::string known = "known_app_key_987654321";
    const std::string inner =
        "[{\"role\":\"user\",\"content\":\"api anahtari " + known + " ve PRIVATE_KEY=pk_live_5555\"}]";
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "tool");
    cJSON_AddStringToObject(m, "content", inner.c_str());
    char *txt = cJSON_PrintUnformatted(m);
    const std::string msg = txt != 0 ? std::string(txt) : std::string();
    if (txt != 0)
        cJSON_free(txt);
    cJSON_Delete(m);

    const std::string out = rasat::redact_message_json(msg, known);
    CHECK(valid_json_object(out));
    CHECK(out.find(known) == std::string::npos);
    CHECK(out.find("pk_live_5555") == std::string::npos);
    CHECK(valid_json_container(json_field(out, "content")));

    // Bilinen değer, düz (JSON olmayan) alanda da maskelenir.
    const std::string user_msg = "{\"role\":\"user\",\"content\":\"anahtar " + known + "\"}";
    const std::string uout = rasat::redact_message_json(user_msg, known);
    CHECK(valid_json_object(uout));
    CHECK(uout.find(known) == std::string::npos);
    CHECK(uout.find(kMarker) != std::string::npos);

    // Sıradan mesaj bayt bayt değişmez.
    const std::string plain = "{\"role\":\"user\",\"content\":\"merhaba dunya\"}";
    CHECK_STR(rasat::redact_message_json(plain, std::string()), plain);
}

void test_r11_structural_fail_closed() {
    // Çözülemeyen satır: düz metin redaktörü uygulanır; geçerli JSON kalmazsa
    // güvenli kayıt yazılır (gizli değer asla satıra dönmez).
    const std::string broken = "{\"role\":\"tool\",\"content\":\"OPENCODE_API_KEY=abc12345\"";
    const std::string out = rasat::redact_message_json(broken, std::string());
    CHECK(valid_json_object(out));
    CHECK(out.find("abc12345") == std::string::npos);
    CHECK(out.find("redaction_error") != std::string::npos);

    // Büyük/küçük harf karışık bozuk JSON'da da gizli değer sızmaz.
    const std::string broken2 = "role=tool DB_PASSWORD=dbpass_leak_123456";
    const std::string out2 = rasat::redact_message_json(broken2, std::string());
    CHECK(valid_json_object(out2));
    CHECK(out2.find("dbpass_leak_123456") == std::string::npos);
}

void test_r11_structural_depth_limit() {
    // 4 katmanlı iç içe JSON: sınır içinde kalan katmanlar gezilir; sınırı aşan
    // katman düz metin redaktöründen geçer (gizli değer yine sızmaz).
    std::string payload = "{\"k\":\"db_password: deep_secret_value_7777\"}";
    for (int i = 0; i < 6; ++i) {
        const std::string inner = "{\"n\":" + payload + "}";
        payload = inner;
    }
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "tool");
    cJSON_AddStringToObject(m, "content", payload.c_str());
    char *txt = cJSON_PrintUnformatted(m);
    const std::string msg = txt != 0 ? std::string(txt) : std::string();
    if (txt != 0)
        cJSON_free(txt);
    cJSON_Delete(m);

    const std::string out = rasat::redact_message_json(msg, std::string());
    CHECK(valid_json_object(out));
    CHECK(out.find("deep_secret_value_7777") == std::string::npos);
}

// ------------------------------------------------- r12-O02 kalan boşluklar

// JSON nesnesindeki anahtar adları (sırayla).
std::vector<std::string> json_keys(const std::string &s) {
    std::vector<std::string> out;
    cJSON *o = cJSON_Parse(s.c_str());
    if (o == 0)
        return out;
    for (const cJSON *it = o->child; it != 0; it = it->next)
        if (it->string != 0)
            out.push_back(std::string(it->string));
    cJSON_Delete(o);
    return out;
}

// Metin alanındaki (`content`) iç JSON nesnesi.
std::string content_of(const std::string &s) {
    cJSON *o = cJSON_Parse(s.c_str());
    if (o == 0)
        return std::string("<parse-hatasi>");
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(o, "content");
    std::string out = cJSON_IsString(it) ? std::string(it->valuestring) : std::string("<yok>");
    cJSON_Delete(o);
    return out;
}

// r12-O02/1: JSON ANAHTAR ADI da taranır. Bilinen etkin anahtar ya da `sk-`
// kalıbı anahtar adında geçiyorsa ad güvenli ve nesnede benzersiz bir adla
// değiştirilir; değerler ham kalmaz.
void test_r12_key_name_secret() {
    const std::string known = "active_live_api_key_99887766";
    const std::string skkey = "sk-12345678901234567890abcd";
    const std::string inner =
        "{\"" + known + "\":\"owner1\",\"" + skkey + "\":\"owner2\"}";
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "tool");
    cJSON_AddStringToObject(m, "tool_call_id", "c_r12_1");
    cJSON_AddStringToObject(m, "content", inner.c_str());
    char *txt = cJSON_PrintUnformatted(m);
    const std::string msg = txt != 0 ? std::string(txt) : std::string();
    if (txt != 0)
        cJSON_free(txt);
    cJSON_Delete(m);

    // Düz metin yolu anahtar adını maskeler mi? (yapısal yolun ayırt edici kanıtı)
    const std::string out = rasat::redact_message_json(msg, known);
    CHECK(valid_json_object(out));
    CHECK(out.find(known) == std::string::npos);
    CHECK(out.find(skkey) == std::string::npos);

    const std::string content = content_of(out);
    CHECK(valid_json_object(content));
    const std::vector<std::string> keys = json_keys(content);
    CHECK(keys.size() == 2);
    if (keys.size() == 2) {
        CHECK(keys[0] != keys[1]); // nesnede benzersiz
        CHECK(keys[0].find("REDACTED_KEY") != std::string::npos);
        CHECK(keys[1].find("REDACTED_KEY") != std::string::npos);
        CHECK(keys[0].compare(0, 1, "[") == 0);
    }
    // Değerler korunur (gizli olan ad, değer değil).
    CHECK(content.find("owner1") != std::string::npos);
    CHECK(content.find("owner2") != std::string::npos);
    // Idempotent.
    CHECK_STR(rasat::redact_message_json(out, known), out);
}

// r12-O02/3: camelCase ve tireli anahtar adları (JSON ve düz metin başlık).
void test_r12_camel_and_hyphen_keys() {
    const std::string inner =
        "{\"apiKey\":\"SECRET_CAMEL_KEY_111\",\"accessToken\":\"SECRET_CAMEL_TOK_222\","
        "\"dbPassword\":\"SECRET_CAMEL_PWD_333\",\"clientSecret\":\"SECRET_CAMEL_SEC_444\","
        "\"x-api-key\":\"SECRET_HYPHEN_555\",\"privateKey\":\"SECRET_CAMEL_PRIV_666\","
        "\"refreshToken\":\"SECRET_CAMEL_REF_777\",\"sessionToken\":\"SECRET_CAMEL_SES_888\","
        "\"secretKey\":\"SECRET_CAMEL_SK_999\",\"authToken\":\"SECRET_CAMEL_AUTH_1010\"}";
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "tool");
    cJSON_AddStringToObject(m, "tool_call_id", "c_r12_2");
    cJSON_AddStringToObject(m, "content", inner.c_str());
    char *txt = cJSON_PrintUnformatted(m);
    const std::string msg = txt != 0 ? std::string(txt) : std::string();
    if (txt != 0)
        cJSON_free(txt);
    cJSON_Delete(m);

    const std::string out = rasat::redact_message_json(msg, std::string());
    CHECK(valid_json_object(out));
    const char *secrets[] = {"SECRET_CAMEL_KEY_111", "SECRET_CAMEL_TOK_222", "SECRET_CAMEL_PWD_333",
                             "SECRET_CAMEL_SEC_444", "SECRET_HYPHEN_555",  "SECRET_CAMEL_PRIV_666",
                             "SECRET_CAMEL_REF_777", "SECRET_CAMEL_SES_888", "SECRET_CAMEL_SK_999",
                             "SECRET_CAMEL_AUTH_1010"};
    for (size_t i = 0; i < sizeof(secrets) / sizeof(secrets[0]); ++i)
        CHECK(out.find(secrets[i]) == std::string::npos);
    // Anahtar adları korunur (gizli olan değerler).
    CHECK(out.find("apiKey") != std::string::npos);
    CHECK(out.find("x-api-key") != std::string::npos);
    const std::string content = content_of(out);
    CHECK(json_field(content, "apiKey") == std::string(kMarker));
    CHECK(json_field(content, "x-api-key") == std::string(kMarker));

    // Düz metin HTTP başlıkları: X-API-Key / X-Auth-Token / api-key.
    const char *flat[] = {"X-API-Key: SECRET_HDR_666", "x-api-key: SECRET_HDR_667",
                          "X-Auth-Token: SECRET_HDR_777", "api-key: SECRET_HDR_778"};
    const char *flat_secrets[] = {"SECRET_HDR_666", "SECRET_HDR_667", "SECRET_HDR_777",
                                  "SECRET_HDR_778"};
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); ++i) {
        const std::string fout = one(flat[i], "");
        CHECK(fout.find(flat_secrets[i]) == std::string::npos);
        CHECK(fout.find(kMarker) != std::string::npos);
    }
    // Aynı satırda iki başlık: ikisi de maskelenir.
    CHECK_STR(one("X-API-Key: hdr_aaaa1111\nX-Auth-Token: hdr_bbbb2222", ""),
              std::string("X-API-Key: ") + kMarker + "\nX-Auth-Token: " + kMarker);

    // camelCase anahtar adları düz metinde (':' ayırıcılı JSON satırı).
    CHECK(one("apiKey: camel_secret_123456", "").find("camel_secret_123456") == std::string::npos);
    CHECK(one("dbPassword=\"db_secret_123456\"", "").find("db_secret_123456") ==
          std::string::npos);
}

// r12-O02/2: gizli anahtar altındaki dizi içi sayı/bool, nesne değeri ve
// yinelenen JSON anahtarının HER örneği maskelenir.
void test_r12_secret_container_and_dup_keys() {
    struct Case {
        const char *inner;
        const char *leak;
    };
    const Case cases[] = {
        {"{\"api_key\":[123456789, true, \"str_sec\"]}", "123456789"},
        {"{\"api_key\":[123456789, true]}", "true"},
        {"{\"db_password\":[987654321]}", "987654321"},
        {"{\"access_token\":{\"nested\":\"deep_secret_value_42\"}}", "deep_secret_value_42"},
        {"{\"api_key\":\"first_sec\",\"api_key\":987654321}", "987654321"},
        {"{\"api_key\":987654321,\"api_key\":\"second_sec\"}", "987654321"},
        {"{\"api_key\":987654321,\"api_key\":123456789}", "123456789"},
        {"{\"x-api-key\":[1.5, false]}", "1.5"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "role", "tool");
        cJSON_AddStringToObject(m, "content", cases[i].inner);
        char *txt = cJSON_PrintUnformatted(m);
        const std::string msg = txt != 0 ? std::string(txt) : std::string();
        if (txt != 0)
            cJSON_free(txt);
        cJSON_Delete(m);

        const std::string out = rasat::redact_message_json(msg, std::string());
        CHECK(valid_json_object(out));
        if (out.find(cases[i].leak) != std::string::npos)
            std::printf("  sizan vaka %zu: %s -> %s\n", i, cases[i].inner, out.c_str());
        CHECK(out.find(cases[i].leak) == std::string::npos);
        const std::string content = content_of(out);
        CHECK(valid_json_object(content));
        CHECK(content.find(kMarker) != std::string::npos);
        // Idempotent.
        CHECK_STR(rasat::redact_message_json(out, std::string()), out);
    }

    // Yinelenen anahtarın ikisi de metinse ikisi de maskelenir.
    const std::string dup_msg =
        "{\"role\":\"tool\",\"content\":\"{\\\"api_key\\\":\\\"dup_first_secret\\\","
        "\\\"api_key\\\":\\\"dup_second_secret\\\"}\"}";
    const std::string dup_out = rasat::redact_message_json(dup_msg, std::string());
    CHECK(valid_json_object(dup_out));
    CHECK(dup_out.find("dup_first_secret") == std::string::npos);
    CHECK(dup_out.find("dup_second_secret") == std::string::npos);

    // Gizli olmayan dizi/nesne değerleri dokunulmaz.
    const std::string plain_msg =
        "{\"role\":\"tool\",\"content\":\"{\\\"items\\\":[1,2,3],\\\"meta\\\":{\\\"a\\\":true}}\"}";
    const std::string plain_out = rasat::redact_message_json(plain_msg, std::string());
    CHECK(valid_json_object(plain_out));
    CHECK(plain_out.find("[1,2,3]") != std::string::npos);
}

// r12-O02/4: tek tırnaklı Authorization / api_key başlıkları.
void test_r12_single_quoted_headers() {
    // Python sözlüğü / curl çıktısı.
    const std::string py = "{'Authorization': 'Bearer SECRET_SQ_BEARER_123'}";
    const std::string py_out = one(py, "");
    CHECK(py_out.find("SECRET_SQ_BEARER_123") == std::string::npos);
    CHECK(py_out.find(kMarker) != std::string::npos);

    // Authorization: Basic 'base64'
    CHECK_STR(one("Authorization: Basic 'dXNlcjpzZWNyZXQ='", ""),
              std::string("Authorization: Basic '") + kMarker + "'");
    CHECK(one("Authorization: Token 'tok_sq_live_abcdef'", "")
              .find("tok_sq_live_abcdef") == std::string::npos);

    // Tek tırnaklı JSON benzeri anahtar: 'api_key': '...'
    const std::string sq_key = one("'api_key': 'sq_secret_value_123'", "");
    CHECK(sq_key.find("sq_secret_value_123") == std::string::npos);
    CHECK(sq_key.find(kMarker) != std::string::npos);
    // Tek tırnaklı anahtar, çift tırnaklı değer.
    CHECK(one("'db_password': \"sqk_secret_value_456\"", "")
              .find("sqk_secret_value_456") == std::string::npos);

    // Yapısal yolda (content alanı içinde) de maskelenir ve JSON geçerli kalır.
    const std::string msg =
        "{\"role\":\"tool\",\"content\":\"{'Authorization': 'Bearer SECRET_SQ_INNER_999'}\"}";
    const std::string out = rasat::redact_message_json(msg, std::string());
    CHECK(valid_json_object(out));
    CHECK(out.find("SECRET_SQ_INNER_999") == std::string::npos);

    // Boş token: değişiklik yok (yanlış pozitif yok).
    CHECK_STR(one("Authorization: Bearer ''", ""), std::string("Authorization: Bearer ''"));
}

// r12-O02/3 yanlış pozitif sınırı: sonek/önek temelli eşleşme, alt dize değil.
void test_r12_false_positive_boundary() {
    const char *normal[] = {
        "KEYBOARD=us-layout",
        "monkey: banana",
        "keyboard-layout: tr",
        "The tokenizer is fast; tokenization stays stable.",
        "passage: read the passage twice",
        "passwd_policy: rotate every 90 days",
        "key: value",
        "{\"title\":\"keep me\",\"keyboardLayout\":\"tr\",\"monkey\":\"banana\"}",
        "{\"items\":[1,2,3],\"ok\":true}",
        "public-key-rotation: monthly",
    };
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i) {
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
    }
    // Yapısal yol da dokunmaz.
    const std::string msg =
        "{\"role\":\"tool\",\"content\":\"{\\\"keyboardLayout\\\":\\\"tr\\\","
        "\\\"monkey\\\":\\\"banana\\\",\\\"title\\\":\\\"keep me\\\"}\"}";
    const std::string out = rasat::redact_message_json(msg, std::string());
    CHECK(valid_json_object(out));
    const std::string content = content_of(out);
    CHECK(json_field(content, "keyboardLayout") == "tr");
    CHECK(json_field(content, "monkey") == "banana");
    CHECK(json_field(content, "title") == "keep me");
    // Sıradan JSON nesnesi bayt bayt değişmez.
    const std::string plain =
        "{\"role\":\"tool\",\"content\":\"{\\\"key\\\":\\\"value\\\",\\\"count\\\":3}\"}";
    CHECK_STR(rasat::redact_message_json(plain, std::string()), plain);
}

// ------------------------------------------------- r13-O01 / r13-O02 dengesi

// JSON nesnesinde üst düzey NESNE alanı (metne serileştirilmiş).
std::string json_object_field(const std::string &s, const char *key) {
    cJSON *o = cJSON_Parse(s.c_str());
    if (o == 0)
        return std::string("<parse-hatasi>");
    cJSON *it = cJSON_GetObjectItemCaseSensitive(o, key);
    std::string out = "<yok>";
    if (cJSON_IsObject(it) != 0) {
        char *txt = cJSON_PrintUnformatted(it);
        if (txt != 0) {
            out.assign(txt);
            cJSON_free(txt);
        }
    }
    cJSON_Delete(o);
    return out;
}

// Araç mesajı: {"role":"tool","content":"<inner>"}.
std::string tool_message(const std::string &inner) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "tool");
    cJSON_AddStringToObject(m, "content", inner.c_str());
    char *txt = cJSON_PrintUnformatted(m);
    std::string out = txt != 0 ? std::string(txt) : std::string();
    if (txt != 0)
        cJSON_free(txt);
    cJSON_Delete(m);
    return out;
}

// r13-O01/1 + /4: JSON içindeki Authorization / Proxy-Authorization / Cookie /
// Set-Cookie / X-Api-Key / X-Auth-Token başlıkları tamamen maskelenir.
void test_r13_json_auth_headers() {
    const std::string inner =
        "{\"headers\":{\"Authorization\":\"Bearer SECRET_JSON_BEARER_111\","
        "\"Proxy-Authorization\":\"Basic dXNlcjpzZWNyZXQyMjI=\","
        "\"Cookie\":\"sid=SECRET_COOKIE_333\","
        "\"Set-Cookie\":\"sid=SECRET_SCOOKIE_444; Path=/\","
        "\"X-Api-Key\":\"SECRET_XAPIKEY_555\","
        "\"X-Auth-Token\":\"SECRET_XAUTHTOK_666\","
        "\"x-api-key\":\"SECRET_XAPIKEY_777\","
        "\"x-auth-token\":\"SECRET_XAUTHTOK_888\","
        "\"authorization\":\"Basic SECRET_LOWER_BASIC_999\"}}";
    const std::string out = rasat::redact_message_json(tool_message(inner), std::string());
    CHECK(valid_json_object(out));

    const char *leaks[] = {"SECRET_JSON_BEARER_111", "dXNlcjpzZWNyZXQyMjI=", "SECRET_COOKIE_333",
                           "SECRET_SCOOKIE_444", "SECRET_XAPIKEY_555", "SECRET_XAUTHTOK_666",
                           "SECRET_XAPIKEY_777", "SECRET_XAUTHTOK_888", "SECRET_LOWER_BASIC_999"};
    for (size_t i = 0; i < sizeof(leaks) / sizeof(leaks[0]); ++i) {
        if (out.find(leaks[i]) != std::string::npos)
            std::printf("  r13 sizan baslik %zu: %s\n", i, out.c_str());
        CHECK(out.find(leaks[i]) == std::string::npos);
    }

    const std::string content = content_of(out);
    CHECK(valid_json_object(content));
    const std::string headers = json_object_field(content, "headers");
    CHECK(valid_json_object(headers));
    CHECK(json_field(headers, "Authorization") == std::string(kMarker));
    CHECK(json_field(headers, "Proxy-Authorization") == std::string(kMarker));
    CHECK(json_field(headers, "Cookie") == std::string(kMarker));
    CHECK(json_field(headers, "Set-Cookie") == std::string(kMarker));
    CHECK(json_field(headers, "X-Api-Key") == std::string(kMarker));
    CHECK(json_field(headers, "x-auth-token") == std::string(kMarker));
    // Başlık ADLARI korunur (gizli olan değerler).
    CHECK(headers.find("Authorization") != std::string::npos);
    CHECK(headers.find("Set-Cookie") != std::string::npos);

    // Düz metin başlık satırları.
    CHECK(one("Cookie: sid=SECRET_COOKIE_FLAT", "").find("SECRET_COOKIE_FLAT") ==
          std::string::npos);
    CHECK(one("Set-Cookie: sid=SECRET_SCOOKIE_FLAT; HttpOnly", "")
              .find("SECRET_SCOOKIE_FLAT") == std::string::npos);
    CHECK(one("authorization: SECRET_PLAIN_AUTH_123", "").find("SECRET_PLAIN_AUTH_123") ==
          std::string::npos);

    // Idempotent.
    CHECK_STR(rasat::redact_message_json(out, std::string()), out);
}

// r13-O01/2: çoğul sır anahtarları (son sözcük çoğul + güvenlik bağlamlı önek).
void test_r13_plural_secret_keys() {
    const std::string inner =
        "{\"api_keys\":[\"SEC_PLURAL_1\"],\"additional_api_keys\":[\"SEC_PLURAL_1B\"],"
        "\"private_keys\":[\"SEC_PLURAL_2\"],\"secret_keys\":[\"SEC_PLURAL_3\"],"
        "\"access_keys\":[\"SEC_PLURAL_4\"],\"access_tokens\":[\"SEC_PLURAL_5\"],"
        "\"auth_tokens\":[\"SEC_PLURAL_6\"],\"refresh_tokens\":[\"SEC_PLURAL_7\"],"
        "\"session_tokens\":[\"SEC_PLURAL_8\"],\"id_tokens\":[\"SEC_PLURAL_9\"],"
        "\"bearer_tokens\":[\"SEC_PLURAL_10\"],\"passwords\":[\"SEC_PLURAL_11\"],"
        "\"secrets\":[\"SEC_PLURAL_12\"],\"client_secrets\":[\"SEC_PLURAL_13\"],"
        "\"db_passwords\":[\"SEC_PLURAL_14\"]}";
    const std::string out = rasat::redact_message_json(tool_message(inner), std::string());
    CHECK(valid_json_object(out));
    const char *leaks[] = {"SEC_PLURAL_1\"", "SEC_PLURAL_1B", "SEC_PLURAL_2", "SEC_PLURAL_3",
                           "SEC_PLURAL_4", "SEC_PLURAL_5", "SEC_PLURAL_6", "SEC_PLURAL_7",
                           "SEC_PLURAL_8", "SEC_PLURAL_9", "SEC_PLURAL_10", "SEC_PLURAL_11",
                           "SEC_PLURAL_12", "SEC_PLURAL_13", "SEC_PLURAL_14"};
    for (size_t i = 0; i < sizeof(leaks) / sizeof(leaks[0]); ++i) {
        if (out.find(leaks[i]) != std::string::npos)
            std::printf("  r13 sizan cogul anahtar %zu: %s\n", i, out.c_str());
        CHECK(out.find(leaks[i]) == std::string::npos);
    }
    const std::string content = content_of(out);
    CHECK(valid_json_object(content));
    CHECK(content.find(kMarker) != std::string::npos);
    // Idempotent.
    CHECK_STR(rasat::redact_message_json(out, std::string()), out);
}

// r13-O01/2: token SAYAÇLARI korunur (yanlış pozitif olmamalı).
void test_r13_token_counters_preserved() {
    const std::string inner =
        "{\"max_tokens\":4096,\"prompt_tokens\":120,\"completion_tokens\":30,"
        "\"total_tokens\":1234,\"num_tokens\":7,\"token_count\":8}";
    const std::string in = tool_message(inner);
    CHECK_STR(rasat::redact_message_json(in, std::string()), in);
    // Düz metin sayaç satırları da korunur.
    const char *flat[] = {"max_tokens: 4096", "prompt_tokens=120", "completion_tokens: 30",
                          "total_tokens = 1234", "num_tokens: 7"};
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); ++i)
        CHECK_STR(one(flat[i], ""), std::string(flat[i]));
}

// r13-O01: sonekli sır anahtarları (sözcük konumundan bağımsız güçlü işaret).
void test_r13_suffixed_secret_keys() {
    const std::string inner =
        "{\"api_key_v2\":\"SEC_V2_1\",\"secret_value\":\"SEC_VAL_2\","
        "\"password_hash\":\"SEC_HASH_3\",\"db_password_old\":\"SEC_OLD_4\","
        "\"auth_token_old\":\"SEC_AUTHOLD_5\",\"private_key_pem\":\"SEC_PEMPEM_6\"}";
    const std::string out = rasat::redact_message_json(tool_message(inner), std::string());
    CHECK(valid_json_object(out));
    const char *leaks[] = {"SEC_V2_1", "SEC_VAL_2", "SEC_HASH_3", "SEC_OLD_4", "SEC_AUTHOLD_5",
                           "SEC_PEMPEM_6"};
    for (size_t i = 0; i < sizeof(leaks) / sizeof(leaks[0]); ++i) {
        if (out.find(leaks[i]) != std::string::npos)
            std::printf("  r13 sizan sonekli anahtar %zu: %s\n", i, out.c_str());
        CHECK(out.find(leaks[i]) == std::string::npos);
    }
    const std::string content = content_of(out);
    CHECK(valid_json_object(content));
    CHECK(json_field(content, "api_key_v2") == std::string(kMarker));
    CHECK(json_field(content, "password_hash") == std::string(kMarker));
}

// r13-O02: yaygın ZARARSIZ anahtarlar maskelenmez (false positive dengesi).
void test_r13_benign_key_false_positive() {
    const std::string inner =
        "{\"primary_key\":\"id\",\"foreign_key\":\"user_id\",\"sort_key\":\"created_at\","
        "\"cache_key\":\"users_v1\",\"partition_key\":\"2026-12\","
        "\"public_key\":\"ssh-ed25519 AAAA\",\"shortcut_key\":\"Ctrl+S\","
        "\"hot_key\":\"hk_1\",\"unique_key\":\"uk_1\",\"next_page_token\":\"page_2\","
        "\"stop_token\":\"eos\",\"pad_token\":\"pad\",\"eos_token\":\"bos_eos\","
        "\"current_pwd\":\"/home/deniz\",\"old_pwd\":\"/home/old\","
        "\"working_dir_pwd\":\"C:/work\"}";
    const std::string in = tool_message(inner);
    CHECK_STR(rasat::redact_message_json(in, std::string()), in);

    // Düz metin biçimleri de korunur.
    const char *flat[] = {"primary_key = id", "sort_key: created_at", "cache_key: users_v1",
                          "public_key: ssh-ed25519 AAAA", "shortcut_key: Ctrl+S",
                          "current_pwd = /home/deniz", "old_pwd = /home/old",
                          "next_page_token: page_2", "stop_token: eos",
                          "foreign_key: user_id", "partition_key: 2026-12"};
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); ++i)
        CHECK_STR(one(flat[i], ""), std::string(flat[i]));

    // `key`/`token`/`pwd` son sözcüğü tek başına yetmez: güvenlik bağlamlı önek
    // varsa maskelenir (aynı testte olumlu taraf).
    CHECK(one("api_key: SEC_CTX_1", "").find("SEC_CTX_1") == std::string::npos);
    CHECK(one("session_key: SEC_CTX_2", "").find("SEC_CTX_2") == std::string::npos);
    CHECK(one("user_pwd: SEC_CTX_3", "").find("SEC_CTX_3") == std::string::npos);
}

// r13-O01/3: JSON ANAHTAR ADI tam düz metin redaktöründen geçirilir; Bearer /
// Basic / PEM / sk- / bilinen anahtar içeren ad güvenli ada çevrilir.
void test_r13_key_name_secret_patterns() {
    const std::string known = "known_live_key_1234567890";
    const std::string inner =
        "{\"Authorization: Bearer KEYNAME_BEARER_999\":\"v1\","
        "\"-----BEGIN RSA PRIVATE KEY-----KEYNAME_PEM_888-----END RSA PRIVATE KEY-----\":\"v2\","
        "\"Basic KEYNAME_BASIC_777\":\"v3\",\"" +
        known + "\":\"v4\"}";
    const std::string out = rasat::redact_message_json(tool_message(inner), known);
    CHECK(valid_json_object(out));
    const char *leaks[] = {"KEYNAME_BEARER_999", "KEYNAME_PEM_888", "KEYNAME_BASIC_777", "known_live_key_1234567890"};
    for (size_t i = 0; i < sizeof(leaks) / sizeof(leaks[0]); ++i) {
        if (out.find(leaks[i]) != std::string::npos)
            std::printf("  r13 anahtar adinda sizan %zu: %s\n", i, out.c_str());
        CHECK(out.find(leaks[i]) == std::string::npos);
    }
    const std::string content = content_of(out);
    CHECK(valid_json_object(content));
    const std::vector<std::string> keys = json_keys(content);
    CHECK(keys.size() == 4);
    for (size_t i = 0; i < keys.size(); ++i)
        CHECK(keys[i].find("REDACTED_KEY") != std::string::npos);
    // Değerler korunur (gizli olan ad).
    CHECK(content.find("v1") != std::string::npos);
    CHECK(content.find("v4") != std::string::npos);
    // Idempotent.
    CHECK_STR(rasat::redact_message_json(out, known), out);

    // Zararsız anahtar adları yeniden adlandırılmaz.
    const std::string benign = tool_message("{\"sort_key\":\"created_at\"}");
    CHECK_STR(rasat::redact_message_json(benign, std::string()), benign);
}

// r13-O01/4: `Bearer|Basic|Token` + >=16 baytlık belirteç, anahtar adından ve
// önündeki `authorization` sözcüğünden bağımsız maskelenir; kısa belirteç ve
// sıradan metin korunur.
void test_r13_value_scheme_prefix() {
    const std::string inner =
        "{\"note\":\"Bearer SECRET_VALUE_BEARER_123456\","
        "\"tip\":\"Basic dXNlcjpzZWNyZXQyMjI=\","
        "\"hint\":\"Token SECRET_VALUE_TOKEN_123456\"}";
    const std::string out = rasat::redact_message_json(tool_message(inner), std::string());
    CHECK(valid_json_object(out));
    CHECK(out.find("SECRET_VALUE_BEARER_123456") == std::string::npos);
    CHECK(out.find("dXNlcjpzZWNyZXQyMjI=") == std::string::npos);
    CHECK(out.find("SECRET_VALUE_TOKEN_123456") == std::string::npos);
    const std::string content = content_of(out);
    CHECK(valid_json_object(content));
    CHECK(json_field(content, "note") == std::string("Bearer ") + kMarker);

    // Düz metin: şema adı korunur, yalnız belirteç maskelenir.
    CHECK_STR(one("Bearer abcdefghijklmnop", ""), std::string("Bearer ") + kMarker);
    CHECK_STR(one("Basic ZGVtbzpwYXNzd29yZA==", ""), std::string("Basic ") + kMarker);
    // Kısa belirteç / sıradan metin yanlış pozitif üretmez.
    CHECK_STR(one("Bearer kisa", ""), std::string("Bearer kisa"));
    CHECK_STR(one("Bearer semasi anlatildi.", ""), std::string("Bearer semasi anlatildi."));
    CHECK_STR(one("Basic authentication is explained in the docs.", ""),
              std::string("Basic authentication is explained in the docs."));
    CHECK_STR(one("Tokenization stays stable.", ""), std::string("Tokenization stays stable."));
}

// ------------------------------------------------- r14-O01 / r14-O02

// r14-O01/1: kısaltmalı camelCase adlar sözcüklere ayrılır (DBPassword ->
// db,password; SSHKey -> ssh,key; APIKeys -> api,keys; ClientIDSecret ->
// client,id,secret). Büyük harf dizisinin SON büyük harfi yeni sözcüğe geçer;
// dizinin sonu gelmiyorsa (KEYBOARD) bölünme olmaz.
void test_r14_abbrev_key_names() {
    const std::string inner =
        "{\"DBPassword\":\"SEC_ABBR_1\",\"SSHKey\":\"SEC_ABBR_2\",\"AWSSecret\":\"SEC_ABBR_3\","
        "\"JWTToken\":\"SEC_ABBR_4\",\"APIKeys\":[\"SEC_ABBR_5\"],"
        "\"ClientIDSecret\":\"SEC_ABBR_6\",\"SMTPPassword\":\"SEC_ABBR_7\"}";
    const std::string out = rasat::redact_message_json(tool_message(inner), std::string());
    CHECK(valid_json_object(out));
    const char *leaks[] = {"SEC_ABBR_1", "SEC_ABBR_2", "SEC_ABBR_3", "SEC_ABBR_4",
                           "SEC_ABBR_5", "SEC_ABBR_6", "SEC_ABBR_7"};
    for (size_t i = 0; i < sizeof(leaks) / sizeof(leaks[0]); ++i) {
        if (out.find(leaks[i]) != std::string::npos)
            std::printf("  r14 sizan kisaltma %zu: %s\n", i, out.c_str());
        CHECK(out.find(leaks[i]) == std::string::npos);
    }
    const std::string content = content_of(out);
    CHECK(valid_json_object(content));
    CHECK(json_field(content, "DBPassword") == std::string(kMarker));
    CHECK(json_field(content, "SSHKey") == std::string(kMarker));
    CHECK(json_field(content, "AWSSecret") == std::string(kMarker));
    CHECK(json_field(content, "JWTToken") == std::string(kMarker));
    CHECK(json_field(content, "ClientIDSecret") == std::string(kMarker));
    // Anahtar adları korunur (gizli olan değerler).
    CHECK(content.find("ClientIDSecret") != std::string::npos);

    // Düz .env / set biçimi.
    const char *flat[] = {"DBPassword=env_secret_123456", "SSHKey=env_key_abcdef123456",
                          "AWSSecret=env_aws_12345678", "JWTToken=env_jwt_1234567890",
                          "APIKeys=env_keys_1234567", "ClientIDSecret=env_sid_1234567"};
    const char *flat_secrets[] = {"env_secret_123456", "env_key_abcdef123456", "env_aws_12345678",
                                  "env_jwt_1234567890", "env_keys_1234567", "env_sid_1234567"};
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); ++i) {
        const std::string fout = one(flat[i], "");
        if (fout.find(flat_secrets[i]) != std::string::npos)
            std::printf("  r14 sizan duz kisaltma %zu: %s\n", i, fout.c_str());
        CHECK(fout.find(flat_secrets[i]) == std::string::npos);
    }

    // Zararsız camelCase/kısaltma adları bozulmaz (bölünse de sır sayılmaz).
    const char *normal[] = {"See XMLHttpRequest and HTTPServer docs",
                            "KEYBOARD=us-layout",
                            "handshakeTimeout=250",
                            "public-key-rotation: monthly",
                            "{\"tokenizer\":\"fast\",\"keyboardLayout\":\"tr\"}",
                            "{\"XMLHttpRequest\":\"keep\",\"HTTPServer\":\"keep\"}"};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// r14-O01/2 + /4: ek gizli adlar — jwt, passphrase, bağlamlı `pass`, auth
// başlığı (`auth_header`), `bearer` anahtarı; connection_string/dsn/
// database_url değerindeki URL parolası; JSON ve düz metin biçimleri.
void test_r14_extra_secret_names() {
    const std::string inner =
        "{\"jwt\":\"SEC_JWT_1\",\"access_jwt\":\"SEC_JWT_2\",\"passphrase\":\"SEC_PASS_1\","
        "\"ssh_passphrase\":\"SEC_PASS_2\",\"db_pass\":\"SEC_DBPASS_1\","
        "\"smtp_pass\":\"SEC_SMTP_1\",\"mysql_pass\":\"SEC_MYSQL_1\",\"pg_pass\":\"SEC_PG_1\","
        "\"redis_pass\":\"SEC_REDIS_1\",\"webhook_secret\":\"SEC_WEBHOOK_1\","
        "\"signing_key\":\"SEC_SIGNING_1\",\"ssh_key\":\"SEC_SSHKEY_1\","
        "\"ssh_private_key\":\"SEC_SSHPKEY_1\",\"credentials\":\"SEC_CRED_1\","
        "\"credential\":\"SEC_CRED_2\",\"auth_header\":\"SEC_AUTHHDR_1\","
        "\"bearer\":\"SEC_BEARERKEY_1\","
        "\"connection_string\":\"Server=db;User Id=sa;Password=SEC_CONN_1;\","
        "\"database_url\":\"postgres://app:SEC_URLPWD_1@db.internal:5432/app\","
        "\"dsn\":\"mysql://root:SEC_URLPWD_2@localhost/shop\"}";
    const std::string out = rasat::redact_message_json(tool_message(inner), std::string());
    CHECK(valid_json_object(out));
    const char *leaks[] = {"SEC_JWT_1",    "SEC_JWT_2",     "SEC_PASS_1",   "SEC_PASS_2",
                           "SEC_DBPASS_1", "SEC_SMTP_1",    "SEC_MYSQL_1",  "SEC_PG_1",
                           "SEC_REDIS_1",  "SEC_WEBHOOK_1", "SEC_SIGNING_1", "SEC_SSHKEY_1",
                           "SEC_SSHPKEY_1", "SEC_CRED_1",   "SEC_CRED_2",   "SEC_AUTHHDR_1",
                           "SEC_BEARERKEY_1", "SEC_CONN_1",  "SEC_URLPWD_1", "SEC_URLPWD_2"};
    for (size_t i = 0; i < sizeof(leaks) / sizeof(leaks[0]); ++i) {
        if (out.find(leaks[i]) != std::string::npos)
            std::printf("  r14 sizan ek ad %zu: %s\n", i, out.c_str());
        CHECK(out.find(leaks[i]) == std::string::npos);
    }
    const std::string content = content_of(out);
    CHECK(valid_json_object(content));
    CHECK(json_field(content, "jwt") == std::string(kMarker));
    CHECK(json_field(content, "passphrase") == std::string(kMarker));
    CHECK(json_field(content, "db_pass") == std::string(kMarker));
    CHECK(json_field(content, "auth_header") == std::string(kMarker));
    // Bağlantı dizesi adları değeri bütünüyle maskeler (içinde parola var).
    CHECK(json_field(content, "database_url") == std::string(kMarker));
    CHECK(json_field(content, "connection_string") == std::string(kMarker));
    CHECK(json_field(content, "dsn") == std::string(kMarker));

    // Düz metin / .env biçimleri.
    const char *flat[] = {"jwt: SEC_JWT_FLAT_1",
                          "PASSPHRASE=SEC_PASS_FLAT_1",
                          "DB_PASS=SEC_DBPASS_FLAT_1",
                          "smtp_pass: SEC_SMTP_FLAT_1",
                          "JWT=SEC_JWT_ENV_1",
                          "auth_header: SEC_AUTHHDR_FLAT_1",
                          "BEARER=SEC_BEARER_FLAT_1",
                          "DSN=postgres://user:SEC_URLPWD_FLAT_1@db.local/app"};
    const char *flat_secrets[] = {"SEC_JWT_FLAT_1",  "SEC_PASS_FLAT_1",     "SEC_DBPASS_FLAT_1",
                                  "SEC_SMTP_FLAT_1", "SEC_JWT_ENV_1",       "SEC_AUTHHDR_FLAT_1",
                                  "SEC_BEARER_FLAT_1", "SEC_URLPWD_FLAT_1"};
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); ++i) {
        const std::string fout = one(flat[i], "");
        if (fout.find(flat_secrets[i]) != std::string::npos)
            std::printf("  r14 sizan duz ek ad %zu: %s\n", i, fout.c_str());
        CHECK(fout.find(flat_secrets[i]) == std::string::npos);
    }

    // Tek başına `pass` bayrak DEĞİL; `bypass` / `compass` / JWT metadata adları
    // zararsız kalır.
    const char *normal[] = {"{\"pass\":\"hunter2\"}",
                            "bypass: true",
                            "compass: north",
                            "{\"jwt_algorithm\":\"RS256\",\"jwt_issuer\":\"acme\"}",
                            "passwordless: true",
                            "passage: read the passage twice"};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// r14-O01/3 + r20-K03: herhangi bir metinde `scheme://USERINFO@host` -> yetki
// bölümünün TAMAMI (kullanıcı:parola) maskelenir. r20-K03 yapısal kuralı:
// e-posta istisnası / host:port sezgisi / tırnak eşleştirme kaldırıldı, şüphede
// maskele; bu yüzden kullanıcı adı da görünmez.
void test_r14_url_credentials() {
    CHECK_STR(one("baglanti: postgres://admin:secretpass99@db.local:5432/app son", ""),
              std::string("baglanti: postgres://") + kMarker + "@db.local:5432/app son");
    CHECK_STR(one("https://user:pw123@example.com/path", ""),
              std::string("https://") + kMarker + "@example.com/path");
    CHECK_STR(one("ftp://deploy:hunter2@ftp.example.com/x", ""),
              std::string("ftp://") + kMarker + "@ftp.example.com/x");
    // Parolasız tek parça: yetki bölümü uzunluk ayrımı yapılmadan maskelenir.
    CHECK_STR(one("https://abcdefghijklmnop1234@host/path", ""),
              std::string("https://") + kMarker + "@host/path");
    CHECK_STR(one("https://abc@host/x", ""), std::string("https://") + kMarker + "@host/x");
    // Yetki bölümünde '@' yoksa (port, e-posta, yol içindeki '@') dokunulmaz.
    const char *normal[] = {"http://example.com:8080/x", "mail: user@example.com",
                            "https://example.com/page@2", "ayirici: :// burada",
                            "user:@host"};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
    // Idempotent (ikinci geçiş aynı çıktı).
    const std::string u = one("https://user:pw123@example.com/path", "");
    CHECK_STR(one(u, ""), u);
}

// r14-O02: `Bearer` / `Basic` / `Token` şemasından sonra en az bir boşluk ya da
// sekme gelmeli; aksi halde maskeleme yok (token-based-authentication,
// basic.configuration, basic:... korunur).
void test_r14_scheme_requires_space() {
    const char *normal[] = {"Use token-based-authentication for APIs",
                            "Enable basic-authentication-flow in config",
                            "Check bearer-token-validation module",
                            "Header basic:application/json-patch+json",
                            "Open basic.configuration.example.json",
                            "Read Basic https://example.com/documentation",
                            "See basic authentication_handler class",
                            "Tokenization stays stable.",
                            "Bearer semasi anlatildi."};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i) {
        if (one(normal[i], "") != std::string(normal[i]))
            std::printf("  r14-O02 yanlis pozitif %zu: %s -> %s\n", i, normal[i],
                        one(normal[i], "").c_str());
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
    }
    // Gerçek belirteçler hâlâ maskelenir (boşluk + >=16 bayt).
    CHECK_STR(one("Bearer abcdefghijklmnop", ""), std::string("Bearer ") + kMarker);
    CHECK_STR(one("Basic ZGVtbzpwYXNzd29yZA==", ""), std::string("Basic ") + kMarker);
    CHECK_STR(one("Token SECRET_VALUE_TOKEN_123456", ""),
              std::string("Token ") + kMarker);
    CHECK_STR(one("Bearer\tabcdefghijklmnop", ""), std::string("Bearer\t") + kMarker);
}

// ------------------------------------------------- r16-K03 / r16-O02 sızıntıları

// r16-K03/1: `DSN=`, `CONNECTIONSTRING=`, `DATABASEURL=` (büyük/küçük harf
// varyantları ve JSON anahtarı) maskelenir; ';' ile ayrılmış ODBC/ADO bağlantı
// dizesindeki `Pwd=` / `Password=` / `pwd=` değerleri de maskelenir.
void test_r16_dsn_and_connection_strings() {
    const char *flat[] = {
        "DSN=odbc_secret_token_9999",
        "dsn=lower_secret_dsn_1234",
        "Dsn=mixed_secret_dsn_5678",
        "CONNECTIONSTRING=Server=db;Uid=sa;Pwd=SuperSecret99;",
        "connectionstring=server=db;uid=sa;pwd=LowerPwdSecret77;",
        "ConnectionString=Server=db;Uid=sa;Password=MixedPwdSecret88;",
        "DATABASEURL=opaque_secret_conn_9999",
        "databaseUrl=opaque_secret_conn_8888",
        "Server=db;Uid=sa;Pwd=ListSecret99;",
        "Server=db;Uid=sa;password=ListSecret88;",
    };
    const char *secrets[] = {
        "odbc_secret_token_9999", "lower_secret_dsn_1234", "mixed_secret_dsn_5678",
        "SuperSecret99",          "LowerPwdSecret77",      "MixedPwdSecret88",
        "opaque_secret_conn_9999", "opaque_secret_conn_8888", "ListSecret99", "ListSecret88",
    };
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); ++i) {
        const std::string out = one(flat[i], "");
        if (out.find(secrets[i]) != std::string::npos)
            std::printf("  r16-K03 sizan conn adi %zu: %s -> %s\n", i, flat[i], out.c_str());
        CHECK(out.find(secrets[i]) == std::string::npos);
        CHECK(out.find(kMarker) != std::string::npos);
    }

    // JSON anahtarı olarak da (yapısal yol: değer bütünüyle maskelenir).
    const std::string inner =
        "{\"DSN\":\"json_dsn_secret_111\","
        "\"connectionString\":\"Server=db;Pwd=json_conn_secret_222;\","
        "\"DATABASEURL\":\"json_dburl_secret_333\","
        "\"CONNECTIONSTRING\":\"Server=db;Uid=sa;Password=json_conn_secret_444;\"}";
    const std::string out = rasat::redact_message_json(tool_message(inner), std::string());
    CHECK(valid_json_object(out));
    const char *json_leaks[] = {"json_dsn_secret_111", "json_conn_secret_222",
                                "json_dburl_secret_333", "json_conn_secret_444"};
    for (size_t i = 0; i < sizeof(json_leaks) / sizeof(json_leaks[0]); ++i) {
        if (out.find(json_leaks[i]) != std::string::npos)
            std::printf("  r16-K03 sizan JSON conn adi %zu: %s\n", i, out.c_str());
        CHECK(out.find(json_leaks[i]) == std::string::npos);
    }
    const std::string content = content_of(out);
    CHECK(valid_json_object(content));
    CHECK(json_field(content, "DSN") == std::string(kMarker));
    CHECK(json_field(content, "connectionString") == std::string(kMarker));
    CHECK(json_field(content, "DATABASEURL") == std::string(kMarker));
    CHECK(json_field(content, "CONNECTIONSTRING") == std::string(kMarker));

    // Düz JSON satırı (yapısal olmayan yol) da maskeler.
    CHECK(one("{\"DSN\":\"flat_json_dsn_secret_555\"}", "").find("flat_json_dsn_secret_555") ==
          std::string::npos);

    // Yanlış pozitif: parolasız küçük harfli pwd ortam satırı ve zararsız anahtarlar.
    const char *normal[] = {"pwd=/home/deniz", "current_pwd = /home/deniz",
                            "primary_key = id", "sort_key: created_at"};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// r16-K03/2: URL kimlik bilgisi parolası `, ; ( ) & ' ! * + $ =` içerse de,
// JSON içinde kaçışlı `\"` / `\\` olsa da maskelenir. Yetki bölümü yalnız
// boşluk/satır sonu/'/'/'?'/'#' ile biter; `@` en sondaki `@` ile eşleşir.
void test_r16_url_password_specials() {
    const char specials[] = {',', ';', '(', ')', '&', '\'', '!', '*', '+', '$', '='};
    for (size_t i = 0; i < sizeof(specials) / sizeof(specials[0]); ++i) {
        const std::string pass = std::string("pa") + specials[i] + "ss99";
        const std::string in = "https://user:" + pass + "@example.com/api";
        const std::string out = one(in, "");
        if (out.find(pass) != std::string::npos)
            std::printf("  r16-K03 sizan URL ozel %zu: %s -> %s\n", i, in.c_str(), out.c_str());
        CHECK(out.find(pass) == std::string::npos);
        CHECK_STR(out, std::string("https://") + kMarker + "@example.com/api");
    }

    // Parola içindeki '@': sondaki '@' kullanıcı bilgisini bitirir.
    CHECK_STR(one("https://user:p@ss@host/app", ""),
              std::string("https://") + kMarker + "@host/app");
    CHECK_STR(one("postgres://admin:S3cr3t,Pass!@db.internal:5432/app", ""),
              std::string("postgres://") + kMarker + "@db.internal:5432/app");

    // Düz metinde JSON kaçışlı `\"` / `\\` parola içinde kalır (JSON geçerli).
    const std::string dq = "{\"url\":\"https://user:sec\\\"ret99@example.com/api\"}";
    const std::string dq_out = one(dq, "");
    CHECK(valid_json_object(dq_out));
    CHECK(dq_out.find("ret99") == std::string::npos);
    CHECK(dq_out.find(std::string("https://") + kMarker + "@example.com/api") !=
          std::string::npos);

    const std::string bs = "{\"url\":\"https://user:sec\\\\ret99@example.com/api\"}";
    const std::string bs_out = one(bs, "");
    CHECK(valid_json_object(bs_out));
    CHECK(bs_out.find("ret99") == std::string::npos);
    CHECK(bs_out.find(std::string("https://") + kMarker + "@example.com/api") !=
          std::string::npos);

    CHECK(one("https://user:pa\\ssword@example.com/api", "").find("pa\\ssword") ==
          std::string::npos);

    // Yapısal yol: çözülmüş yaprakta ham '"' ve '\\' parolanın parçasıdır.
    cJSON *inner = cJSON_CreateObject();
    cJSON_AddStringToObject(inner, "url", "https://user:sec\"ret99@example.com/api");
    cJSON_AddStringToObject(inner, "bs", "https://user:sec\\ret99@example.com/api");
    char *itxt = cJSON_PrintUnformatted(inner);
    const std::string inner_txt = itxt != 0 ? std::string(itxt) : std::string();
    if (itxt != 0)
        cJSON_free(itxt);
    cJSON_Delete(inner);

    const std::string msg_out =
        rasat::redact_message_json(tool_message(inner_txt), std::string());
    CHECK(valid_json_object(msg_out));
    CHECK(msg_out.find("ret99") == std::string::npos);
    const std::string content = content_of(msg_out);
    CHECK(valid_json_object(content));
    CHECK(json_field(content, "url") ==
          std::string("https://") + kMarker + "@example.com/api");
    CHECK(json_field(content, "bs") ==
          std::string("https://") + kMarker + "@example.com/api");

    // Yanlış pozitif: yetki bölümünde '@' yok; e-posta/sorgu içindeki '@' URL
    // yetkisi değildir. (`https://abc@host/x` artık r20-K03 yapısal kuralıyla
    // maskelenir: şüphede maskele — raporda FP olarak listelendi.)
    const char *normal[] = {"user@host",
                            "mail: user@example.com",
                            "iletisim: alice@example.com adresine yazin",
                            "http://host/path?a=b",
                            "https://example.com/page@2",
                            "http://example.com:8080/x",
                            "https://example.com/?mail=a@b.com"};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// r16-O02/1: tamamen küçük harfli GEÇERLİ base64 Basic kimlik bilgisi
// (>=16 bayt, çözülen içerikte ':') maskelenir; düz İngilizce yanlış pozitif yok.
void test_r16_basic_lowercase() {
    // base64("k:jk:jk:jk:j") == "azpqazpqazpqazpq"; base64("k:jk:mk:nk:o") ==
    // "azpqazptazpuazpv".
    CHECK_STR(one("Header: Basic azpqazpqazpqazpq", ""),
              std::string("Header: Basic ") + kMarker);
    CHECK_STR(one("Basic azpqazptazpuazpv", ""), std::string("Basic ") + kMarker);

    const std::string json = "{\"role\":\"tool\",\"content\":\"Basic azpqazpqazpqazpq\"}";
    const std::string out = one(json, "");
    CHECK(valid_json_object(out));
    CHECK(out.find("azpqazpqazpqazpq") == std::string::npos);

    const std::string structural =
        rasat::redact_message_json(tool_message("Basic azpqazpqazpqazpq"), std::string());
    CHECK(valid_json_object(structural));
    CHECK(structural.find("azpqazpqazpqazpq") == std::string::npos);

    // Yanlış pozitif: düz İngilizce ("Basic idea", "Basic authentication_handler").
    const char *normal[] = {"Basic idea", "Basic authentication is explained in the docs.",
                            "See basic authentication_handler class"};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// r16-O02/2: rakamlı kısaltma (OAUTH2Token, S3Key) ve ayırıcısız büyük harf
// birleşik adlar (DBPASSWORD, SSHKEY, ... ) maskelenir; TOKENIZER / KEYBOARD /
// PASSPORT maskelenmez.
void test_r16_compound_key_names() {
    const std::string inner =
        "{\"OAUTH2Token\":\"ya29_secret_oauth_token_123\","
        "\"oauth2_token\":\"ya29_secret_oauth_token_456\","
        "\"S3Key\":\"AKIA_SECRET_KEY_123456\","
        "\"DBPASSWORD\":\"SEC_COMP_DB_1\",\"SSHKEY\":\"SEC_COMP_SSH_2\","
        "\"APITOKEN\":\"SEC_COMP_API_3\",\"AUTHTOKEN\":\"SEC_COMP_AUTH_4\","
        "\"ACCESSTOKEN\":\"SEC_COMP_ACCESS_5\",\"CLIENTSECRET\":\"SEC_COMP_CLIENT_6\","
        "\"SECRETKEY\":\"SEC_COMP_SECRET_7\",\"PRIVATEKEY\":\"SEC_COMP_PRIV_8\"}";
    const std::string out = rasat::redact_message_json(tool_message(inner), std::string());
    CHECK(valid_json_object(out));
    const char *leaks[] = {"ya29_secret_oauth_token_123", "ya29_secret_oauth_token_456",
                           "AKIA_SECRET_KEY_123456",       "SEC_COMP_DB_1",
                           "SEC_COMP_SSH_2",               "SEC_COMP_API_3",
                           "SEC_COMP_AUTH_4",              "SEC_COMP_ACCESS_5",
                           "SEC_COMP_CLIENT_6",            "SEC_COMP_SECRET_7",
                           "SEC_COMP_PRIV_8"};
    for (size_t i = 0; i < sizeof(leaks) / sizeof(leaks[0]); ++i) {
        if (out.find(leaks[i]) != std::string::npos)
            std::printf("  r16-O02 sizan birlesik ad %zu: %s\n", i, out.c_str());
        CHECK(out.find(leaks[i]) == std::string::npos);
    }
    const std::string content = content_of(out);
    CHECK(valid_json_object(content));
    CHECK(json_field(content, "OAUTH2Token") == std::string(kMarker));
    CHECK(json_field(content, "S3Key") == std::string(kMarker));
    CHECK(json_field(content, "DBPASSWORD") == std::string(kMarker));
    CHECK(json_field(content, "CLIENTSECRET") == std::string(kMarker));

    // Düz metin '=' biçimi.
    const char *flat[] = {"DBPASSWORD=MyUpperSecret99",       "SSHKEY=MySshSecret99",
                          "APITOKEN=MyApiTokenSecret99",      "AUTHTOKEN=MyAuthTokenSecret99",
                          "ACCESSTOKEN=MyAccessTokenSecret99", "CLIENTSECRET=cs_secret_value_99",
                          "SECRETKEY=MySecretKey99",          "PRIVATEKEY=MyPrivateKey99"};
    const char *flat_secrets[] = {"MyUpperSecret99",       "MySshSecret99",
                                  "MyApiTokenSecret99",    "MyAuthTokenSecret99",
                                  "MyAccessTokenSecret99", "cs_secret_value_99",
                                  "MySecretKey99",         "MyPrivateKey99"};
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); ++i) {
        const std::string fout = one(flat[i], "");
        if (fout.find(flat_secrets[i]) != std::string::npos)
            std::printf("  r16-O02 sizan duz birlesik ad %zu: %s\n", i, fout.c_str());
        CHECK(fout.find(flat_secrets[i]) == std::string::npos);
    }

    // Yanlış pozitif sınırı.
    const char *normal[] = {"TOKENIZER=fast", "KEYBOARD=us-layout", "PASSPORT=AB1234567",
                            "{\"TOKENIZER\":\"fast\",\"KEYBOARD\":\"us\",\"PASSPORT\":\"AB1234567\"}"};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// r16-K03/O02: PoC'nin JSON geçerliliği stres vakaları (json_ok her zaman 1).
void test_r16_json_validity_stress() {
    const char *cases[] = {
        "{\"url\":\"https://u:p@h\"}",
        "{\"url\":\"https://u:p@h\",\"auth\":\"Bearer abcdefghijklmnop\"}",
        "{\"a\":\"http://u:1234567890123456@h\",\"b\":\"DBPassword=secret123\"}",
        "{\"role\":\"tool\",\"content\":\"{\\\"DBPassword\\\":\\\"mysec\\\",\\\"url\\\":\\\"https://a:b@c\\\"}\"}",
        "{\"role\":\"tool\",\"content\":\"connect postgres://admin:S3cr3t,Pass!@db.internal:5432/app\"}",
    };
    const char *leaks[] = {"1234567890123456", "mysec", "S3cr3t,Pass!"};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const std::string out = rasat::redact_message_json(cases[i], std::string());
        if (!valid_json_object(out))
            std::printf("  r16 json_ok=0 vaka %zu: %s -> %s\n", i, cases[i], out.c_str());
        CHECK(valid_json_object(out));
        if (i >= 2) {
            const size_t li = i - 2;
            if (out.find(leaks[li]) != std::string::npos)
                std::printf("  r16 stress sizan %zu: %s -> %s\n", i, cases[i], out.c_str());
            CHECK(out.find(leaks[li]) == std::string::npos);
        }
    }

    // Sonu '\' ile biten bilinen değer: yapısal yol (oturum satırı yazıcısı)
    // geçerli JSON üretir. Düz metin API'sinin bu biçimde geçerli JSON üretmesi
    // bu bulgunun kapsamı dışındadır (r16 denetimi başka bulgu).
    std::vector<std::string> known;
    known.push_back("12345678\\");
    const std::string j = "{\"a\":\"12345678\\\\\"}";
    CHECK(valid_json_object(rasat::redact_message_json(j, known)));
}

// ------------------------------------------------- r17-K01 / r17-O01 sızıntıları

// r17-K01/1: sonda ';' OLMAYAN ODBC/ADO.NET/Npgsql/MySQL bağlantı dizelerinde
// `Pwd=` / `Password=` / `password=` ve boşluklu ADO anahtarları (`User
// Password=`) maskelenir. Değer bir sonraki ';'e (ya da satır/yaprak sonuna)
// kadar sürer; satırın geri kalanı YUTULMAZ.
void test_r17_conn_string_tail() {
    struct Case {
        const char *line;
        const char *secret;
    };
    const Case flat[] = {
        {"Server=db;Uid=sa;Pwd=ProdDbPass99", "ProdDbPass99"},
        {"Server=db;Uid=sa;Password=ProdDbPass99", "ProdDbPass99"},
        {"host=db;user=app;password=ProdDbPass99", "ProdDbPass99"},
        {"Data Source=sql;User Id=sa;Password=ProdDbPass99", "ProdDbPass99"},
        {"Driver={ODBC Driver 17};Server=db.prod;Uid=sa;Pwd=ProdDbPass99", "ProdDbPass99"},
        {"connect: Server=db;Uid=sa;Pwd=InlineSecret99", "InlineSecret99"},
        {"Pwd=FirstSecret99;Server=db", "FirstSecret99"},
        {"Server=db;User ID=sa;User Password=AdoPwdSecret99", "AdoPwdSecret99"},
        {"Server=db;Uid=sa;Pwd=ProdDbPass99;", "ProdDbPass99"},
        {"Server=db;Uid=sa;Pwd=ProdDbPass99;Encrypt=True", "ProdDbPass99"},
    };
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); ++i) {
        const std::string out = one(flat[i].line, "");
        if (out.find(flat[i].secret) != std::string::npos)
            std::printf("  r17-K01 sizan conn satiri %zu: %s -> %s\n", i, flat[i].line,
                        out.c_str());
        CHECK(out.find(flat[i].secret) == std::string::npos);
        CHECK(out.find(kMarker) != std::string::npos);
    }

    // Değer sonraki ';'de biter: sonraki öğeler görünür kalır (satır yutulmaz).
    const std::string tail = one("Server=db;Uid=sa;Pwd=ShortPwd9;Server=db2;Encrypt=True", "");
    CHECK(tail.find("ShortPwd9") == std::string::npos);
    CHECK(tail.find("Server=db2") != std::string::npos);
    CHECK(tail.find("Encrypt=True") != std::string::npos);
    CHECK(tail.find("Uid=sa") != std::string::npos);

    // Yapısal yol (çözülmüş JSON yaprağı) da maskeler.
    const char *json_cases[] = {
        "Server=tcp:db.prod,1433;Initial Catalog=app;User ID=sa;Password=ProdDbPass99",
        "Host=db.prod;Username=app;Password=ProdDbPass99",
        "server=db;user=root;password=ProdDbPass99",
        "Driver={ODBC Driver 17};Server=db.prod;Uid=sa;Pwd=ProdDbPass99",
        "Server=db;User ID=sa;User Password=AdoPwdSecret99",
    };
    for (size_t i = 0; i < sizeof(json_cases) / sizeof(json_cases[0]); ++i) {
        const std::string out =
            rasat::redact_message_json(tool_message(json_cases[i]), std::string());
        if (!valid_json_object(out))
            std::printf("  r17-K01 json_ok=0 vaka %zu\n", i);
        CHECK(valid_json_object(out));
        const std::string needle =
            i == 4 ? std::string("AdoPwdSecret99") : std::string("ProdDbPass99");
        if (out.find(needle) != std::string::npos)
            std::printf("  r17-K01 sizan JSON conn %zu: %s\n", i, out.c_str());
        CHECK(out.find(needle) == std::string::npos);
    }

    // Yanlış pozitif: parolasız `pwd` ortam satırı korunur.
    const char *normal[] = {"pwd=/home/deniz", "PWD=/home/deniz",
                            "current_pwd = /home/deniz", "PWD=C:\\Users\\deniz"};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// r17-K01/2: `leaf=true` bayrağı `match_assignment` -> `find_value_end`'e
// iletilir; çözülmüş JSON yaprağındaki ham '"' tırnaksız değeri bitirmez.
void test_r17_leaf_dquote_assignment() {
    struct Case {
        const char *json_in;
        const char *leak;
    };
    const Case cases[] = {
        {"{\"role\":\"tool\",\"content\":\"PASSWORD=abc\\\"RealSecretTail99\"}",
         "RealSecretTail99"},
        {"{\"role\":\"tool\",\"content\":\"DSN=abc\\\"RealSecretTail99\"}", "RealSecretTail99"},
        {"{\"role\":\"tool\",\"content\":\"CONNECTIONSTRING=Server=db;Pwd=ab\\\"RealSecretTail99;\"}",
         "RealSecretTail99"},
        {"{\"role\":\"tool\",\"content\":\"OPENAI_API_KEY=sk\\\"RealSecretTail99\"}",
         "RealSecretTail99"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const std::string out = rasat::redact_message_json(cases[i].json_in, std::string());
        if (!valid_json_object(out))
            std::printf("  r17-K01 leaf json_ok=0 vaka %zu: %s\n", i, out.c_str());
        CHECK(valid_json_object(out));
        if (out.find(cases[i].leak) != std::string::npos)
            std::printf("  r17-K01 leaf sizan %zu: %s\n", i, out.c_str());
        CHECK(out.find(cases[i].leak) == std::string::npos);
    }
    // Değerin tamamı maskelenir (ham '"' sonrası bölüm de).
    CHECK_STR(content_of(rasat::redact_message_json(cases[0].json_in, std::string())),
              std::string("PASSWORD=") + kMarker);

    // r21-K02: düz metindeki ham '"' de şüpheli değer sınırı değildir; gerçek
    // JSON kapanışı olmadığında `tail` de aynı sırrın parçası olarak maskelenir.
    CHECK(one("PASSWORD=abc\"tail", "").find("tail") == std::string::npos);
}

// r17-O01/3: ayırıcısız birleşik adlar sonek kuralıyla sır sayılır
// (PGPASSWORD, MYSQLPASSWORD, JWTSECRET, GITHUBTOKEN, K8SToken ...).
void test_r17_secret_suffix_names() {
    struct Case {
        const char *line;
        const char *secret;
    };
    const Case flat[] = {
        {"PGPASSWORD=PgSecret99", "PgSecret99"},
        {"MYSQLPASSWORD=MySqlSecret99", "MySqlSecret99"},
        {"REDISPASSWORD=RedisSecret99", "RedisSecret99"},
        {"JWTSECRET=JwtSecret99", "JwtSecret99"},
        {"APISECRET=ApiSecret99", "ApiSecret99"},
        {"GITHUBTOKEN=GhSecret99", "GhSecret99"},
        {"pgpassword=lower_pg_secret_99", "lower_pg_secret_99"},
        {"githubtoken=mixed_gh_secret_99", "mixed_gh_secret_99"},
        {"S3ACCESSKEY=AccessKeySecret99", "AccessKeySecret99"},
        {"sshprivatekey=PrivKeySecret99", "PrivKeySecret99"},
    };
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); ++i) {
        const std::string out = one(flat[i].line, "");
        if (out.find(flat[i].secret) != std::string::npos)
            std::printf("  r17-O01 sizan sonek adi %zu: %s -> %s\n", i, flat[i].line,
                        out.c_str());
        CHECK(out.find(flat[i].secret) == std::string::npos);
        CHECK(out.find(kMarker) != std::string::npos);
    }

    const std::string inner =
        "{\"K8SToken\":\"k8s_secret_99\",\"PGPASSWORD\":\"pg_json_secret_99\","
        "\"MYSQLPASSWORD\":\"mysql_json_secret_99\",\"JWTSECRET\":\"jwt_json_secret_99\","
        "\"GITHUBTOKEN\":\"gh_json_secret_99\",\"APISECRET\":\"api_json_secret_99\"}";
    const std::string out = rasat::redact_message_json(tool_message(inner), std::string());
    CHECK(valid_json_object(out));
    const char *json_leaks[] = {"k8s_secret_99",  "pg_json_secret_99", "mysql_json_secret_99",
                                "jwt_json_secret_99", "gh_json_secret_99",
                                "api_json_secret_99"};
    for (size_t i = 0; i < sizeof(json_leaks) / sizeof(json_leaks[0]); ++i) {
        if (out.find(json_leaks[i]) != std::string::npos)
            std::printf("  r17-O01 sizan JSON sonek adi %zu: %s\n", i, out.c_str());
        CHECK(out.find(json_leaks[i]) == std::string::npos);
    }

    // Yanlış pozitif sınırı: sözcük bütünü bilinen zararsız adlar.
    const char *normal[] = {"TOKENIZER=fast",
                            "KEYBOARD=us-layout",
                            "PASSPORT=AB1234567",
                            "max_tokens=512",
                            "TOKEN_COUNT=42",
                            "tokens=123",
                            "token = 5 in the docs",
                            "{\"TOKENIZER\":\"fast\",\"KEYBOARD\":\"us\",\"PASSPORT\":\"AB1234567\"}"};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i) {
        if (one(normal[i], "") != std::string(normal[i]))
            std::printf("  r17-O01 yanlis pozitif %zu: %s -> %s\n", i, normal[i],
                        one(normal[i], "").c_str());
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
    }
}

// r17-O01/4: tekil karma/küçük harf `Password=` / `password=` / `Pwd=` /
// `Secret=` / `Token=` satır başında ya da boşluktan sonra maskelenir.
void test_r17_solo_mixed_case() {
    struct Case {
        const char *line;
        const char *secret;
    };
    const Case flat[] = {
        {"Password=SoloSecret99", "SoloSecret99"},
        {"password=SoloSecret99", "SoloSecret99"},
        {"Pwd=SoloSecret99", "SoloSecret99"},
        {"Secret=SoloSecret99", "SoloSecret99"},
        {"Token=SoloSecret99", "SoloSecret99"},
        {"note: Password=InlineSolo99", "InlineSolo99"},
        {"kullanici Password=InlineSolo88 yazar", "InlineSolo88"},
    };
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); ++i) {
        const std::string out = one(flat[i].line, "");
        if (out.find(flat[i].secret) != std::string::npos)
            std::printf("  r17-O01 sizan tekil ad %zu: %s -> %s\n", i, flat[i].line,
                        out.c_str());
        CHECK(out.find(flat[i].secret) == std::string::npos);
    }
    const std::string json =
        rasat::redact_message_json(tool_message("Password=JsonSolo99"), std::string());
    CHECK(valid_json_object(json));
    CHECK(json.find("JsonSolo99") == std::string::npos);
    CHECK_STR(content_of(json), std::string("Password=") + kMarker);

    // Yanlış pozitif: kabuk `PWD` dizini ve düz metin sayı atamaları korunur.
    const char *normal[] = {"PWD=/home/deniz", "pwd=/home/deniz",
                            "token = 5 in the docs", "denklem: x = 5, y = 6 ve z = 7",
                            "The password rotation policy is documented in the handbook."};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// r17-O01/5 -> r20-K03: e-posta istisnası URL içinde KALDIRILDI (şüphede maskele).
// Yetki bölümünde '@' varsa tamamı maskelenir; aynı satırdaki ayrı e-posta ve
// URL yetkisi olmayan alan adı/port korunur.
void test_r17_leaf_url_email() {
    // URL yetkisi '@' içeriyor: kullanıcı bölümü de maskelenir (FP, bilinçli).
    const char *masked_leaf[] = {
        "{\"role\":\"tool\",\"content\":\"https://example.com:8443,alice@example.com\"}",
        "{\"role\":\"tool\",\"content\":\"url=\\\"https://example.com:8443\\\","
        "mail=\\\"alice@example.com\\\"\"}",
    };
    for (size_t i = 0; i < sizeof(masked_leaf) / sizeof(masked_leaf[0]); ++i) {
        const std::string out = rasat::redact_message_json(masked_leaf[i], std::string());
        CHECK(valid_json_object(out));
        if (out.find("alice@example.com") != std::string::npos)
            std::printf("  r20-K03 sizan e-posta %zu: %s\n", i, out.c_str());
        CHECK(out.find("alice@example.com") == std::string::npos);
        CHECK(out.find(kMarker) != std::string::npos);
    }
    // Düz metinde de URL yetkisi maskelenir; ayrı yazılmış e-posta (yetki içinde
    // değil) korunur.
    CHECK_STR(one("https://example.com:8443,alice@example.com", ""),
              std::string("https://") + kMarker + "@example.com");
    CHECK_STR(one("https://example.com:8443 alice@example.com", ""),
              std::string("https://example.com:8443 alice@example.com"));

    // Gerçek parolalı URL'ler (r16 vakaları) maskeli kalır.
    CHECK_STR(one("https://user:p@ss@host/app", ""),
              std::string("https://") + kMarker + "@host/app");
    CHECK_STR(one("amqp://u:a,b;c(d)&e'f!g*h+i$j=k@mq.local/", ""),
              std::string("amqp://") + kMarker + "@mq.local/");
    const std::string leaf = rasat::redact_message_json(
        "{\"role\":\"tool\",\"content\":\"postgres://admin:p@ss@w0rd@db.internal:5432/app\"}",
        std::string());
    CHECK(valid_json_object(leaf));
    CHECK(leaf.find("w0rd") == std::string::npos);
    CHECK(leaf.find("db.internal:5432/app") != std::string::npos);
}

// r17-O01: 1 MB tek satır performans (<=100 ms hedefi; regresyon nöbetçisi).
// Satır gerçekçi bir ODBC bağlantı dizesi yoğunluğunda: her öğe ayrıştırılır.
void test_r17_perf_single_line() {
    std::string s = "Driver={ODBC Driver 17};Server=db.prod;Uid=sa;";
    while (s.size() < 1024u * 1024u)
        s += "Server=db;Uid=sa;";
    s += "Pwd=PerfSecret99";
    const clock_t t0 = std::clock();
    const std::string out = one(s, "");
    const double ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
    std::printf("  r17 perf: in=%u out=%u ms=%.1f\n", (unsigned)s.size(), (unsigned)out.size(),
                ms);
    CHECK(out.find("PerfSecret99") == std::string::npos);
    CHECK(ms <= 2000.0); // nobetci: O(n^2) saniyeler surer; yavas XP VM payi
}

// r17: kısa ama geçerli base64 Basic kimlik bilgisi (base64("user:pass")) de
// maskelenir; çözülmüş içeriği yazdırılabilir ASCII olmayan çöp base64 ve düz
// İngilizce korunur.
void test_r17_basic_short_token() {
    CHECK_STR(one("Basic dXNlcjpwYXNz", ""), std::string("Basic ") + kMarker);
    CHECK_STR(one("Authorization: Basic dXNlcjpwYXNz", ""),
              std::string("Authorization: Basic ") + kMarker);
    CHECK(one("{\"role\":\"tool\",\"content\":\"Basic dXNlcjpwYXNz\"}", "").find(
              "dXNlcjpwYXNz") == std::string::npos);

    const char *normal[] = {"See basic authentication_handler class",
                            "Basic authentication is explained in the docs.",
                            "Basic idea", "Tokenization stays stable."};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// ------------------------------------ r18: kalıcı PoC regresyon seti (K01-K03/O01-O02)

// r16 (`poc_red5`), r17 (`poc_r17_redact`, `poc_r17_redact_extra`) ve r18
// (`poc_r18_redact`) karşıt inceleme PoC'lerindeki TÜM girdiler burada kalıcı
// regresyon testidir: her düzeltme turu yeni sızıntı açtığı için bu set
// büyütülerek korunur. `mask=true`: needle çıktıda olmamalı ve maske görünmeli;
// `mask=false`: needle çıktıda korunmalı (yanlış pozitif nöbetçisi).
void test_r18_poc_regressions() {
    struct Case {
        const char *tag;
        const char *in;
        const char *needle;
        bool json;
        bool mask;
    };
    const Case cases[] = {
        {"DSN_EQ", "DSN=odbc_secret_token_9999", "odbc_secret_token_9999", false, true}, // poc_red5.cpp
        {"CONNSTR_EQ", "CONNECTIONSTRING=Server=db;Uid=sa;Pwd=SuperSecret99;", "SuperSecret99", false, true}, // poc_red5.cpp
        {"DBURL_EQ", "DATABASEURL=opaque_secret_conn_9999", "opaque_secret_conn_9999", false, true}, // poc_red5.cpp
        {"CONNSTR_JSON", "{\"CONNECTIONSTRING\":\"Server=db;Uid=sa;Pwd=SuperSecret99;\"}", "SuperSecret99", true, true}, // poc_red5.cpp
        {"DSN_COLON", "DSN: odbc_secret_token_9999", "odbc_secret_token_9999", false, true}, // poc_red5.cpp
        {"OAUTH2Token_JSON", "{\"OAUTH2Token\":\"ya29_secret_oauth_token_123\"}", "ya29_secret_oauth_token_123", true, true}, // poc_red5.cpp
        {"oauth2_token_JSON", "{\"oauth2_token\":\"ya29_secret_oauth_token_123\"}", "ya29_secret_oauth_token_123", true, true}, // poc_red5.cpp
        {"S3Key_JSON", "{\"S3Key\":\"AKIA_SECRET_KEY_123456\"}", "AKIA_SECRET_KEY_123456", true, true}, // poc_red5.cpp
        {"DBPASSWORD_EQ", "DBPASSWORD=MyUpperSecret99", "MyUpperSecret99", false, true}, // poc_red5.cpp
        {"SSHKEY_EQ", "SSHKEY=MySshSecret99", "MySshSecret99", false, true}, // poc_red5.cpp
        {"APITOKEN_EQ", "APITOKEN=MyApiTokenSecret99", "MyApiTokenSecret99", false, true}, // poc_red5.cpp
        {"CLIENTSECRET_JSON", "{\"CLIENTSECRET\":\"cs_secret_value_99\"}", "cs_secret_value_99", true, true}, // poc_red5.cpp
        {"DBPassword_JSON", "{\"DBPassword\":\"ok_masked_value\"}", "ok_masked_value", true, true}, // poc_red5.cpp
        {"SSHKey_JSON", "{\"SSHKey\":\"ok_masked_ssh\"}", "ok_masked_ssh", true, true}, // poc_red5.cpp
        {"URL_COMMA", "postgres://admin:S3cr3t,Pass!@db.internal:5432/app", "S3cr3t,Pass!", false, true}, // poc_red5.cpp
        {"URL_SEMI", "https://user:my;secret@example.com/api", "my;secret", false, true}, // poc_red5.cpp
        {"URL_PAREN", "amqp://user:p(a)ssword@mq.local/", "p(a)ssword", false, true}, // poc_red5.cpp
        {"URL_AMP", "https://user:a&bsecret@example.com/api", "a&bsecret", false, true}, // poc_red5.cpp
        {"URL_SQUOTE", "https://user:pa'ssword@example.com/api", "pa'ssword", false, true}, // poc_red5.cpp
        {"URL_BSLASH_PLAIN", "https://user:pa\\ssword@example.com/api", "pa\\ssword", false, true}, // poc_red5.cpp
        {"URL_DQUOTE_JSON", "{\"url\":\"https://user:sec\\\"ret99@example.com/api\"}", "sec\\\"ret99", true, true}, // poc_red5.cpp
        {"URL_BSLASH_JSON", "{\"url\":\"https://user:sec\\\\ret99@example.com/api\"}", "sec\\\\ret99", true, true}, // poc_red5.cpp
        {"URL_COMMA_JSON", "{\"role\":\"tool\",\"content\":\"connect postgres://admin:S3cr3t,Pass!@db.internal:5432/app\"}", "S3cr3t,Pass!", true, true}, // poc_red5.cpp
        {"BASIC_LOWER_PLAIN", "Header: Basic azpqazpqazpqazpq", "azpqazpqazpqazpq", false, true}, // poc_red5.cpp
        {"BASIC_LOWER_JSON", "{\"role\":\"tool\",\"content\":\"Basic azpqazpqazpqazpq\"}", "azpqazpqazpqazpq", true, true}, // poc_red5.cpp
        {"BASIC_LOWER_2", "{\"role\":\"tool\",\"content\":\"Basic azpqazptazpuazpv\"}", "azpqazptazpuazpv", true, true}, // poc_red5.cpp
        {"CONN_NO_TRAIL_SEMI_PWD", "Server=db;Uid=sa;Pwd=SuperSecret99", "SuperSecret99", false, true}, // poc_r17_redact.cpp
        {"CONN_NO_TRAIL_SEMI_PASSWORD", "Server=db;Uid=sa;Password=SuperSecret99", "SuperSecret99", false, true}, // poc_r17_redact.cpp
        {"CONN_NO_TRAIL_SEMI_LOWER", "host=db;user=app;password=SuperSecret99", "SuperSecret99", false, true}, // poc_r17_redact.cpp
        {"CONN_NO_TRAIL_SEMI_JSON", "{\"role\":\"tool\",\"content\":\"Server=db;Uid=sa;Pwd=SuperSecret99\"}", "SuperSecret99", true, true}, // poc_r17_redact.cpp
        {"CONN_NO_TRAIL_SEMI_JSON_PW", "{\"role\":\"tool\",\"content\":\"Data Source=sql;User Id=sa;Password=SuperSecret99\"}", "SuperSecret99", true, true}, // poc_r17_redact.cpp
        {"CONN_WITH_TRAIL_SEMI_PWD", "Server=db;Uid=sa;Pwd=SuperSecret99;", "SuperSecret99", false, true}, // poc_r17_redact.cpp
        {"CONN_MID_SEMI_PWD", "Server=db;Uid=sa;Pwd=SuperSecret99;Encrypt=True", "SuperSecret99", false, true}, // poc_r17_redact.cpp
        {"CONN_QUOTED_STR_INLINE", "conn = \"Server=db;Uid=sa;Pwd=SuperSecret99;\"", "SuperSecret99", false, true}, // poc_r17_redact.cpp
        {"CONN_PREFIX_TEXT", "Using Server=db;Uid=sa;Pwd=SuperSecret99;Encrypt=True", "SuperSecret99", false, true}, // poc_r17_redact.cpp
        {"SOLO_Password_EQ", "Password=SoloSecret99", "SoloSecret99", false, true}, // poc_r17_redact.cpp
        {"SOLO_password_EQ", "password=SoloSecret99", "SoloSecret99", false, true}, // poc_r17_redact.cpp
        {"SOLO_Pwd_EQ", "Pwd=SoloSecret99", "SoloSecret99", false, true}, // poc_r17_redact.cpp
        {"SOLO_Secret_EQ", "Secret=SoloSecret99", "SoloSecret99", false, true}, // poc_r17_redact.cpp
        {"SOLO_Token_EQ", "Token=SoloSecret99", "SoloSecret99", false, true}, // poc_r17_redact.cpp
        {"SOLO_DSN_lower", "dsn=odbc_secret_99", "odbc_secret_99", false, true}, // poc_r17_redact.cpp
        {"SOLO_ConnStr_camel", "ConnectionString=Server=db;Pwd=S99", "S99", false, true}, // poc_r17_redact.cpp
        {"SOLO_DbUrl_camel", "databaseUrl=opaque_99", "opaque_99", false, true}, // poc_r17_redact.cpp
        {"SOLO_DSN_JSON", "{\"role\":\"tool\",\"content\":\"DSN=odbc_secret_99\"}", "odbc_secret_99", true, true}, // poc_r17_redact.cpp
        {"URL_AT_IN_PASS", "postgres://admin:p@ss@w0rd@db.internal:5432/app", "p@ss@w0rd", false, true}, // poc_r17_redact.cpp
        {"URL_AT_IN_PASS_JSON", "{\"role\":\"tool\",\"content\":\"postgres://admin:p@ss@w0rd@db.internal:5432/app\"}", "p@ss@w0rd", true, true}, // poc_r17_redact.cpp
        {"URL_QUOTE_IN_PASS_JSON", "{\"role\":\"tool\",\"content\":\"https://u:pa\\\"ss\\\"99@example.com/x\"}", "pa\\\"ss\\\"99", true, true}, // poc_r17_redact.cpp
        {"URL_BSLASH_END_PASS_JSON", "{\"role\":\"tool\",\"content\":\"https://u:pass99\\\\@example.com/x\"}", "pass99", true, true}, // poc_r17_redact.cpp
        {"URL_SPECIALS_ALL", "amqp://u:a,b;c(d)&e'f!g*h+i$j=k@mq.local/", "a,b;c(d)&e'f!g*h+i$j=k", false, true}, // poc_r17_redact.cpp
        {"URL_SPECIALS_ALL_JSON", "{\"role\":\"tool\",\"content\":\"amqp://u:a,b;c(d)&e'f!g*h+i$j=k@mq.local/\"}", "a,b;c(d)&e'f!g*h+i$j=k", true, true}, // poc_r17_redact.cpp
        {"LEAF_FP_URL_THEN_EMAIL", "{\"role\":\"tool\",\"content\":\"url=\\\"https://example.com:8443\\\",mail=\\\"alice@example.com\\\"\"}", "8443", true, true}, // poc_r17_redact.cpp — r20-K03: URL yetkisinde '@' varsa maskele (FP, bilinçli)
        {"LEAF_FP_URL_COMMA_EMAIL", "{\"role\":\"tool\",\"content\":\"https://example.com:8443,alice@example.com\"}", "8443", true, true}, // poc_r17_redact.cpp — r20-K03: aynı (FP, bilinçli)
        {"PWD_ENV_NO_FP", "PWD=/home/deniz", "/home/deniz", false, false}, // poc_r17_redact.cpp
        {"BASIC_LOWER_PAD", "Basic azpqazpqazpqaz==", "azpqazpqazpqaz==", false, true}, // poc_r17_redact.cpp
        {"BASIC_SHORT_12", "Basic dXNlcjpwYXNz", "dXNlcjpwYXNz", false, true}, // poc_r17_redact.cpp
        {"BASIC_PROSE_FP", "Basic authentication_handler", "authentication_handler", false, false}, // poc_r17_redact.cpp
        {"PGPASSWORD_EQ", "PGPASSWORD=PgSecret99", "PgSecret99", false, true}, // poc_r17_redact.cpp
        {"MYSQLPASSWORD_EQ", "MYSQLPASSWORD=MySqlSecret99", "MySqlSecret99", false, true}, // poc_r17_redact.cpp
        {"REDISPASSWORD_EQ", "REDISPASSWORD=RedisSecret99", "RedisSecret99", false, true}, // poc_r17_redact.cpp
        {"JWTSECRET_EQ", "JWTSECRET=JwtSecret99", "JwtSecret99", false, true}, // poc_r17_redact.cpp
        {"APISECRET_EQ", "APISECRET=ApiSecret99", "ApiSecret99", false, true}, // poc_r17_redact.cpp
        {"GITHUBTOKEN_EQ", "GITHUBTOKEN=GhSecret99", "GhSecret99", false, true}, // poc_r17_redact.cpp
        {"R2Secret_JSON", "{\"R2Secret\":\"r2_secret_99\"}", "r2_secret_99", true, true}, // poc_r17_redact.cpp
        {"K8SToken_JSON", "{\"K8SToken\":\"k8s_secret_99\"}", "k8s_secret_99", true, true}, // poc_r17_redact.cpp
        {"ODBC_NO_SEMI_PWD", "{\"role\":\"tool\",\"content\":\"Driver={ODBC Driver 17};Server=db.prod;Uid=sa;Pwd=ProdDbPass99\"}", "ProdDbPass99", true, true}, // poc_r17_redact_extra.cpp
        {"ADONET_NO_SEMI_PASSWORD", "{\"role\":\"tool\",\"content\":\"Server=tcp:db.prod,1433;Initial Catalog=app;User ID=sa;Password=ProdDbPass99\"}", "ProdDbPass99", true, true}, // poc_r17_redact_extra.cpp
        {"NPGSQL_NO_SEMI_LOWER", "{\"role\":\"tool\",\"content\":\"Host=db.prod;Username=app;Password=ProdDbPass99\"}", "ProdDbPass99", true, true}, // poc_r17_redact_extra.cpp
        {"MYSQL_NO_SEMI_LOWER", "{\"role\":\"tool\",\"content\":\"server=db;user=root;password=ProdDbPass99\"}", "ProdDbPass99", true, true}, // poc_r17_redact_extra.cpp
        {"LEAF_DQUOTE_IN_PASSWORD", "{\"role\":\"tool\",\"content\":\"PASSWORD=abc\\\"RealSecretTail99\"}", "RealSecretTail99", true, true}, // poc_r17_redact_extra.cpp
        {"LEAF_DQUOTE_IN_DSN", "{\"role\":\"tool\",\"content\":\"DSN=abc\\\"RealSecretTail99\"}", "RealSecretTail99", true, true}, // poc_r17_redact_extra.cpp
        {"LEAF_DQUOTE_IN_CONNSTR", "{\"role\":\"tool\",\"content\":\"CONNECTIONSTRING=Server=db;Pwd=ab\\\"RealSecretTail99;\"}", "RealSecretTail99", true, true}, // poc_r17_redact_extra.cpp
        {"LEAF_DQUOTE_IN_APIKEY", "{\"role\":\"tool\",\"content\":\"OPENAI_API_KEY=sk\\\"RealSecretTail99\"}", "RealSecretTail99", true, true}, // poc_r17_redact_extra.cpp
        {"JSON_SOLO_PASSWORD_MIXED", "{\"role\":\"tool\",\"content\":\"Password=MySoloPassword99\"}", "MySoloPassword99", true, true}, // poc_r17_redact_extra.cpp
        {"JSON_PGPASSWORD_ENV", "{\"role\":\"tool\",\"content\":\"PGPASSWORD=PgProdSecret99 psql -h db\"}", "PgProdSecret99", true, true}, // poc_r17_redact_extra.cpp
        {"SEMI_FIRST_PWD", "{\"role\":\"tool\",\"content\":\"Pwd=FirstSecret99;Server=db\"}", "FirstSecret99", true, true}, // poc_r17_redact_extra.cpp
        {"SEMI_INLINE_BEFORE_QUOTE", "{\"role\":\"tool\",\"content\":\"connect: Server=db;Uid=sa;Pwd=InlineSecret99\"}", "InlineSecret99", true, true}, // poc_r17_redact_extra.cpp
        {"ODBC_BRACED_SEMI_PLAIN", "Driver={ODBC Driver 17};Server=db.prod;Uid=sa;Pwd={My;Secret;Pass99};Encrypt=yes", "Secret;Pass99", false, true}, // poc_r18_redact.cpp
        {"ODBC_BRACED_SEMI_JSON", "{\"role\":\"tool\",\"content\":\"Driver={ODBC Driver 17};Server=db.prod;Uid=sa;Pwd={My;Secret;Pass99};Encrypt=yes\"}", "Secret;Pass99", true, true}, // poc_r18_redact.cpp
        {"ODBC_QUOTED_SEMI_JSON", "{\"role\":\"tool\",\"content\":\"Server=db.prod;Uid=sa;Pwd='My;Secret;Pass99';Encrypt=yes\"}", "Secret;Pass99", true, true}, // poc_r18_redact.cpp
        {"LIBPQ_SPACE_KV_PLAIN", "host=db.prod port=5432 user=postgres password=ProdDbPass99 sslmode=require", "ProdDbPass99", false, true}, // poc_r18_redact.cpp
        {"LIBPQ_SPACE_KV_JSON", "{\"role\":\"tool\",\"content\":\"host=db.prod port=5432 user=postgres password=ProdDbPass99 sslmode=require\"}", "ProdDbPass99", true, true}, // poc_r18_redact.cpp
        {"MIXED_SPACE_KV_JSON", "{\"role\":\"tool\",\"content\":\"Host=db.prod User=sa Password=ProdDbPass99 Port=5432\"}", "ProdDbPass99", true, true}, // poc_r18_redact.cpp
        {"QUOTED_SPACED_PASS_JSON", "{\"role\":\"tool\",\"content\":\"Password=\\\"My Secret Pass 99\\\"\"}", "My Secret Pass 99", true, true}, // poc_r18_redact.cpp
        {"PASS_WITH_COMMENT_JSON", "{\"role\":\"tool\",\"content\":\"password=ProdDbPass99 # production db\"}", "ProdDbPass99", true, true}, // poc_r18_redact.cpp
        {"CONN_2CHAR_PREFIX_DB_PASS_JSON", "{\"role\":\"tool\",\"content\":\"Server=db;DB Password=My Secret99;Host=x\"}", "My Secret99", true, true}, // poc_r18_redact.cpp
        {"CONN_USER_PASSWORD_SPACE_JSON", "{\"role\":\"tool\",\"content\":\"Server=db;User Password=My Secret99;Host=x\"}", "My Secret99", true, true}, // poc_r18_redact.cpp
        {"URL_HOSTPORT_BYPASS_COMMA_PLAIN", "https://alice.smith:12345,RealSecret99@db.example.com/api", "RealSecret99", false, true}, // poc_r18_redact.cpp
        {"URL_HOSTPORT_BYPASS_COMMA_JSON", "{\"role\":\"tool\",\"content\":\"https://alice.smith:12345,RealSecret99@db.example.com/api\"}", "RealSecret99", true, true}, // poc_r18_redact.cpp
        {"URL_HOSTPORT_BYPASS_SQUOTE_JSON", "{\"role\":\"tool\",\"content\":\"postgres://db.admin:9999'RealSecret99@db.prod.internal:5432/app\"}", "RealSecret99", true, true}, // poc_r18_redact.cpp
        {"URL_HOSTPORT_BYPASS_DQUOTE_JSON", "{\"role\":\"tool\",\"content\":\"https://my.org:2026\\\"RealSecret99@api.example.com/v1\"}", "RealSecret99", true, true}, // poc_r18_redact.cpp
        {"URL_HOSTPORT_BYPASS_TOKEN_JSON", "{\"role\":\"tool\",\"content\":\"https://tok.en1234567890,restoftoken99@api.example.com/v1\"}", "restoftoken99", true, true}, // poc_r18_redact.cpp
        {"KEYWORDS_9_APP_PASSWORD_JSON", "{\"role\":\"tool\",\"content\":\"my_very_long_service_prod_eu_west_app_password=LongKeySecret99\"}", "LongKeySecret99", true, true}, // poc_r18_redact.cpp
        {"KEYWORDS_9_STRIPE_KEY_JSON", "{\"role\":\"tool\",\"content\":\"my_org_prod_eu_west_1_v2_stripe_key=LongKeySecret99\"}", "LongKeySecret99", true, true}, // poc_r18_redact.cpp
        {"KEYWORDS_9_MY_SECRET_JSON", "{\"a_b_c_d_e_f_g_my_secret\":\"LongKeySecret99\"}", "LongKeySecret99", true, true}, // poc_r18_redact.cpp
        {"SUFFIX_MONGOPASSWORD", "MONGOPASSWORD=MongoSec99", "MongoSec99", false, true}, // poc_r18_redact.cpp
        {"SUFFIX_DOCKERPASSWORD", "DOCKERPASSWORD=DockerSec99", "DockerSec99", false, true}, // poc_r18_redact.cpp
        {"SUFFIX_POSTGRESQLPASSWORD", "POSTGRESQLPASSWORD=PgFullSec99", "PgFullSec99", false, true}, // poc_r18_redact.cpp
        {"SUFFIX_SENDGRIDAPIKEY", "SENDGRIDAPIKEY=SgSec99", "SgSec99", false, true}, // poc_r18_redact.cpp
        {"SUFFIX_AWSSECRETACCESSKEY", "AWSSECRETACCESSKEY=AwsSec99", "AwsSec99", false, true}, // poc_r18_redact.cpp
        {"SUFFIX_MYAPPSECRET_JSON", "{\"MYAPPSECRET\":\"AppSec99\"}", "AppSec99", true, true}, // poc_r18_redact.cpp
        {"SUFFIX_GCPPRIVATEKEY", "GCPPRIVATEKEY=GcpSec99", "GcpSec99", false, true}, // poc_r18_redact.cpp
        {"LEAF_CONN_DQUOTE_NO_SEMI", "{\"role\":\"tool\",\"content\":\"Server=db;Uid=sa;Pwd=ab\\\"RealSecret99\"}", "RealSecret99", true, true}, // poc_r18_redact.cpp
        {"LEAF_CONN_DQUOTE_WITH_SEMI", "{\"role\":\"tool\",\"content\":\"Server=db;Uid=sa;Pwd=ab\\\"RealSecret99;Encrypt=yes\"}", "RealSecret99", true, true}, // poc_r18_redact.cpp
        {"LEAF_CONN_KEEPS_AFTER_SEMI", "{\"role\":\"tool\",\"content\":\"Server=db;Uid=sa;Pwd=ab\\\"RealSecret99;Encrypt=yes\"}", "Encrypt=yes", true, false}, // poc_r18_redact.cpp
        {"CONN_PATHLIKE_PWD", "{\"role\":\"tool\",\"content\":\"Server=db;Uid=sa;Pwd=/not/a/path/secret99\"}", "secret99", true, true}, // poc_r18_redact.cpp
        {"SHELL_PWD_WIN_PATH", "PWD=C:\\Users\\deniz", "C:\\Users\\deniz", false, false}, // poc_r18_redact.cpp
        {"SHELL_PWD_UNIX_PATH", "PWD=/home/deniz", "/home/deniz", false, false}, // poc_r18_redact.cpp
        {"EXPORT_PWD_UNIX", "export PWD=/home/deniz", "/home/deniz", false, false}, // poc_r18_redact.cpp
        {"EXPORT_PASSWORD", "export PASSWORD=ExportSec99", "ExportSec99", false, true}, // poc_r18_redact.cpp
        {"FP_TOKEN_PROSE", "token = 5 in the docs", "5 in the docs", false, false}, // poc_r18_redact.cpp
        {"FP_TOKENIZER", "TOKENIZER=gpt4", "gpt4", false, false}, // poc_r18_redact.cpp
        {"FP_NEXT_PAGE_TOKEN", "next_page_token=abc12345", "abc12345", false, false}, // poc_r18_redact.cpp
        {"FP_CURRENT_PWD", "current_pwd=/tmp/work", "/tmp/work", false, false}, // poc_r18_redact.cpp
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const Case &c = cases[i];
        const std::string out =
            c.json ? rasat::redact_message_json(c.in, std::string()) : one(c.in, "");
        if (c.json && !valid_json_container(out))
            std::printf("  r18 PoC %s: JSON bozuldu: %s\n", c.tag, out.c_str());
        if (c.json)
            CHECK(valid_json_container(out));
        const bool present = out.find(c.needle) != std::string::npos;
        if (c.mask && present)
            std::printf("  r18 PoC SIZINTI %s: %s\n", c.tag, out.c_str());
        if (!c.mask && !present)
            std::printf("  r18 PoC FAZLA MASKE %s: %s\n", c.tag, out.c_str());
        CHECK(c.mask ? !present : present);
        if (c.mask)
            CHECK(out.find(kMarker) != std::string::npos);
    }
}

// r17-extra `KNOWN_WITH_QUOTE_BSLASH`: tırnak ve ters bölü içeren bilinen değer
// de düz ve JSON kaçışlı biçimde maskelenir (elle taşındı: PoC'de vektör kurulur).
void test_r18_known_secret_quote_bslash() {
    std::vector<std::string> known;
    known.push_back("api_key_with_\"_and_\\end");
    const std::string in = "{\"role\":\"tool\",\"content\":\"leaked api_key_with_\\\"_and_\\\\end here\"}";
    const std::string out = rasat::redact_message_json(in, known);
    CHECK(valid_json_container(out));
    CHECK(out.find("api_key_with") == std::string::npos);
    CHECK(one("x api_key_with_\"_and_\\end y", "api_key_with_\"_and_\\end").find("_and_") ==
          std::string::npos);
}

// r18-K01 -> r20-K01: ODBC `{...}` sarmalaması özel dalı KALDIRILDI. Kapanış `}`
// aramak (önek `{noop}`, iç içe `{a{b}c}`, `}}` kaçışı, `}` sonrası kuyruk) her
// turda yeni sızıntı açtı; yapısal kural: `{` ile başlayan değer satır/yaprak
// sonuna kadar maskelenir. Bu, aynı satırdaki sonraki öğeleri de yutar (FP).
void test_r18_odbc_braced_password() {
    const std::string one_semi =
        one("Driver={ODBC Driver 17};Server=db.prod;Uid=sa;Pwd={My;Secret;Pass99};Encrypt=yes", "");
    CHECK(one_semi.find("Secret;Pass99") == std::string::npos);
    CHECK(one_semi.find("Encrypt=yes") == std::string::npos); // r20-K01: yapısal yutma
    CHECK(one_semi.find("Server=db.prod") != std::string::npos);
    // `}}` kaçışı ve `}` sonrası kuyruk da satır sonuna kadar maskelenir.
    const std::string esc =
        one("Server=db;Uid=sa;Pwd={My}}Semi;Pass99};Encrypt=yes", "");
    CHECK(esc.find("Semi;Pass99") == std::string::npos);
    CHECK(esc.find("Encrypt=yes") == std::string::npos);
    // Satır sonu yine sınırdır: sonraki satır korunur.
    const std::string unclosed = one("Server=db;Uid=sa;Pwd={My;Secret;Pass99\nGORUNUR=ikinci", "");
    CHECK(unclosed.find("Secret;Pass99") == std::string::npos);
    CHECK(unclosed.find("GORUNUR=ikinci") != std::string::npos);
    // Yapısal (JSON yaprağı) yol da aynı kuralı uygular.
    const std::string j1 = rasat::redact_message_json(
        "{\"role\":\"tool\",\"content\":\"Server=db;Uid=sa;Pwd={My;Secret;Pass99};Encrypt=yes\"}",
        std::string());
    CHECK(valid_json_container(j1));
    CHECK(j1.find("Secret;Pass99") == std::string::npos);
    CHECK(j1.find("Encrypt=yes") == std::string::npos);
}

// r18-K02 -> r20-K03: URL yetki bölümünde `,`/`'`/`"`/çoklu `@` içeren parolalar
// maskelenir. r20-K03 yapısal kuralı e-posta istisnasını KALDIRDI: yetki
// bölümünde '@' varsa tamamı maskelenir (şüphede maskele); ayrı yazılmış e-posta
// (URL yetkisi dışında) korunur.
void test_r18_url_authority_boundary() {
    struct Case {
        const char *in;
        const char *leak;
    };
    const Case masked[] = {
        {"https://alice.smith:12345,RealSecret99@db.example.com/api", "RealSecret99"},
        {"postgres://db.admin:9999'RealSecret99@db.prod.internal:5432/app", "RealSecret99"},
        // Yol/port yok: yapısal yetki sınırı yakalar (K03).
        {"postgres://db.admin:9999'RealSecret99@db.prod.internal", "RealSecret99"},
        {"https://my.org:2026'RealSecret99@api.example.com/v1", "RealSecret99"},
        {"https://tok.en1234567890,restoftoken99@api.example.com/v1", "restoftoken99"},
        {"https://user:pa'RealSecret99@host.example.com:443/x", "RealSecret99"},
        {"postgres://u:Sec99@db.example.com/api?q=1", "Sec99"},
        {"https://example.com:8443,alice@example.com", "alice@example.com"},
    };
    for (size_t i = 0; i < sizeof(masked) / sizeof(masked[0]); ++i) {
        const std::string out = one(masked[i].in, "");
        if (out.find(masked[i].leak) != std::string::npos)
            std::printf("  r18-K02 sizan %zu: %s -> %s\n", i, masked[i].in, out.c_str());
        CHECK(out.find(masked[i].leak) == std::string::npos);
    }
    // Yetki bölümünde '@' yok: ayrı e-posta / alan adı korunur.
    const char *kept[] = {"https://example.com:8443 alice@example.com",
                          "url=https://example.com alice@example.com"};
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); ++i) {
        if (one(kept[i], "") != std::string(kept[i]))
            std::printf("  r18-K02 fazla maske %zu: %s\n", i, kept[i]);
        CHECK_STR(one(kept[i], ""), std::string(kept[i]));
    }
    // Aynı kural JSON yaprağında da geçerli.
    const std::string leaf = rasat::redact_message_json(
        "{\"role\":\"tool\",\"content\":\"https://example.com:8443,alice@example.com\"}",
        std::string());
    CHECK(valid_json_container(leaf));
    CHECK(leaf.find("alice@example.com") == std::string::npos);
    CHECK(leaf.find(kMarker) != std::string::npos);
}

// r18-K03: 9+ sözcüklü gizli anahtar adları (kayan pencere) maskelenir; pencereden
// düşen gizli sözcük bayrakla korunur; gizli olmayan uzun adlar korunur.
void test_r18_long_key_names() {
    struct Case {
        const char *line;
        const char *secret;
    };
    const Case masked[] = {
        {"my_very_long_service_prod_eu_west_app_password=LongKeySecret99", "LongKeySecret99"},
        {"my_org_prod_eu_west_1_v2_stripe_key=LongKeySecret99", "LongKeySecret99"},
        {"a_b_c_d_e_f_g_my_secret=LongKeySecret99", "LongKeySecret99"},
        {"aaa_bbb_ccc_ddd_eee_fff_ggg_hhh_iii_jjj_password=Twelve99", "Twelve99"},
        {"aaa_bbb_ccc_ddd_eee_fff_ggg_hhh_iii_jjj_kkk_lll_api_token=Twenty99", "Twenty99"},
        {"w1_w2_w3_w4_w5_w6_w7_w8_w9_w10_w11_w12_w13_w14_w15_w16_w17_w18_w19_secret=Twenty99",
         "Twenty99"},
        {"svc_alpha_beta_gamma_delta_epsilon_zeta_eta_theta_iota_api_key=LongKeySecret99",
         "LongKeySecret99"},
    };
    for (size_t i = 0; i < sizeof(masked) / sizeof(masked[0]); ++i) {
        const std::string out = one(masked[i].line, "");
        if (out.find(masked[i].secret) != std::string::npos)
            std::printf("  r18-K03 sizan %zu: %s -> %s\n", i, masked[i].line, out.c_str());
        CHECK(out.find(masked[i].secret) == std::string::npos);
    }
    // JSON anahtar adı biçimi de maskelenir.
    const std::string json = rasat::redact_message_json(
        "{\"a_b_c_d_e_f_g_my_secret\":\"LongKeySecret99\"}", std::string());
    CHECK(valid_json_container(json));
    CHECK(json.find("LongKeySecret99") == std::string::npos);

    // Yanlış pozitif: gizli sözcük içermeyen uzun adlar ve zararsız metadata
    // sözcüğüyle biten uzun adlar korunur.
    const char *normal[] = {
        "a_b_c_d_e_f_g_h_i_count=5",
        "a_b_c_d_e_f_g_h_i_page_size=50",
        "a_b_c_d_e_f_g_password_policy=strict",
        "my_very_long_service_prod_eu_west_app_status=ok",
    };
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i) {
        if (one(normal[i], "") != std::string(normal[i]))
            std::printf("  r18-K03 fazla maske %zu: %s -> %s\n", i, normal[i],
                        one(normal[i], "").c_str());
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
    }
}

// r18-O01: çıplak (`bare`) atama yolunda satır sonuna kadar tarama yok. 500 KB
// `token=1 ` tekrarı ve 1 MB karışık tek satır doğrusal kalır (hedef <=100 ms;
// yavaş XP VM payı için test eşiği 2000 ms).
void test_r18_bare_assignment_perf() {
    std::string s;
    s.reserve(500u * 1024u + 16u);
    while (s.size() < 500u * 1024u)
        s += "token=1 ";
    clock_t t0 = std::clock();
    std::string out = one(s, "");
    double ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
    std::printf("  r18 perf bare 500K: in=%u ms=%.1f\n", (unsigned)s.size(), ms);
    CHECK(out.size() == s.size()); // hiçbir şey maskelenmez (tek sözcük değil)
    CHECK(ms <= 2000.0);

    std::string mixed;
    mixed.reserve(1024u * 1024u + 32u);
    const char *parts[] = {"alpha=12345 ",       "beta=67890 ",
                           ";foo=bar ",          "url=https://a.b/c ",
                           "note: hello world ", "n=42 ",
                           "x=1 "};
    size_t pi = 0;
    while (mixed.size() < 1024u * 1024u)
        mixed += parts[pi++ % 7];
    mixed += "password=s3cr3t99"; // satır sonunda tek gerçek sır
    t0 = std::clock();
    std::string mout = one(mixed, "");
    ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
    std::printf("  r18 perf mixed 1M: in=%u out=%u ms=%.1f\n", (unsigned)mixed.size(),
                (unsigned)mout.size(), ms);
    CHECK(ms <= 2000.0);
    CHECK(mout.find("s3cr3t99") == std::string::npos);
}

// ------------------------- r20: yapısal fail-closed kalıcı regresyon seti

// r20 PoC'lerinin (`poc_r20_redact.cpp`) TÜM vakaları. `mask=true`: needle çıktıda
// olmamalı; `mask=false`: korunmalı. Yapısal kuralla ÇELİŞEN eski "kept" vakaları
// güvenli tarafa (maskele) çevrildi; raporda FP olarak listelendi.
void test_r20_poc_regressions() {
    struct Case {
        const char *tag;
        const char *in;
        const char *needle;
        bool json;
        bool mask;
    };
    const Case cases[] = {
        // 1) ODBC `{}` — R20-K01 (önek, iç içe, `}}`, `}` sonrası kuyruk)
        {"ODBC_BRACED_STD", R"J(Driver={ODBC Driver 17};Server=db.prod;Uid=sa;Pwd={My;Secret;Pass99};Encrypt=yes)J", "Secret;Pass99", false, true},
        {"ODBC_BRACED_ESCAPED_RBRACE", R"J(Server=db;Uid=sa;Pwd={My}};Secret;Pass99};Encrypt=yes)J", "Secret;Pass99", false, true},
        {"ODBC_BRACED_UNCLOSED_EOF", R"J(Server=db;Uid=sa;Pwd={My;Secret;Pass99)J", "Secret;Pass99", false, true},
        {"ODBC_BRACED_UNCLOSED_NL_KEEPS_NEXT", "Server=db;Uid=sa;Pwd={My;Secret;Pass99\nNEXT=safe_val", "NEXT=safe_val", false, false},
        {"ODBC_BRACED_UNCLOSED_FLAT_JSON", R"J({"role":"tool","content":"Server=db;Uid=sa;Pwd={My;Secret;Pass99"})J", "Secret;Pass99", false, true},
        {"ODBC_BRACED_SPRING_NOOP_PLAIN", R"J(Server=db;Uid=sa;Pwd={noop}SuperSecret99;Encrypt=yes)J", "SuperSecret99", false, true},
        {"ODBC_BRACED_SPRING_NOOP_JSON", R"J({"role":"tool","content":"Server=db;Uid=sa;Pwd={noop}SuperSecret99;Encrypt=yes"})J", "SuperSecret99", true, true},
        {"ODBC_BRACED_BCRYPT_JSON", R"J({"role":"tool","content":"Server=db;Uid=sa;Pwd={bcrypt}$2a$10$MySecretHash99;Encrypt=yes"})J", "MySecretHash99", true, true},
        {"ODBC_BRACED_SHA256_JSON", R"J({"role":"tool","content":"Server=db;Uid=sa;Pwd={SHA256}Base64Secret99=;Encrypt=yes"})J", "Base64Secret99", true, true},
        {"ODBC_BRACED_LINESTART_NOOP", R"J(Pwd={noop}SuperSecret99;Server=db)J", "SuperSecret99", false, true},
        {"ODBC_BRACED_NESTED_PLAIN", R"J(Server=db;Uid=sa;Pwd={my{nested}Secret99};Encrypt=yes)J", "Secret99", false, true},
        {"ODBC_BRACED_NESTED_JSON", R"J({"role":"tool","content":"Server=db;Uid=sa;Pwd={my{nested}Secret99};Encrypt=yes"})J", "Secret99", true, true},
        {"ODBC_BRACED_NESTED_SEMI_JSON", R"J({"role":"tool","content":"Server=db;Uid=sa;Pwd={a;b{c}Secret99};Encrypt=yes"})J", "Secret99", true, true},
        {"ODBC_BRACED_TRIPLE_RBRACE", R"J(Server=db;Uid=sa;Pwd={{a}}}Secret99;Encrypt=yes)J", "Secret99", false, true},
        {"ODBC_BRACED_TRAILING_TEXT", R"J(Server=db;Uid=sa;Pwd={a;b}cSecret99;Encrypt=yes)J", "cSecret99", false, true},
        {"ODBC_BRACED_BSLASH_RBRACE_PLAIN", R"J(Server=db;Uid=sa;Pwd={MyPass\};Encrypt=yes)J", "MyPass", false, true},
        // Yapısal kural gereği `{` sonrası satır sonuna kadar maskelenir: `Encrypt=yes`
        // de yutulur (bilinçli FP).
        {"ODBC_BRACED_BSLASH_RBRACE_PLAIN_KEEPS_ENC", R"J(Server=db;Uid=sa;Pwd={MyPass\};Encrypt=yes)J", "Encrypt=yes", false, true},
        {"ODBC_BRACED_BSLASH_RBRACE_JSON_KEEPS_ENC", R"J({"role":"tool","content":"Server=db;Uid=sa;Pwd={MyPass\\};Encrypt=yes"})J", "Encrypt=yes", true, true},

        // 2) URL yetkisi — R20-K03
        {"URL_NO_PATH_COMMA_PLAIN", R"J(https://alice.smith:12345,RealSecret99@db.example.com)J", "RealSecret99", false, true},
        {"URL_NO_PATH_COMMA_JSON", R"J({"role":"tool","content":"https://alice.smith:12345,RealSecret99@db.example.com"})J", "RealSecret99", true, true},
        {"URL_NO_PATH_PG_COMMA_JSON", R"J({"role":"tool","content":"postgres://db.admin:9999,RealSecret99@db.prod.internal"})J", "RealSecret99", true, true},
        {"URL_NO_PATH_SMTP_COMMA_JSON", R"J({"role":"tool","content":"smtp://mail.user:2525,RealSecret99@smtp.example.com"})J", "RealSecret99", true, true},
        {"URL_NO_PATH_TOKEN_COMMA_JSON", R"J({"role":"tool","content":"https://tok.en1234567890,restoftoken99@api.example.com"})J", "restoftoken99", true, true},
        {"URL_MULTI_AT_WITH_PATH_JSON", R"J({"role":"tool","content":"https://alice.smith:12345,a@b.co,RealSecret99@db.example.com/api"})J", "RealSecret99", true, true},
        {"URL_APOSTROPHE_PRIOR_NO_PATH_PLAIN", R"J(it's postgres://db.admin:9999'RealSecret99@db.prod.internal)J", "RealSecret99", false, true},
        {"URL_APOSTROPHE_PRIOR_NO_PATH_JSON", R"J({"role":"tool","content":"it's postgres://db.admin:9999'RealSecret99@db.prod.internal"})J", "RealSecret99", true, true},
        {"URL_PRIOR_SQUOTE_PAIR_JSON", R"J({"role":"tool","content":"env='prod' postgres://db.admin:9999'RealSecret99@db.prod.internal"})J", "RealSecret99", true, true},
        {"URL_PRIOR_DQUOTE_LEAF_JSON", R"J({"role":"tool","content":"see \"a\": https://my.org:2026\"RealSecret99@api.example.com"})J", "RealSecret99", true, true},
        {"URL_ESCAPED_QUOTE_BACKSCAN_PLAIN", R"J(foo \" bar https://my.org:2026"RealSecret99@api.example.com)J", "RealSecret99", false, true},
        // E-posta istisnası URL yetkisinde KALDIRILDI (kural 3): şüphede maskele.
        {"URL_FP_COMMA_EMAIL", R"J(https://example.com:8443,alice@example.com)J", "alice@example.com", false, true},
        {"URL_FP_NOPORT_COMMA_EMAIL", R"J(https://example.com,alice@example.com)J", "alice@example.com", false, true},
        {"URL_FP_SQUOTED_PAIR_EMAIL", R"J('https://example.com:8443','alice@example.com')J", "alice@example.com", false, true},
        {"URL_FP_DQUOTED_PAIR_EMAIL_LEAF", R"J({"role":"tool","content":"\"https://example.com:8443\",\"alice@example.com\""})J", "alice@example.com", true, true},
        {"URL_FP_EMAIL_FOLLOWED_BY_COLON", "https://example.com:8443,alice@example.com: see notes", "alice@example.com", false, true},
        {"URL_FP_EMAIL_FOLLOWED_BY_QMARK", "https://example.com:8443,alice@example.com?", "alice@example.com", false, true},

        // 3) KeyWords kayan pencere — R20-K02
        {"KW_DROP_API_KEY_9W_PLAIN", "api_key_prod_eu_west_1_v2_primary_backup=PairDropSecret99", "PairDropSecret99", false, true},
        {"KW_DROP_API_KEY_9W_JSON", R"J({"api_key_prod_eu_west_1_v2_primary_backup":"PairDropSecret99"})J", "PairDropSecret99", true, true},
        {"KW_DROP_AUTH_TOKEN_9W_JSON", R"J({"auth_token_a_b_c_d_e_f_g":"PairDropSecret99"})J", "PairDropSecret99", true, true},
        {"KW_DROP_PRIVATE_KEY_9W", "private_key_a_b_c_d_e_f_g=PairDropSecret99", "PairDropSecret99", false, true},
        {"KW_DROP_ACCESS_KEY_9W", "access_key_a_b_c_d_e_f_g=PairDropSecret99", "PairDropSecret99", false, true},
        {"KW_DROP_REFRESH_TOKEN_9W", "refresh_token_a_b_c_d_e_f_g=PairDropSecret99", "PairDropSecret99", false, true},
        {"KW_DROP_SSH_KEY_9W", "ssh_key_prod_eu_west_1_v2_blue_green=PairDropSecret99", "PairDropSecret99", false, true},
        {"KW_DROP_DATABASE_URL_9W", "database_url_a_b_c_d_e_f_g=PairDropSecret99", "PairDropSecret99", false, true},
        {"KW_DROP_CONN_STRING_9W", "connection_string_a_b_c_d_e_f_g=PairDropSecret99", "PairDropSecret99", false, true},
        {"KW_DROP_AUTH_HEADER_9W", "auth_header_a_b_c_d_e_f_g=PairDropSecret99", "PairDropSecret99", false, true},
        {"KW_DROP_INHERENT_9W", "password_a_b_c_d_e_f_g_h=InherentDropSec99", "InherentDropSec99", false, true},
        {"KW_DROP_BENIGN_TAIL_9W", "password_policy_a_b_c_d_e_f_g_h=strict", "strict", false, false},
        {"KW_DROP_BENIGN_THEN_SECRET", "password_policy_secret_a_b_c_d_e_f_g_h=SecondInherent99", "SecondInherent99", false, true},

        // 4) Çıplak atama yapısal sınır — R20-U01
        // `Password=` ailesinde değer satır sonuna kadar sırdır: sonraki KV/port
        // de yutulur (bilinçli FP, güvenli taraf).
        {"BARE_MIXED_SPACE_KV_KEEPS_PORT", R"J({"role":"tool","content":"Host=db.prod User=sa Password=ProdDbPass99 Port=5432"})J", "Port=5432", true, true},
        {"BARE_LINESTART_PASS_KEEPS_PORT", "Password=ProdDbPass99 Port=5432", "Port=5432", false, true},
        {"BARE_COMMENT_KEEPS_COMMENT", "password=ProdDbPass99 # production db", "# production db", false, true},
        {"BARE_UNQUOTED_SPACED_PASS", "Password=My Secret Pass 99", "Secret Pass 99", false, true},
        {"BARE_PWD_SPACE_KV", "Host=db.prod User=sa Pwd=ProdDbPass99 Port=5432", "ProdDbPass99", false, true},
        {"MERGE_FP_USER_PWD_PATH", "user pwd = /home/deniz", "/home/deniz", false, false},
        {"MERGE_FP_X_TOKEN_PROSE", "x token = 5 in the docs", "5 in the docs", false, false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const Case &c = cases[i];
        const std::string out =
            c.json ? rasat::redact_message_json(c.in, std::string()) : one(c.in, "");
        if (c.json)
            CHECK(valid_json_container(out));
        const bool present = out.find(c.needle) != std::string::npos;
        if (c.mask && present)
            std::printf("  r20 PoC SIZINTI %s: %s\n", c.tag, out.c_str());
        if (!c.mask && !present)
            std::printf("  r20 PoC FAZLA MASKE %s: %s\n", c.tag, out.c_str());
        CHECK(c.mask ? !present : present);
        if (c.mask)
            CHECK(out.find(kMarker) != std::string::npos);
    }
}

// r20-K01 (kural 1): sır adlı anahtarın değeri, içinde ince sınır (boşluk, '}',
// ';') aranmadan satır/yaprak sonuna kadar maskelenir; tek istisna süslü
// parantezle BAŞLAMAYAN bağlantı dizesi değerlerinde ';' sınırıdır.
void test_r20_value_to_line_end() {
    CHECK_STR(one("Server=db;Uid=sa;Pwd={noop}SuperSecret99;Encrypt=yes", ""),
              std::string("Server=db;Uid=sa;Pwd=") + kMarker);
    CHECK_STR(one("Pwd={noop}SuperSecret99;Server=db", ""),
              std::string("Pwd=") + kMarker);
    // Bağlantı dizesinde ';' sınırı korunur (süslü parantezsiz değer).
    CHECK_STR(one("Server=db;Uid=sa;Pwd=ProdDbPass99;Encrypt=yes", ""),
              std::string("Server=db;Uid=sa;Pwd=") + kMarker + ";Encrypt=yes");
    // Tırnaklı değer kendi kapanış tırnağında biter (yapısal sınır).
    CHECK_STR(one("Server=db;Uid=sa;Pwd='My Secret 99';Encrypt=yes", ""),
              std::string("Server=db;Uid=sa;Pwd='") + kMarker + "';Encrypt=yes");
    // JSON yaprağında değer yaprağın sonuna kadar maskelenir, JSON geçerli kalır.
    const std::string j = rasat::redact_message_json(
        R"J({"role":"tool","content":"Pwd={noop}SuperSecret99;Encrypt=yes"})J", std::string());
    CHECK(valid_json_object(j));
    CHECK_STR(json_field(j, "content"), std::string("Pwd=") + kMarker);
    // Satır sonu sınırdır: sonraki satır korunur.
    CHECK_STR(one("Pwd={noop}SuperSecret99\nGORUNUR=ikinci", ""),
              std::string("Pwd=") + kMarker + "\nGORUNUR=ikinci");
}

// r20-K02 (kural 2): 9/12/20/40 sözcüklü adlarda baştaki güçlü çift pencereden
// düşse de anahtar sır sayılır; zararsız metadata soneki bayrak bırakmaz.
void test_r20_keyword_window_widths() {
    const char *const prefixes[] = {"api_key",       "auth_token",  "access_key",
                                    "refresh_token", "private_key", "ssh_key",
                                    "database_url",  "connection_string", "auth_header"};
    const size_t widths[] = {5, 9, 12, 20, 40};
    for (size_t p = 0; p < sizeof(prefixes) / sizeof(prefixes[0]); ++p) {
        for (size_t w = 0; w < sizeof(widths) / sizeof(widths[0]); ++w) {
            std::string name;
            const size_t fill = widths[w] > 2 ? widths[w] - 2 : 0;
            for (size_t i = 0; i < fill; ++i) {
                name += "w";
                name += (char)('a' + (int)(i % 26));
                name += "_";
            }
            name += prefixes[p];
            const std::string secret = "WindowSecret99";
            const std::string plain = name + "=" + secret;
            const std::string out = one(plain, "");
            if (out.find(secret) != std::string::npos)
                std::printf("  r20-K02 sizan (%u sozcuk) %s\n", (unsigned)(fill + 2),
                            name.c_str());
            CHECK(out.find(secret) == std::string::npos);
            const std::string jout = rasat::redact_message_json(
                "{\"" + name + "\":\"" + secret + "\"}", std::string());
            CHECK(jout.find(secret) == std::string::npos);
        }
    }
    // Zararsız metadata soneki: uzun adlar korunur.
    const char *const normal[] = {
        "password_policy_a_b_c_d_e_f_g_h_i_j=strict",
        "a_b_c_d_e_f_g_h_i_j_k_l_count=5",
        "service_prod_eu_west_1_v2_status=ok"};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); ++i)
        CHECK_STR(one(normal[i], ""), std::string(normal[i]));
}

// r20-K03 (kural 3): URL yetkisi `scheme://` sonrası ilk '/', '?', '#', boşluk ya
// da satır sonunda biter; SON '@' öncesi her şey maskelenir. Yol/port olsun
// olmasın, çoklu '@' dahil, satırdaki önceki tırnak sonucu değiştirmez.
void test_r20_url_structural() {
    CHECK_STR(one("https://alice.smith:12345,RealSecret99@db.example.com", ""),
              std::string("https://") + kMarker + "@db.example.com");
    CHECK_STR(one("https://alice.smith:12345,a@b.co,RealSecret99@db.example.com/api", ""),
              std::string("https://") + kMarker + "@db.example.com/api");
    CHECK_STR(one("it's postgres://db.admin:9999'RealSecret99@db.prod.internal", ""),
              std::string("it's postgres://") + kMarker + "@db.prod.internal");
    CHECK_STR(one("foo \\\" bar https://my.org:2026\"RealSecret99@api.example.com", ""),
              std::string("foo \\\" bar https://") + kMarker + "@api.example.com");
    CHECK_STR(one("https://tok.en1234567890,restoftoken99@api.example.com", ""),
              std::string("https://") + kMarker + "@api.example.com");
    // E-posta istisnası URL içinde yok; ayrı e-posta korunur.
    CHECK_STR(one("https://example.com:8443,alice@example.com", ""),
              std::string("https://") + kMarker + "@example.com");
    CHECK_STR(one("iletisim: alice@example.com adresine yazin", ""),
              std::string("iletisim: alice@example.com adresine yazin"));
    // Idempotent.
    const std::string once = one("postgres://u:Sec99@db.example.com/api", "");
    CHECK_STR(one(once, ""), once);
}

// r20-O02 (kural 4): tüm taramalar O(N). 1 MB `a-a-a…` tek satır (eski O(N^2):
// ~430 sn) ve 1 MB karışık metin doğrusal kalır. Hedef <=100 ms; yavaş XP VM payı
// için test eşiği 2000 ms.
void test_r20_linear_scan_perf() {
    std::string hyphen;
    hyphen.reserve(1024u * 1024u + 16u);
    while (hyphen.size() < 1024u * 1024u)
        hyphen += "a-";
    hyphen += "z";
    clock_t t0 = std::clock();
    std::string hout = one(hyphen, "");
    double ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
    std::printf("  r20 perf hyphen 1M: in=%u ms=%.1f\n", (unsigned)hyphen.size(), ms);
    CHECK(hout.size() == hyphen.size()); // maskelenecek atama yok
    CHECK(ms <= 2000.0);

    std::string mixed;
    mixed.reserve(1024u * 1024u + 64u);
    const char *parts[] = {"alpha=12345 ",       "beta=67890 ",
                           ";foo=bar ",          "url=https://a.b/c ",
                           "note: hello world ", "n=42 ",
                           "x-y-z=1 "};
    size_t pi = 0;
    while (mixed.size() < 1024u * 1024u)
        mixed += parts[pi++ % 7];
    mixed += "password=s3cr3t99";
    t0 = std::clock();
    std::string mout = one(mixed, "");
    ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
    std::printf("  r20 perf mixed 1M: in=%u out=%u ms=%.1f\n", (unsigned)mixed.size(),
                (unsigned)mout.size(), ms);
    CHECK(ms <= 2000.0);
    CHECK(mout.find("s3cr3t99") == std::string::npos);

    std::string tok;
    tok.reserve(512u * 1024u + 16u);
    while (tok.size() < 500u * 1024u)
        tok += "token=1 ";
    t0 = std::clock();
    std::string tout = one(tok, "");
    ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
    std::printf("  r20 perf token 500K: in=%u ms=%.1f\n", (unsigned)tok.size(), ms);
    CHECK(ms <= 2000.0);
    CHECK(tout.size() == tok.size()); // çıplak `token = 5` düz metni korunur
}

// ------------------------- r21: kalıcı karşıt inceleme regresyon seti

// `poc_r21_redact.cpp` ve `poc_r21_extra.cpp` içindeki TÜM redaksiyon vakaları.
// R21-U01'deki bilinçli fail-closed aşırı maskelemeler (`api_key_policy_...`)
// korunur; bunlar yeniden yanlış-pozitif gevşemesine çevrilmez.
void test_r21_poc_regressions() {
    struct Case {
        const char *tag;
        const char *in;
        const char *needle;
        bool json;
        bool mask;
    };
    const Case cases[] = {
        // R21-K01: boşluklu/çok sözcüklü sır anahtarları.
        {"MW_API_KEY_COLON_PLAIN", "API Key: RealSecret99", "RealSecret99", false, true},
        {"MW_API_KEY_EQ_PLAIN", "API Key=RealSecret99", "RealSecret99", false, true},
        {"MW_API_KEY_COLON_JSON_LEAF", R"J({"role":"tool","content":"API Key: RealSecret99"})J", "RealSecret99", true, true},
        {"MW_PRIVATE_KEY_COLON", "Private Key: RealSecret99", "RealSecret99", false, true},
        {"MW_ACCESS_KEY_COLON", "Access Key: RealSecret99", "RealSecret99", false, true},
        {"MW_SSH_KEY_COLON", "SSH Key: RealSecret99", "RealSecret99", false, true},
        {"MW_SIGNING_KEY_EQ", "Signing Key=RealSecret99", "RealSecret99", false, true},
        {"MW_MASTER_KEY_COLON", "Master Key: RealSecret99", "RealSecret99", false, true},
        {"MW_ENCRYPTION_KEY_COLON", "Encryption Key: RealSecret99", "RealSecret99", false, true},
        {"MW_AUTH_TOKEN_SPACED_EQ", "Auth Token=My Secret Token 99", "Secret Token 99", false, true},
        {"MW_DATABASE_URL_COLON", "Database URL: RealSecret99", "RealSecret99", false, true},
        {"MW_CONN_STRING_COLON", "Connection String: host=db custom=RealSecret99", "RealSecret99", false, true},
        {"MW_AUTH_HEADER_COLON", "Auth Header: RealSecret99", "RealSecret99", false, true},
        {"MW_USER_PASSWORD_COLON_CTRL", "User Password: RealSecret99", "RealSecret99", false, true},
        {"MW_DB_PASSWORD_EQ_CTRL", "DB Password=RealSecret99", "RealSecret99", false, true},

        // R21-K02: boş tırnak, kabuk/PowerShell kaçışı, çok satır ve YAML.
        {"Q_EMPTY_DQUOTE_PREFIX_PLAIN", R"J(PASSWORD=""RealSecret99)J", "RealSecret99", false, true},
        {"Q_EMPTY_SQUOTE_PREFIX_PLAIN", "PASSWORD=''RealSecret99", "RealSecret99", false, true},
        {"Q_EMPTY_DQUOTE_PREFIX_JSON", R"J({"role":"tool","content":"PASSWORD=\"\"RealSecret99"})J", "RealSecret99", true, true},
        {"Q_EMPTY_SQUOTE_ODBC", "Server=db;Uid=sa;Pwd=''RealSecret99;Encrypt=yes", "RealSecret99", false, true},
        {"Q_POSIX_SHELL_SQUOTE_ESC", R"J(DB_PASSWORD='my'\''RealSecret99')J", "RealSecret99", false, true},
        {"Q_POSIX_SHELL_SQUOTE_ESC_JSON", R"J({"role":"tool","content":"DB_PASSWORD='my'\\''RealSecret99'"})J", "RealSecret99", true, true},
        {"Q_POSIX_SHELL_START_SQUOTE", R"J(DB_PASSWORD=''\''RealSecret99')J", "RealSecret99", false, true},
        {"Q_BASH_CONCAT_PLAIN", R"J(API_KEY="sk_part1"'RealSecret99')J", "RealSecret99", false, true},
        {"Q_ODBC_QUOTED_TRAILING", R"J(Server=db;Uid=sa;Pwd="a;b"RealSecret99;Encrypt=yes)J", "RealSecret99", false, true},
        {"Q_PS_DOUBLED_DQUOTE", R"J($env:DB_PASSWORD = "my""RealSecret99")J", "RealSecret99", false, true},
        {"Q_PS_DOUBLED_SQUOTE", "$env:DB_PASSWORD = 'my''RealSecret99'", "RealSecret99", false, true},
        {"Q_PS_TRIPLE_DQUOTE_START", R"J(DB_PASSWORD="""RealSecret99")J", "RealSecret99", false, true},
        {"Q_TOML_MULTILINE_DQUOTE", "api_key = \"\"\"\nRealSecret99\n\"\"\"", "RealSecret99", false, true},
        {"Q_TOML_MULTILINE_SQUOTE", "api_key = '''\nRealSecret99\n'''", "RealSecret99", false, true},
        {"Q_MULTILINE_QUOTED_PLAIN", "PRIVATE_KEY=\"line1_abc\nRealSecret99\"", "RealSecret99", false, true},
        {"Q_MULTILINE_QUOTED_JSON", "{\"role\":\"tool\",\"content\":\"PRIVATE_KEY=\\\"line1_abc\\nRealSecret99\\\"\"}", "RealSecret99", true, true},
        {"Q_YAML_PIPE_BLOCK", "api_key: |\n  RealSecret99", "RealSecret99", false, true},
        {"Q_YAML_FOLDED_BLOCK", "db_password: >\n  RealSecret99", "RealSecret99", false, true},
        {"Q_YAML_NEXTLINE_VAL", "db_password:\n  RealSecret99", "RealSecret99", false, true},
        {"Q_ENV_BSLASH_CONT", "DB_PASSWORD=part1\\\nRealSecret99", "RealSecret99", false, true},
        {"Q_ENV_BSLASH_CONT_JSON", R"J({"role":"tool","content":"DB_PASSWORD=part1\\\nRealSecret99"})J", "RealSecret99", true, true},
        {"Q_ESC_EMPTY_PREFIX", R"J(PASSWORD=\"\"RealSecret99)J", "RealSecret99", false, true},
        {"Q_ESC_TRAILING", R"J(PASSWORD=\"part1\"RealSecret99)J", "RealSecret99", false, true},
        {"Q_TRIPLE_ESC_JSON_LEAF", R"J({"role":"tool","content":"log: {\\\"password\\\":\\\"RealSecret99\\\"}"})J", "RealSecret99", true, true},
        {"Q_PLAIN_UNQUOTED_INNER_DQUOTE", "PASSWORD=abc\"RealSecret99", "RealSecret99", false, true},
        {"Q_JSON_LEAF_INNER_DQUOTE_CTRL", R"J({"role":"tool","content":"PASSWORD=abc\"RealSecret99"})J", "RealSecret99", true, true},
        {"Q_KEYNAME_EMPTY_DQUOTE_JSON", R"J({"PASSWORD=\"\"RealSecret99":"v"})J", "RealSecret99", true, true},

        // R21-K03 + ham ayırıcılar: URL yetkisi ve JSON anahtar adı da yapraktır.
        {"URL_PLAIN_DQUOTE_COMMA", R"J(https://admin:Secret",99@db.example.com/api)J", "Secret", false, true},
        {"URL_PLAIN_DQUOTE_COLON", R"J(postgres://admin:Secret":99@db.example.com/app)J", "Secret", false, true},
        {"URL_PLAIN_DQUOTE_RBRACE", R"J(postgres://admin:Secret"}99@db.example.com/app)J", "Secret", false, true},
        {"URL_PLAIN_DQUOTE_RBRACK", R"J(postgres://admin:Secret"]99@db.example.com/app)J", "Secret", false, true},
        {"URL_JSON_LEAF_DQUOTE_COMMA_CTRL", R"J({"role":"tool","content":"https://admin:Secret\",99@db.example.com/api"})J", "Secret", true, true},
        {"URL_JSON_KEYNAME_DQUOTE_COMMA", R"J({"https://admin:Secret\",99@db.example.com/api":"ok"})J", "Secret", true, true},
        {"URL_JSON_KEYNAME_DQUOTE_COLON", R"J({"postgres://admin:Secret\":99@db.example.com/app":"ok"})J", "Secret", true, true},
        {"URL_RAW_SLASH_IN_PASS", "postgres://admin:p/RealSecret99@db.example.com/app", "RealSecret99", false, true},
        {"URL_RAW_QMARK_IN_PASS", "postgres://admin:p?RealSecret99@db.example.com/app", "RealSecret99", false, true},
        {"URL_RAW_HASH_IN_PASS", "postgres://admin:p#RealSecret99@db.example.com/app", "RealSecret99", false, true},
        {"URL_RAW_SPACE_IN_PASS", "postgres://admin:my RealSecret99@db.example.com/app", "RealSecret99", false, true},
        {"URL_FP_EMAIL_IN_PATH", "https://example.com/users/alice@example.com", "alice@example.com", false, false},
        {"URL_FP_EMAIL_IN_QUERY", "https://example.com/?email=alice@example.com", "alice@example.com", false, false},
        {"URL_FP_EMAIL_IN_FRAG", "https://example.com/#alice@example.com", "alice@example.com", false, false},
        {"URL_FP_JSON_TWO_FIELDS", R"J({"url":"https://example.com:8443","email":"alice@example.com"})J", "alice@example.com", true, false},
        {"URL_FP_RAW_JSON_TWO_FIELDS", R"J({"url":"https://example.com:8443","email":"alice@example.com"})J", "alice@example.com", false, false},

        // R21-O03: şemasız kullanıcı:parola@host ve yanlış-pozitif sınırı.
        {"SCHEMELESS_PROTO_REL", "//user:RealSecret99@api.example.com/v1", "RealSecret99", false, true},
        {"SCHEMELESS_HTTP_PROXY", "HTTP_PROXY=user:RealSecret99@proxy.corp:8080", "RealSecret99", false, true},
        {"SCHEMELESS_CURL_X", "curl -x user:RealSecret99@proxy.corp:8080 https://example.com", "RealSecret99", false, true},
        {"SCHEMELESS_DB_HOSTPORT", "user:RealSecret99@db.internal:5432/app", "RealSecret99", false, true},
        {"SCHEMELESS_ORACLE_JDBC", "jdbc:oracle:thin:scott/RealSecret99@db.internal:1521:orcl", "RealSecret99", false, true},
        {"SCHEMELESS_FP_CONTACT_EMAIL", "contact:alice@example.com", "alice@example.com", false, false},
        {"SCHEMELESS_FP_MAILTO", "mailto:alice@example.com", "alice@example.com", false, false},
        {"SCHEMELESS_FP_GIT_SSH", "git@github.com:org/repo.git", "git@github.com", false, false},

        // R21-O03: nokta/bölü/iki-nokta, bileşik ve nitelikli anahtar adları.
        {"KEY_DOT_API_KEY_JSON", R"J({"app.api.key":"RealSecret99"})J", "RealSecret99", true, true},
        {"KEY_DOT_ACCESS_KEY_JSON", R"J({"aws.access.key":"RealSecret99"})J", "RealSecret99", true, true},
        {"KEY_DOT_AUTH_TOKEN_JSON", R"J({"app.auth.token":"RealSecret99"})J", "RealSecret99", true, true},
        {"KEY_DOT_PASSWORD_V2_JSON", R"J({"app.password.v2":"RealSecret99"})J", "RealSecret99", true, true},
        {"KEY_DOT_SPRING_PWD_JSON", R"J({"spring.datasource.pwd":"RealSecret99"})J", "RealSecret99", true, true},
        {"KEY_DOT_DB_PASS_JSON", R"J({"db.pass":"RealSecret99"})J", "RealSecret99", true, true},
        {"KEY_DOT_DB_URL_JSON", R"J({"app.database.url":"RealSecret99"})J", "RealSecret99", true, true},
        {"KEY_DOT_API_KEY_PLAIN", "app.api.key=RealSecret99", "RealSecret99", false, true},
        {"KEY_DOT_DB_PASS_PLAIN", "db.pass=RealSecret99", "RealSecret99", false, true},
        {"KEY_SLASH_PASS_V2_JSON", R"J({"/prod/db/password/v2":"RealSecret99"})J", "RealSecret99", true, true},
        {"KEY_COLON_AUTH_TOKEN_JSON", R"J({"auth:token":"RealSecret99"})J", "RealSecret99", true, true},
        {"KEY_COMPOUND_PGPASS_V2", "PGPASSWORD_V2=RealSecret99", "RealSecret99", false, true},
        {"KEY_COMPOUND_MYSQLPASS_PROD", "MYSQLPASSWORD_PROD=RealSecret99", "RealSecret99", false, true},
        {"KEY_COMPOUND_JWTSECRET_OLD", "JWTSECRET_OLD=RealSecret99", "RealSecret99", false, true},
        {"KEY_COMPOUND_MONGOPASS_1", "MONGOPASSWORD_1=RealSecret99", "RealSecret99", false, true},
        {"KEY_COMPOUND_GHTOKEN_BKP", "GITHUBTOKEN_BACKUP=RealSecret99", "RealSecret99", false, true},
        {"KEY_COMPOUND_SENDGRID_V2", "SENDGRIDAPIKEY_V2=RealSecret99", "RealSecret99", false, true},
        {"KEY_QUAL_GITHUB_TOKEN_PROD", "github_token_prod=RealSecret99", "RealSecret99", false, true},
        {"KEY_QUAL_STRIPE_KEY_LIVE", "stripe_key_live=RealSecret99", "RealSecret99", false, true},
        {"KEY_QUAL_OPENAI_KEY_V2", "openai_key_v2=RealSecret99", "RealSecret99", false, true},
        {"KEY_QUAL_DB_PASS_PRIMARY", "db_pass_primary=RealSecret99", "RealSecret99", false, true},
        {"KW_9W_PASS_SIGNING_KEY", "password_signing_key_a_b_c_d_e_f_g=RealSecret99", "RealSecret99", false, true},
        {"KW_9W_PGPASSWORD_DROP", "pgpassword_a_b_c_d_e_f_g_h=RealSecret99", "RealSecret99", false, true},
        // Bilinçli R21-U01 fail-closed FP: güçlü çift düştüğünde metadata sonraki
        // sözcükte kalsa da maskeleme gevşetilmez.
        {"KW_9W_API_KEY_POLICY_FP", "api_key_policy_a_b_c_d_e_f_g=strict", "strict", false, true},
        {"PWD_PATH_FP_CTRL", "PWD=/home/deniz", "/home/deniz", false, false},
        {"PWD_SLASH_PASS_PLAIN", "User=sa Pwd=/RealSecret99", "RealSecret99", false, true},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const Case &c = cases[i];
        const std::string out =
            c.json ? rasat::redact_message_json(c.in, std::string()) : one(c.in, "");
        if (c.json)
            CHECK(valid_json_container(out));
        const bool present = out.find(c.needle) != std::string::npos;
        if (c.mask && present)
            std::printf("  r21 PoC SIZINTI %s: %s\n", c.tag, out.c_str());
        if (!c.mask && !present)
            std::printf("  r21 PoC FAZLA MASKE %s: %s\n", c.tag, out.c_str());
        CHECK(c.mask ? !present : present);
    }
}

// R21-O02: ardışık iki/üç tireli zincirler de tek ilerleyen imleçle doğrusal
// taranır. 1 MB hedefi <=100 ms; XP payı için kalıcı test eşiği 2000 ms.
void test_r21_linear_scan_perf() {
    const char *const units[] = {"a--", "a---"};
    for (size_t u = 0; u < sizeof(units) / sizeof(units[0]); ++u) {
        std::string s;
        s.reserve(1024u * 1024u + 16u);
        while (s.size() < 1024u * 1024u)
            s += units[u];
        s += "z";
        const clock_t t0 = std::clock();
        const std::string out = one(s, "");
        const double ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
        std::printf("  r21 perf hyphen-%u 1M: in=%u ms=%.1f\n", (unsigned)(u + 2),
                    (unsigned)s.size(), ms);
        CHECK(out.size() == s.size());
        CHECK(ms <= 2000.0);
    }

    std::string mixed;
    mixed.reserve(1024u * 1024u + 64u);
    const char *parts[] = {"alpha=12345 ", "beta=67890 ", ";foo=bar ",
                           "url=https://a.b/c ", "note: hello world ", "n=42 ",
                           "x-y-z=1 ", "a--a---", "contact:alice@example.com "};
    size_t pi = 0;
    while (mixed.size() < 1024u * 1024u)
        mixed += parts[pi++ % 9];
    mixed += "password=s3cr3t99";
    const clock_t t0 = std::clock();
    const std::string out = one(mixed, "");
    const double ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
    std::printf("  r21 perf mixed 1M: in=%u out=%u ms=%.1f\n", (unsigned)mixed.size(),
                (unsigned)out.size(), ms);
    CHECK(out.find("s3cr3t99") == std::string::npos);
    CHECK(ms <= 2000.0);
}

// ------------------------- r22: monoton derlem ve dogrudan PoC gerilemeleri

void test_r22_monotonic_corpus() { redact_corpus_monotonic_check(g_checks, g_fail); }

void test_r22_poc_regressions() {
    struct Case {
        const char *tag;
        const char *in;
        const char *needle;
        bool message_json;
        bool mask;
        bool validate_raw_json;
    };
    const Case cases[] = {
        // R22-K01: nokta/cift-tire zincirinin SON bileseni sifirlanmamalidir.
        {"DOT_SELF_TOKEN", "self.token=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_CONFIG_PWD", "config.pwd=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_CONN_PWD", "conn.pwd=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_REQ_TOKEN_COLON", "req.token: RealSecret99", "RealSecret99", false, true, false},
        {"DOT_RESP_TOKEN", "resp.token=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_DATA_TOKEN", "data.token=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_BODY_TOKEN", "body.token=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_STATE_TOKEN", "state.token=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_OPTS_PWD", "opts.pwd=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_CFG_UPPER_TOKEN", "cfg.TOKEN=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_ENV_UPPER_PWD", "env.PWD=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_V2_TOKEN", "v2.token=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_V2_UPPER_TOKEN", "v2.TOKEN=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_FOO_BAR_TOKEN", "foo.bar.token=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_FOO_BAR_PWD", "foo.bar.pwd=RealSecret99", "RealSecret99", false, true, false},
        {"HYPHEN2_FOO_UPPER_TOKEN", "foo--TOKEN=RealSecret99", "RealSecret99", false, true, false},
        {"HYPHEN2_FOO_PWD", "foo--pwd=RealSecret99", "RealSecret99", false, true, false},
        {"HYPHEN2_FOO_TOKEN", "foo--token=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_MYOBJ_QUOTED_TOKEN", "myobj.token=\"RealSecret99\"", "RealSecret99", false, true, false},
        {"DOT_JSON_LEAF_SELF_TOKEN", R"J({"role":"tool","content":"self.token=RealSecret99"})J", "RealSecret99", true, true, false},
        {"DOT_JSON_LEAF_CONFIG_PWD", R"J({"role":"tool","content":"config.pwd=RealSecret99"})J", "RealSecret99", true, true, false},
        {"DOT_JSON_LEAF_RESP_TOKEN", R"J({"role":"tool","content":"resp.token: RealSecret99"})J", "RealSecret99", true, true, false},
        {"DOT_SELF_PASSWORD_CTRL", "self.password=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_APP_TOKEN_CTRL", "app.token=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_DB_PWD_CTRL", "db.pwd=RealSecret99", "RealSecret99", false, true, false},
        {"DOT_DIGIT_MULTIWORD", "1.API Key: RealSecret99", "RealSecret99", false, true, false},

        // R22-K02: gercek kapanis sonrasi yorum/kabuk zinciri ve cok satir.
        {"ML_QUOTE_COMMENT", "PRIVATE_KEY=\"line1\nRealSecret99\" # staging key", "RealSecret99", false, true, false},
        {"ML_QUOTE_AND", "PRIVATE_KEY=\"line1\nRealSecret99\" && deploy", "RealSecret99", false, true, false},
        {"ML_QUOTE_PIPE", "PRIVATE_KEY=\"line1\nRealSecret99\" | base64", "RealSecret99", false, true, false},
        {"ML_SQUOTE_COMMENT", "PRIVATE_KEY='line1\nRealSecret99' # comment", "RealSecret99", false, true, false},
        {"ML_QUOTE_JSON_COMMENT", "{\"role\":\"tool\",\"content\":\"PRIVATE_KEY=\\\"line1\\nRealSecret99\\\" # comment\"}", "RealSecret99", true, true, false},
        {"ML_QUOTE_10SPACES", "PRIVATE_KEY=\"line1\nRealSecret99\"          \nOTHER=1", "RealSecret99", false, true, false},
        {"ML_ESC_QUOTE_COMMENT", "PRIVATE_KEY=\\\"line1\nRealSecret99\\\" # comment", "RealSecret99", false, true, false},

        // YAML baslik yorumu ve blok icindeki bos satirlar degerin parcasidir.
        {"YAML_PIPE_BLANK_LINE", "api_key: |\n  line1\n\n  RealSecret99", "RealSecret99", false, true, false},
        {"YAML_PIPE_HEADER_COMMENT", "api_key: | # prod secret\n  RealSecret99", "RealSecret99", false, true, false},
        {"YAML_PIPE_CHOMP_COMMENT", "db_password: |- # secret\n  RealSecret99", "RealSecret99", false, true, false},
        {"YAML_EMPTY_COMMENT", "db_password: # secret\n  RealSecret99", "RealSecret99", false, true, false},
        {"YAML_FOLD_BLANK_LINE", "api_key: >-\n  line1\n\n  RealSecret99", "RealSecret99", false, true, false},
        {"YAML_JSON_LEAF_BLANK", "{\"role\":\"tool\",\"content\":\"api_key: |\\n  line1\\n\\n  RealSecret99\"}", "RealSecret99", true, true, false},
        {"YAML_JSON_LEAF_COMMENT", "{\"role\":\"tool\",\"content\":\"api_key: | # prod\\n  RealSecret99\"}", "RealSecret99", true, true, false},

        // PowerShell/POSIX ciftlenmis-kacisli tirnaklar degeri ortada kesmemeli.
        {"PS_DBLQUOTE_COMMA", R"J($env:DB_PASSWORD = "abc"",RealSecret99")J", "RealSecret99", false, true, false},
        {"PS_DBLQUOTE_SEMI", R"J($env:DB_PASSWORD = "abc"";RealSecret99")J", "RealSecret99", false, true, false},
        {"PS_DBLQUOTE_RBRACE", R"J($env:DB_PASSWORD = "abc""}RealSecret99")J", "RealSecret99", false, true, false},
        {"PS_DBLQUOTE_RBRACK", R"J($env:DB_PASSWORD = "abc""]RealSecret99")J", "RealSecret99", false, true, false},
        {"PS_SQUOTE_COMMA", "$env:DB_PASSWORD = 'abc'',RealSecret99'", "RealSecret99", false, true, false},
        {"PS_SQUOTE_SEMI", "$env:DB_PASSWORD = 'abc'';RealSecret99'", "RealSecret99", false, true, false},
        {"POSIX_SQUOTE_ESC_COMMA", R"J(DB_PASSWORD='my'\'',RealSecret99')J", "RealSecret99", false, true, false},
        {"POSIX_SQUOTE_ESC_SEMI", R"J(DB_PASSWORD='my'\'';RealSecret99')J", "RealSecret99", false, true, false},
        {"POSIX_SQUOTE_ESC_RBRACE", R"J(DB_PASSWORD='my'\''}RealSecret99')J", "RealSecret99", false, true, false},
        {"POSIX_SQUOTE_ESC_NL", "DB_PASSWORD='my'\\''\nRealSecret99'", "RealSecret99", false, true, false},
        {"POSIX_START_SQUOTE_COMMA", R"J(DB_PASSWORD=''\'',RealSecret99')J", "RealSecret99", false, true, false},
        {"EMPTY_DQUOTE_COMMA", R"J(PASSWORD="",RealSecret99)J", "RealSecret99", false, true, false},
        {"EMPTY_DQUOTE_SEMI", R"J(PASSWORD="";RealSecret99)J", "RealSecret99", false, true, false},
        {"EMPTY_DQUOTE_RBRACE", R"J(PASSWORD=""}RealSecret99)J", "RealSecret99", false, true, false},
        {"EMPTY_SQUOTE_COMMA", "PASSWORD='',RealSecret99", "RealSecret99", false, true, false},
        {"EMPTY_SQUOTE_SEMI", "PASSWORD='';RealSecret99", "RealSecret99", false, true, false},
        {"TOML_EMPTY6_COMMA", "api_key = \"\"\"\"\"\",RealSecret99", "RealSecret99", false, true, false},
        {"PS_TRIPLE_SINGLELINE_SECRET", "DB_PASSWORD=\"\"\"RealSecret99\"\nPUBLIC_USER=alice", "RealSecret99", false, true, false},
        {"PS_TRIPLE_SWALLOW_NEXTLINE", "DB_PASSWORD=\"\"\"RealSecret99\"\nPUBLIC_USER=alice", "PUBLIC_USER=alice", false, false, false},

        // R22-O02: ham redact_secrets ciktisi gecerli JSON kalmalidir.
        {"RAW_JSON_ARR_NUM", R"J(["PASSWORD=RealSecret99", 42])J", "RealSecret99", false, true, true},
        {"RAW_JSON_ARR_BOOL", R"J(["PASSWORD=RealSecret99", true])J", "RealSecret99", false, true, true},
        {"RAW_JSON_ARR_OBJ", R"J(["PASSWORD=RealSecret99", {"k":"v"}])J", "RealSecret99", false, true, true},
        {"RAW_JSON_KEY_NUM", R"J({"PASSWORD=RealSecret99": 123})J", "RealSecret99", false, true, true},
        {"RAW_JSON_PRETTY_NL", "{\"k\":\"PASSWORD=RealSecret99\",\n\"b\":1}", "RealSecret99", false, true, true},
        {"RAW_JSON_NORMAL_CTRL", R"J({"k":"PASSWORD=RealSecret99","b":42})J", "RealSecret99", false, true, true},

        // R22 bilinen sinirlar: PoC kapisinda bunlar da leaked=0 olmalidir.
        {"URL_DOTUSER_NUMPASS_SLASH", "https://john.doe:1234/RealSecret99@db.example.com/app", "RealSecret99", false, true, false},
        {"URL_DOTUSER_NUMPASS_QMARK", "https://svc.bot:999?RealSecret99@db.example.com/app", "RealSecret99", false, true, false},
        {"URL_DOTUSER_NUMPASS_HASH", "https://alice.smith:2026#RealSecret99@db.example.com/app", "RealSecret99", false, true, false},
        {"URL_DOTUSER_NUMPASS_SPACE", "https://alice.smith:2026 RealSecret99@db.example.com/app", "RealSecret99", false, true, false},
        {"URL_RAW_DQUOTE_COMMA_DQUOTE", R"J(https://admin:Secret","99@db.example.com/api)J", "Secret", false, true, false},
        {"URL_RAW_DQUOTE_COLON_DQUOTE", R"J(https://admin:Secret":"99@db.example.com/api)J", "Secret", false, true, false},
        {"URL_TWO_SPACES_PASS", "postgres://admin:my big RealSecret99@db.example.com/app", "RealSecret99", false, true, false},

        // R22-O03: tek etiketli host:port kabul; URL yolundaki eposta korunur.
        {"SCHEMELESS_SINGLELABEL_PROXY", "HTTP_PROXY=user:RealSecret99@proxy:8080", "RealSecret99", false, true, false},
        {"SCHEMELESS_SINGLELABEL_CURL", "curl -x user:RealSecret99@proxy:8080 https://example.com", "RealSecret99", false, true, false},
        {"SCHEMELESS_SINGLELABEL_LOCALHOST", "user:RealSecret99@localhost:5432/app", "RealSecret99", false, true, false},
        {"SCHEMELESS_SINGLELABEL_PROTOREL", "//user:RealSecret99@redis:6379/0", "RealSecret99", false, true, false},
        {"URL_FP_PORT_EMAIL_PATH", "https://example.com:8443/users/alice@example.com", "alice@example.com", false, false, false},
        {"URL_FP_PORT_EMAIL_QUERY", "https://example.com:8443/?email=alice@example.com", "alice@example.com", false, false, false},
        {"URL_FP_PORT_EMAIL_FRAG", "https://example.com:8443/#alice@example.com", "alice@example.com", false, false, false},
        {"URL_FP_COLON_IN_QUERY_EMAIL", "https://example.com/api?k=v:1&email=alice@example.com", "alice@example.com", false, false, false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const Case &c = cases[i];
        const std::string out = c.message_json ? rasat::redact_message_json(c.in, std::string())
                                               : one(c.in, "");
        if (c.message_json || c.validate_raw_json)
            CHECK(valid_json_container(out));
        const bool present = out.find(c.needle) != std::string::npos;
        if (c.mask == present)
            std::printf("  r22 PoC %s %s: %s\n", c.mask ? "SIZINTI" : "FAZLA MASKE", c.tag,
                        out.c_str());
        CHECK(c.mask ? !present : present);
    }
}

// R22-O01: '@' olmayan patolojik girdilerde her baslangic konumu satir sonuna
// kadar yeniden taranmaz. Once 50K ile kirmizi uretilir; 1 MB olcumleri ayrica
// raporlanir. Duzeltilmis kodda 500 ms esigi genis XP payi birakir.
void test_r22_linear_scan_perf() {
    const char *const units[] = {"/", "a:", "a://b:c/", "http://localhost:8080/x,"};
    const char *const names[] = {"slashes", "colons", "url-colon", "url-localhost"};
    for (size_t u = 0; u < sizeof(units) / sizeof(units[0]); ++u) {
        std::string s;
        s.reserve(50000u + 32u);
        while (s.size() < 50000u)
            s += units[u];
        const clock_t t0 = std::clock();
        const std::string out = one(s, "");
        const double ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
        std::printf("  r22 perf %s 50K: in=%u out=%u ms=%.1f\n", names[u],
                    (unsigned)s.size(), (unsigned)out.size(), ms);
        CHECK(out.size() == s.size());
        CHECK(ms <= 500.0);
    }
}

// ------------------------- r23: R23-K01 (URL), R23-K03 (cok satirli kuyruk),
// bos tirnak FP ve satir sonu '@' ile 1 MB O(N) tarama dogrulamasi.

void test_r23_poc_regressions() {
    struct Case {
        const char *tag;
        const char *in;
        const char *needle;
        bool message_json;
        bool mask;
        bool validate_raw_json;
    };
    const Case cases[] = {
        // R23-K01: sayisal parola + ayirici (yolsuz ve coklu '@', JSON dahil).
        {"URL_NUMPASS_SLASH_NOPATH", "https://admin:1234/RealSecret99@db.example.com", "RealSecret99", false, true, false},
        {"URL_PG_NUMPASS_SLASH_NOPATH", "postgres://admin:1234/RealSecret99@db.example.com", "RealSecret99", false, true, false},
        {"URL_NUMPASS_QMARK_NOPATH", "http://user:1234?RealSecret99@api.example.com", "RealSecret99", false, true, false},
        {"URL_NUMPASS_HASH_NOPATH", "http://user:1234#RealSecret99@api.example.com", "RealSecret99", false, true, false},
        {"URL_NUMPASS_SPACE_NOPATH", "https://admin:1234 RealSecret99@db.example.com", "RealSecret99", false, true, false},
        {"URL_NUMPASS_SPACE_PORT_NOPATH", "postgres://admin:1234 RealSecret99@db.example.com:5432", "RealSecret99", false, true, false},
        {"URL_NUMPASS_SLASH_TWO_AT", "https://admin:1234/p@RealSecret99@db.example.com/app", "RealSecret99", false, true, false},
        {"URL_NUMPASS_QMARK_TWO_AT", "https://admin:1234?p@RealSecret99@db.example.com/app", "RealSecret99", false, true, false},
        {"URL_NUMPASS_SPACE_TWO_AT", "https://admin:1234 Real@RealSecret99@db.example.com/app", "RealSecret99", false, true, false},
        {"URL_DOTUSER_NUMPASS_TWO_AT", "https://john.doe:1234/p@RealSecret99@db.example.com/app", "RealSecret99", false, true, false},
        {"URL_RAW_DQUOTE_COMMA_TWO_AT", R"J(https://admin:Secret","99@RealSecret99@db.example.com/api)J", "RealSecret99", false, true, false},
        {"URL_RAW_DQUOTE_NUM_BRACK_NOPATH", R"J(https://admin:Secret",123]RealSecret99@db.example.com)J", "RealSecret99", false, true, false},
        {"URL_NUMPASS_SLASH_LOCALHOST_NOPATH", "postgres://admin:1234/RealSecret99@localhost:5432", "RealSecret99", false, true, false},
        {"URL_JSON_NUMPASS_SLASH_NOPATH", R"J({"role":"tool","content":"https://admin:1234/RealSecret99@db.example.com"})J", "RealSecret99", true, true, false},
        {"URL_JSON_NUMPASS_SLASH_TWO_AT", R"J({"role":"tool","content":"https://admin:1234/p@RealSecret99@db.example.com/app"})J", "RealSecret99", true, true, false},
        {"URL_JSON_NUMPASS_SPACE_PORT", R"J({"role":"tool","content":"postgres://admin:1234 RealSecret99@db.example.com:5432"})J", "RealSecret99", true, true, false},

        // R23-K01: cok-URL / ham JSON / komut satirlari bozulmamali.
        {"FALLBACK_RAW_JSON_TWO_URLS",
         R"J({"url":"http://localhost:8080/api","db":"postgres://admin:RealSecret99@db.example.com/app"})J",
         "RealSecret99", false, true, true},
        {"FALLBACK_RAW_JSON_TWO_URLS_KEEP",
         R"J({"url":"http://localhost:8080/api","db":"postgres://admin:RealSecret99@db.example.com/app"})J",
         "\"db\":\"postgres://", false, false, true},
        {"FALLBACK_RAW_JSON_PORT_AND_EMAIL_PATH",
         R"J({"a":"https://example.com:8443/v1","b":"https://example.com/users/alice@example.com/profile"})J",
         "\"b\":\"https://example.com/users/alice@example.com/profile\"", false, false, true},
        {"FALLBACK_RAW_JSON_PORT_AND_NPM_VER",
         R"J({"url":"http://localhost:8080/bundle.js","pkg":"react@18.2.0/index.js"})J",
         "\"pkg\":\"react@18.2.0/index.js\"", false, false, true},
        {"FALLBACK_PLAIN_TWO_URLS_CMD",
         "curl http://localhost:8080/health && git clone ssh://git@github.com/org/repo",
         "localhost:8080/health", false, false, false},
        {"FALLBACK_PLAIN_LOG_NPM_VER",
         "GET http://localhost:8080/bundle.js failed at react@18.2.0/index.js",
         "localhost:8080/bundle.js", false, false, false},
        {"FALLBACK_JSON_LEAF_TWO_URLS",
         R"J({"role":"tool","content":"curl http://localhost:8080/health && git clone ssh://git@github.com/org/repo"})J",
         "localhost:8080/health", true, false, false},

        // R23-K03: cok satirli tirnakli deger kuyruklari (//, >, <, komut/env).
        {"ML_ESC_QUOTE_SLASHCOMMENT", "PRIVATE_KEY=\\\"line1\nRealSecret99\\\" // comment", "RealSecret99", false, true, false},
        {"ML_ESC_QUOTE_REDIR", "PRIVATE_KEY=\\\"line1\nRealSecret99\\\" > key.pem", "RealSecret99", false, true, false},
        {"ML_ESC_QUOTE_INLINECMD", "API_KEY=\\\"line1\nRealSecret99\\\" node app.js", "RealSecret99", false, true, false},
        {"ML_QUOTE_SLASHCOMMENT", "PRIVATE_KEY=\"line1\nRealSecret99\" // staging key", "RealSecret99", false, true, false},
        {"ML_QUOTE_REDIR", "PRIVATE_KEY=\"line1\nRealSecret99\" > key.pem", "RealSecret99", false, true, false},
        {"ML_QUOTE_LT_REDIR", "PRIVATE_KEY=\"line1\nRealSecret99\" < input.txt", "RealSecret99", false, true, false},
        {"ML_QUOTE_INLINECMD", "API_KEY=\"line1\nRealSecret99\" node app.js", "RealSecret99", false, true, false},
        {"ML_QUOTE_TWO_ENV", "API_KEY=\"line1\nRealSecret99\" OTHER=1", "RealSecret99", false, true, false},
        {"ML_SQUOTE_REDIR", "PRIVATE_KEY='line1\nRealSecret99' > key.pem", "RealSecret99", false, true, false},
        {"ML_SQUOTE_SLASHCOMMENT", "PRIVATE_KEY='line1\nRealSecret99' // comment", "RealSecret99", false, true, false},
        {"ML_JSON_QUOTE_SLASHCOMMENT", "{\"role\":\"tool\",\"content\":\"PRIVATE_KEY=\\\"line1\\nRealSecret99\\\" // comment\"}", "RealSecret99", true, true, false},
        {"ML_JSON_QUOTE_REDIR", "{\"role\":\"tool\",\"content\":\"PRIVATE_KEY=\\\"line1\\nRealSecret99\\\" > key.pem\"}", "RealSecret99", true, true, false},
        {"ML_JSON_QUOTE_INLINECMD", "{\"role\":\"tool\",\"content\":\"API_KEY=\\\"line1\\nRealSecret99\\\" node app.js\"}", "RealSecret99", true, true, false},

        // r23 bos tirnak FP gerilemesi ve yol ici e-posta korumasi.
        {"EMPTY_DQUOTE_SEMI_NEXT_FP", "PASSWORD=\"\" ; PUBLIC_USER=alice", "PUBLIC_USER=alice", false, false, false},
        {"EMPTY_DQUOTE_HASH_COMMENT_FP", "PASSWORD=\"\" # empty\nPUBLIC_USER=alice", "PUBLIC_USER=alice", false, false, false},
        {"EMPTY_DQUOTE_JSON_LEAF_FP", R"J({"role":"tool","content":"PASSWORD=\"\" ; PUBLIC_USER=alice"})J", "PUBLIC_USER=alice", true, false, false},
        {"URL_PORT_EMAIL_PROFILE_FP", "https://example.com:8443/users/alice@example.com/profile#ok", "alice@example.com/profile#ok", false, false, false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const Case &c = cases[i];
        const std::string out = c.message_json ? rasat::redact_message_json(c.in, std::string())
                                               : one(c.in, "");
        if (c.message_json || c.validate_raw_json)
            CHECK(valid_json_container(out));
        const bool present = out.find(c.needle) != std::string::npos;
        if (c.mask == present)
            std::printf("  r23 PoC %s %s: %s\n", c.mask ? "SIZINTI" : "FAZLA MASKE", c.tag,
                        out.c_str());
        CHECK(c.mask ? !present : present);
    }
    // Kuyruklar korunmali: yorum/yonlendirme/komut silinmemeli.
    CHECK_STR(one("PRIVATE_KEY=\"line1\nRealSecret99\" // staging key", ""),
              std::string("PRIVATE_KEY=\"") + kMarker + "\" // staging key");
    CHECK_STR(one("PRIVATE_KEY=\"line1\nRealSecret99\" > key.pem", ""),
              std::string("PRIVATE_KEY=\"") + kMarker + "\" > key.pem");
    CHECK_STR(one("API_KEY=\"line1\nRealSecret99\" node app.js", ""),
              std::string("API_KEY=\"") + kMarker + "\" node app.js");
    CHECK_STR(one("PASSWORD=\"\" ; PUBLIC_USER=alice", ""),
              std::string("PASSWORD=\"\" ; PUBLIC_USER=alice"));
}

// r23: satir sonunda '@' varken de 1 MB patolojik girdiler O(N) kalmalidir ve
// cok-URL tekrarlarinda metin yutulmamalidir.
void test_r23_trailing_at_perf_1m() {
    const char *const units[] = {"http://localhost:8080/x,", "a:", "a://b:c/", "/"};
    const char *const tails[] = {" alice@example.com", "alice@example.com",
                                 " alice@example.com", "alice@example.com"};
    const char *const names[] = {"localhost-at", "colons-at", "url-colon-at", "slashes-at"};
    for (size_t u = 0; u < sizeof(units) / sizeof(units[0]); ++u) {
        std::string s;
        s.reserve(1024u * 1024u + 64u);
        while (s.size() < 1024u * 1024u)
            s += units[u];
        s += tails[u];
        const clock_t t0 = std::clock();
        const std::string out = one(s, "");
        const double ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
        std::printf("  r23 perf %s 1M: in=%u out=%u ms=%.1f\n", names[u],
                    (unsigned)s.size(), (unsigned)out.size(), ms);
        CHECK(out.size() == s.size());
        CHECK(ms <= 1000.0);
    }
}

} // namespace

int main() {
    test_known_secret_everywhere();
    test_authorization_bearer();
    test_env_and_set_assignments();
    test_sk_patterns();
    test_false_positives();
    test_known_secret_json_escaped();
    test_r11_unclosed_quote();
    test_r11_secret_key_names();
    test_r11_json_colon_and_auth_schemes();
    test_r11_pem_block();
    test_r11_false_positive_boundary();
    test_r11_structural_double_escape();
    test_r11_structural_broken_line_keeps_later_lines();
    test_r11_structural_json_file_content();
    test_r11_structural_nested_array_and_known_secret();
    test_r11_structural_fail_closed();
    test_r11_structural_depth_limit();
    test_r12_key_name_secret();
    test_r12_camel_and_hyphen_keys();
    test_r12_secret_container_and_dup_keys();
    test_r12_single_quoted_headers();
    test_r12_false_positive_boundary();
    test_r13_json_auth_headers();
    test_r13_plural_secret_keys();
    test_r13_token_counters_preserved();
    test_r13_suffixed_secret_keys();
    test_r13_benign_key_false_positive();
    test_r13_key_name_secret_patterns();
    test_r13_value_scheme_prefix();
    test_r14_abbrev_key_names();
    test_r14_extra_secret_names();
    test_r14_url_credentials();
    test_r14_scheme_requires_space();
    test_r16_dsn_and_connection_strings();
    test_r16_url_password_specials();
    test_r16_basic_lowercase();
    test_r16_compound_key_names();
    test_r16_json_validity_stress();
    test_r17_conn_string_tail();
    test_r17_leaf_dquote_assignment();
    test_r17_secret_suffix_names();
    test_r17_solo_mixed_case();
    test_r17_leaf_url_email();
    test_r17_basic_short_token();
    test_r17_perf_single_line();
    test_r18_poc_regressions();
    test_r18_known_secret_quote_bslash();
    test_r18_odbc_braced_password();
    test_r18_url_authority_boundary();
    test_r18_long_key_names();
    test_r18_bare_assignment_perf();
    test_r20_poc_regressions();
    test_r20_value_to_line_end();
    test_r20_keyword_window_widths();
    test_r20_url_structural();
    test_r20_linear_scan_perf();
    test_r21_poc_regressions();
    test_r21_linear_scan_perf();
    test_r22_monotonic_corpus();
    test_r22_poc_regressions();
    test_r22_linear_scan_perf();
    test_r23_poc_regressions();
    test_r23_trailing_at_perf_1m();

    if (g_fail != 0) {
        std::printf("%d/%d PASS (%d FAIL)\n", g_checks - g_fail, g_checks, g_fail);
        std::printf("SONUC: %d PASS, %d FAIL\n", g_checks - g_fail, g_fail);
        return 1;
    }
    std::printf("%d/%d PASS\n", g_checks, g_checks);
    std::printf("SONUC: %d PASS, 0 FAIL\n", g_checks);
    return 0;
}
