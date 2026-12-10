// Rasat Agent — agent loop (v0.0.2) uygulamasi.
// OpenAI uyumlu akisli tool_calls dongusu: istek kurma, SSE biriktirme, onay kapisi,
// arac calistirma ve gecmis yonetimi. Platformdan bagimsiz: <windows.h> icermez.
// Istisna firlatmaz: run_turn gövdesi try/catch ile sarilidir (std::bad_alloc dahil).
#include "core/agent_loop.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "cJSON.h"
#include "core/approval.h"
#include "core/chat.h"
#include "core/i18n.h"
#include "core/json_guard.h"
#include "core/prune.h"
#include "core/retry.h"
#include "core/sensitive_name.h"
#include "core/text.h"
#include "tools/memory_tool.h"
#include "tools/registry.h"

namespace rasat {

// Tanimi src/core/reasoning.cpp'de: istek govdesine dusunme seviyesi alan(lar)ini
// ekler (Hermes agent/reasoning_effort.py kademeleri). reasoning.h sozlesmesi bu
// dalgada degismedigi icin ilan burada tutulur; tek uygulama reasoning.cpp'dedir.
void reasoning_request_fields(const std::string &model, const std::string &effort, cJSON *root);

namespace {

// Tasima hatasindaki govde ozetinin ust siniri (chat.h brief_error).
const size_t kMaxErrorBodySummary = 300;
// Oturum onayi anahtar sayisi ust siniri (bellek siniri).
const size_t kMaxSessionApprovals = 256;

const char *kOomResult = "{\"ok\":false,\"error\":\"bellek yetersiz\"}";

// stream_accum.cpp'nin yalniz arguman/ad kaynakli red nedenleri (kurtarilabilir).

bool cancelled(volatile long *flag) { return flag != 0 && *flag != 0; }

std::string json_print_and_free(cJSON *root) {
    if (root == 0)
        return std::string();
    char *s = cJSON_PrintUnformatted(root);
    std::string out = (s != 0) ? std::string(s) : std::string();
    if (s != 0)
        cJSON_free(s);
    cJSON_Delete(root);
    return out;
}

// {"ok":false,"error":"..."} sonucu (arac calistirilmadan uretilen hatalar).
std::string error_result(const std::string &message) {
    cJSON *o = cJSON_CreateObject();
    if (o == 0)
        return std::string(kOomResult);
    cJSON_AddBoolToObject(o, "ok", 0);
    cJSON_AddStringToObject(o, "error", message.c_str());
    return json_print_and_free(o);
}

std::string default_system_prompt(const std::string &cwd_utf8) {
    std::string p =
        "You are Rasat, an agent running on Windows (Windows XP and 2000 included). "
        "Commands run through cmd.exe (the classic Windows shell), not bash. ";
    if (!cwd_utf8.empty())
        p += "The working folder is: " + cwd_utf8 + ". ";
    p += "Use the provided tools whenever they help; you may request several in one turn. "
         "Read a file with read_file before you overwrite it. "
         "Answer in the user's language. "
         "Explain a destructive action before you run it.";
    return p;
}

// Akistaki bir arac cagrisi (assistant mesaji ve tool mesaji ayni kimligi kullanir).
struct CallInfo {
    std::string id;
    std::string name;
    std::string arguments;
    bool args_valid = false;
};

bool executable_finish_reason(const std::string &fr) {
    return fr == "tool_calls" || fr == "stop" || fr == "function_call";
}

// Red nedeni YALNIZ araç argumani/ad kaynakliysa tur kurtarilabilir: her cagri icin
// hata tool mesaji yazilir ve model duzeltebilsin diye dongu surer (brief 3.h).
bool recoverable_tool_rejection(const StreamAccumulator &acc) {
    if (!acc.has_tool_calls() || !acc.complete() || !acc.error().empty())
        return false;
    if (!acc.rejected() || !executable_finish_reason(acc.finish_reason()))
        return false;
    return acc.argument_rejection_only();
}

std::string protocol_error_text(const StreamAccumulator &acc) {
    std::string reason = acc.rejection_reason();
    if (reason.empty()) {
        if (!acc.error().empty())
            reason = acc.error();
        else if (!acc.complete())
            reason = "akis finish_reason olmadan kesildi";
        else
            reason = "bilinmeyen protokol hatasi";
    }
    return "protokol hatasi: " + reason;
}

// JSON argumanindan tek bir string alan okur (yan etkisiz).
bool args_string(const std::string &args_json, const char *key, std::string &out) {
    // R7-K02: NUL'da kirpilmis deger onay ekranina yanlis ozet tasirdi.
    if (json_has_nul_escape(args_json))
        return false;
    const char *end = 0;
    cJSON *root = cJSON_ParseWithLengthOpts(args_json.c_str(), args_json.size() + 1, &end, 1);
    if (root == 0)
        return false;
    bool ok = false;
    if (cJSON_IsObject(root)) {
        const cJSON *it = cJSON_GetObjectItemCaseSensitive(root, key);
        if (cJSON_IsString(it) && it->valuestring != 0) {
            out.assign(it->valuestring);
            ok = true;
        }
    }
    cJSON_Delete(root);
    return ok;
}

// memory araci onay ozeti: memory_tool'daki tek ortak ayristiricidan uretilir.
std::string memory_summary(const std::string &args_json, std::string &err_out) {
    const MemoryCallParsed parsed = parse_memory_ops(args_json);
    if (!parsed.ok) {
        err_out = parsed.error;
        return std::string();
    }
    err_out.clear();
    return format_memory_approval_summary(parsed);
}

// ---------------------------------------------------------------- R27-O3 okuma kapısı
// read_file/list_dir: hassas ad ya da cwd dışı hedef Normal modda (ve bilinmeyen
// modda) onay ister; YOLO bugünkü gibi sormaz. Yol çözümlemesi SÖZLÜKSELDİR
// (core katmanı platformdan bağımsızdır; junction çözümü yapılmaz — araç sonucu
// "reparse" işaretini taşır). Karşılaştırma Windows semantiğiyle büyük/küçük
// harf duyarsızdır; '.'/'..' bileşenleri sözlüksel daraltılır.

std::string lower_ascii_copy(const std::string &s) {
    std::string out = s;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] >= 'A' && out[i] <= 'Z')
            out[i] = static_cast<char>(out[i] - 'A' + 'a');
    }
    return out;
}

bool is_path_sep_at(const std::string &s, size_t i) {
    return i < s.size() && (s[i] == '\\' || s[i] == '/');
}

std::vector<std::string> split_path_components(const std::string &p) {
    std::vector<std::string> parts;
    size_t i = 0;
    while (i <= p.size()) {
        size_t j = i;
        while (j < p.size() && p[j] != '\\' && p[j] != '/')
            ++j;
        if (j > i)
            parts.push_back(p.substr(i, j - i));
        if (j >= p.size())
            break;
        i = j + 1;
    }
    return parts;
}

std::vector<std::string> normalize_path_components(std::vector<std::string> base,
                                                   const std::vector<std::string> &parts) {
    for (size_t i = 0; i < parts.size(); ++i) {
        if (parts[i] == ".")
            continue;
        if (parts[i] == "..") {
            if (!base.empty())
                base.pop_back();
            continue;
        }
        base.push_back(lower_ascii_copy(parts[i]));
    }
    return base;
}

bool parse_absolute_drive_path(const std::string &p, char &drive_out,
                               std::vector<std::string> &comps_out) {
    if (!(p.size() >= 3 && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
          p[1] == ':' && is_path_sep_at(p, 2)))
        return false;
    drive_out = (p[0] >= 'a' && p[0] <= 'z') ? static_cast<char>(p[0] - 'a' + 'A') : p[0];
    comps_out = normalize_path_components(std::vector<std::string>(),
                                          split_path_components(p.substr(3)));
    return true;
}

struct ReadPathInfo {
    bool valid = false;   // mutlak sürücü yolu olarak sınıflandırılabildi
    bool network = false; // UNC / ad alanı (\\ ile başlar)
    char drive = 0;       // büyük harf sürücü, yoksa 0
    std::vector<std::string> comps; // küçük harfe çevrilmiş, daraltılmış bileşenler
    bool empty() const { return comps.empty(); }
    std::string basename() const { return comps.empty() ? std::string() : comps.back(); }
};

ReadPathInfo resolve_read_target(const std::string &cwd_utf8, const std::string &path_utf8) {
    ReadPathInfo info;
    char cwd_drive = 0;
    std::vector<std::string> cwd_comps;
    const bool cwd_valid = parse_absolute_drive_path(cwd_utf8, cwd_drive, cwd_comps);

    const bool starts_pair_sep = is_path_sep_at(path_utf8, 0) && is_path_sep_at(path_utf8, 1);
    if (starts_pair_sep) {
        info.network = true;
        info.comps = normalize_path_components(std::vector<std::string>(),
                                               split_path_components(path_utf8));
        return info;
    }
    if (path_utf8.size() >= 2 &&
        ((path_utf8[0] >= 'A' && path_utf8[0] <= 'Z') || (path_utf8[0] >= 'a' && path_utf8[0] <= 'z')) &&
        path_utf8[1] == ':') {
        if (is_path_sep_at(path_utf8, 2)) {
            info.valid = parse_absolute_drive_path(path_utf8, info.drive, info.comps);
        } else {
            // Sürücü-göreli (C:foo): araç reddeder; kapı tarafında sınıflandırılamaz
            // sayılır (dışarıda muamelesi görür, fail-closed yönde sorulur).
            info.drive = (path_utf8[0] >= 'a' && path_utf8[0] <= 'z')
                             ? static_cast<char>(path_utf8[0] - 'a' + 'A')
                             : path_utf8[0];
            info.comps = normalize_path_components(std::vector<std::string>(),
                                                   split_path_components(path_utf8.substr(2)));
        }
        return info;
    }
    if (is_path_sep_at(path_utf8, 0)) {
        // Kök-göreli (tek '\'): fs katmanı cwd sürücüsünün köküne çözer.
        if (cwd_valid) {
            info.valid = true;
            info.drive = cwd_drive;
            info.comps = normalize_path_components(
                std::vector<std::string>(), split_path_components(path_utf8.substr(1)));
        } else {
            info.comps = normalize_path_components(std::vector<std::string>(),
                                                   split_path_components(path_utf8.substr(1)));
        }
        return info;
    }
    // Göreli: cwd bileşenlerinin üzerine daraltılır.
    if (cwd_valid) {
        info.valid = true;
        info.drive = cwd_drive;
        info.comps = normalize_path_components(cwd_comps, split_path_components(path_utf8));
    } else {
        info.comps = normalize_path_components(std::vector<std::string>(),
                                               split_path_components(path_utf8));
    }
    return info;
}

bool path_inside_components(const std::vector<std::string> &target,
                            const std::vector<std::string> &prefix) {
    if (target.size() < prefix.size())
        return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (target[i] != prefix[i])
            return false;
    }
    return true;
}

// Hassas temel ad: görevdeki genel desenler + mevcut attach listesi. Attach'in
// "her nokta dosyası" kuralı daraltılır (yalnız .env* ve uzantı temelli hassas
// adlar kapıya girer; "." / ".gitignore" gibi genel okumalar sorusuz kalır).
bool read_basename_sensitive(const std::string &low) {
    if (low.empty())
        return false;
    const bool starts_env = low.rfind(".env", 0) == 0;
    if (starts_env || low.rfind("id_rsa", 0) == 0 || low.rfind("id_ed25519", 0) == 0 ||
        low.rfind("credentials", 0) == 0 || low.rfind("secrets", 0) == 0)
        return true;
    if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".pem") == 0)
        return true;
    if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".key") == 0)
        return true;
    if (file_name_sensitive(low)) {
        if (low[0] == '.' && !starts_env) {
            const std::string ext = name_extension_lower(low);
            return ext == "pem" || ext == "key" || ext == "pfx" || ext == "p12" ||
                   ext == "kdbx" || ext == "env";
        }
        return true;
    }
    return false;
}

// Rasat evi altı hassaslığı: <ev>\config.yaml ve <ev>\sessions\** (.env/ca.pem
// genel desenlerle zaten kapsanır). Ev bilinmiyorsa bu kural uygulanmaz;
// genel desenler ve cwd-dışı kuralı yine devrededir.
bool read_home_sensitive(const ReadPathInfo &target, const std::string &home_utf8) {
    if (!target.valid || home_utf8.empty())
        return false;
    char home_drive = 0;
    std::vector<std::string> home_comps;
    if (!parse_absolute_drive_path(home_utf8, home_drive, home_comps))
        return false;
    if (target.drive != home_drive || !path_inside_components(target.comps, home_comps))
        return false;
    if (target.comps.size() <= home_comps.size())
        return false;
    const std::string &first = target.comps[home_comps.size()];
    if (first == "sessions")
        return true;
    return target.comps.size() == home_comps.size() + 1 && target.comps.back() == "config.yaml";
}

std::string read_session_key(const ReadPathInfo &target, const std::string &given_path) {
    std::string key = "read:";
    if (!target.empty()) {
        key += (target.drive != 0 ? std::string(1, target.drive) : std::string("?"));
        for (size_t i = 0; i < target.comps.size(); ++i) {
            key += "\\";
            key += target.comps[i];
        }
        return key;
    }
    return key + lower_ascii_copy(given_path);
}

// Mesaj nesnesinin "role" alanı (yoksa boş).
std::string message_role_of(const cJSON *o) {
    if (o == 0)
        return std::string();
    const cJSON *role = cJSON_GetObjectItemCaseSensitive(o, "role");
    if (cJSON_IsString(role) && role->valuestring != 0)
        return std::string(role->valuestring);
    return std::string();
}

// ---------------------------------------------------------- r19-K01 geçmiş sertleştirme
// cJSON yinelenen anahtarların hepsini bağlı listede tutar; cJSON_GetObjectItem ise
// yalnız İLK eşleşmeyi okur. Python/Go/Node ve API'ler son-kazanır uygular: aradaki
// fark gizli bir role:"system" enjeksiyonuna (ve dahili alan sızmasına) yol açar.
// Bu yüzden yinelenen anahtar taşıyan mesaj fail-closed reddedilir.

bool key_less(const char *a, const char *b) { return std::strcmp(a, b) < 0; }

// Nesne ağacında (iç içe nesneler dahil) yinelenen anahtar var mı?
bool object_has_duplicate_keys(const cJSON *node) {
    if (node == 0)
        return false;
    if (cJSON_IsObject(node)) {
        std::vector<const char *> keys;
        for (const cJSON *it = node->child; it != 0; it = it->next) {
            if (it->string != 0)
                keys.push_back(it->string);
        }
        if (keys.size() > 1) {
            std::vector<const char *> sorted = keys;
            std::sort(sorted.begin(), sorted.end(), key_less);
            for (size_t i = 1; i < sorted.size(); ++i) {
                if (std::strcmp(sorted[i - 1], sorted[i]) == 0)
                    return true;
            }
        }
    }
    for (const cJSON *it = node->child; it != 0; it = it->next) {
        if (object_has_duplicate_keys(it))
            return true;
    }
    return false;
}

// Tamamen geçerli UTF-8 mi? (geçersiz bayt, overlong, vekil, > U+10FFFF -> false)
bool utf8_valid(const std::string &s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned cp = 0;
        const size_t n = utf8_decode(s, i, cp);
        if (n == 0)
            return false;
        i += n;
    }
    return true;
}

bool utf8_string_field_ok(const cJSON *it) {
    return cJSON_IsString(it) && it->valuestring != 0 &&
           utf8_valid(std::string(it->valuestring));
}

// Geçmişten gelen mesajı YALNIZ izinli OpenAI alanlarından yeniden kurar
// (r19-K01 savunma derinliği): dahili t/seq/timestamp/message_uid, redaction_error
// ve tanınmayan her alan düşer. Doğrulama başarısızsa out=0 ve why dolu döner.
// Sahiplik: başarıda out çağırana geçer.
bool build_clean_message(const cJSON *o, cJSON *&out, std::string &why) {
    out = 0;
    why.clear();
    const std::string role = message_role_of(o);
    if (role != "user" && role != "assistant" && role != "tool") {
        why = "rol user/assistant/tool olmalı (sistem rolü geçmişten kabul edilmez)";
        return false;
    }

    const cJSON *content = cJSON_GetObjectItemCaseSensitive(o, "content");
    if (content == 0) {
        why = "content alanı yok";
        return false;
    }
    if (!cJSON_IsString(content) && !cJSON_IsNull(content)) {
        why = "content metin ya da null olmalı";
        return false;
    }
    if (cJSON_IsString(content) && !utf8_string_field_ok(content)) {
        why = "content geçerli UTF-8 değil";
        return false;
    }
    if (role != "assistant" && cJSON_IsNull(content)) {
        why = "content bu rolde null olamaz";
        return false;
    }

    const cJSON *reasoning = cJSON_GetObjectItemCaseSensitive(o, "reasoning_content");
    if (reasoning != 0 && !utf8_string_field_ok(reasoning)) {
        why = "reasoning_content metin değil ya da geçersiz UTF-8";
        return false;
    }

    const cJSON *name = cJSON_GetObjectItemCaseSensitive(o, "name");
    if (name != 0 && !utf8_string_field_ok(name)) {
        why = "name metin değil ya da geçersiz UTF-8";
        return false;
    }

    const cJSON *tool_call_id = cJSON_GetObjectItemCaseSensitive(o, "tool_call_id");
    if (role == "tool") {
        if (!utf8_string_field_ok(tool_call_id) || tool_call_id->valuestring[0] == '\0') {
            why = "tool mesajında geçerli tool_call_id yok";
            return false;
        }
    } else if (tool_call_id != 0 && !utf8_string_field_ok(tool_call_id)) {
        why = "tool_call_id metin değil ya da geçersiz UTF-8";
        return false;
    }

    // tool_calls: yalnız assistant; her girdi id + type + function{name, arguments}
    // taşımalı (kimliksiz girdi reddedilir; eskiden sessizce atlanıyordu).
    const cJSON *tool_calls = cJSON_GetObjectItemCaseSensitive(o, "tool_calls");
    if (tool_calls != 0) {
        if (role != "assistant") {
            why = "tool_calls yalnız assistant mesajında olabilir";
            return false;
        }
        if (!cJSON_IsArray(tool_calls)) {
            why = "tool_calls dizi değil";
            return false;
        }
        // R27-U2: tek mesajda tool_call tavanı (canlı akış accumulator'ı ile aynı
        // 64). Tavan üstü el yapımı/bulalı geçmiş fail-closed reddedilir; ayrıca
        // kimlik araması set ile O(log n) (eski doğrusal tarama kuadratikti).
        if ((size_t)cJSON_GetArraySize(tool_calls) > StreamAccumulator::kMaxToolCalls) {
            why = "tool_calls sayısı üst sınırı (" +
                  std::to_string((unsigned long long)StreamAccumulator::kMaxToolCalls) +
                  ") aşıyor";
            return false;
        }
        std::set<std::string> seen_ids;
        for (const cJSON *tc = tool_calls->child; tc != 0; tc = tc->next) {
            if (!cJSON_IsObject(tc)) {
                why = "tool_calls girdisi nesne değil";
                return false;
            }
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(tc, "id");
            if (!utf8_string_field_ok(id) || id->valuestring[0] == '\0') {
                why = "tool_calls girdisinde geçerli id yok";
                return false;
            }
            const std::string cid(id->valuestring);
            if (!seen_ids.insert(cid).second) {
                why = "tool_calls kimliği kendi içinde tekrar ediyor";
                return false;
            }
            const cJSON *type = cJSON_GetObjectItemCaseSensitive(tc, "type");
            if (type != 0 && (!cJSON_IsString(type) || type->valuestring == 0 ||
                              std::string(type->valuestring) != "function")) {
                why = "tool_calls type yalnız \"function\" olabilir";
                return false;
            }
            const cJSON *fn = cJSON_GetObjectItemCaseSensitive(tc, "function");
            if (!cJSON_IsObject(fn)) {
                why = "tool_calls function nesnesi yok";
                return false;
            }
            const cJSON *fname = cJSON_GetObjectItemCaseSensitive(fn, "name");
            if (!utf8_string_field_ok(fname) || fname->valuestring[0] == '\0') {
                why = "tool_calls function.name yok";
                return false;
            }
            const cJSON *fargs = cJSON_GetObjectItemCaseSensitive(fn, "arguments");
            if (!utf8_string_field_ok(fargs)) {
                why = "tool_calls function.arguments metin değil";
                return false;
            }
        }
    }

    cJSON *m = cJSON_CreateObject();
    if (m == 0) {
        why = "bellek yetersiz";
        return false;
    }
    cJSON_AddStringToObject(m, "role", role.c_str());
    if (cJSON_IsNull(content))
        cJSON_AddNullToObject(m, "content");
    else
        cJSON_AddStringToObject(m, "content", content->valuestring);
    if (reasoning != 0)
        cJSON_AddStringToObject(m, "reasoning_content", reasoning->valuestring);
    if (name != 0)
        cJSON_AddStringToObject(m, "name", name->valuestring);
    if (tool_call_id != 0)
        cJSON_AddStringToObject(m, "tool_call_id", tool_call_id->valuestring);
    if (tool_calls != 0 && cJSON_GetArraySize(tool_calls) > 0) {
        cJSON *arr = cJSON_AddArrayToObject(m, "tool_calls");
        if (arr == 0) {
            cJSON_Delete(m);
            why = "bellek yetersiz";
            return false;
        }
        for (const cJSON *tc = tool_calls->child; tc != 0; tc = tc->next) {
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(tc, "id");
            const cJSON *fn = cJSON_GetObjectItemCaseSensitive(tc, "function");
            const cJSON *fname = cJSON_GetObjectItemCaseSensitive(fn, "name");
            const cJSON *fargs = cJSON_GetObjectItemCaseSensitive(fn, "arguments");
            cJSON *n = cJSON_CreateObject();
            if (n == 0) {
                cJSON_Delete(m);
                why = "bellek yetersiz";
                return false;
            }
            cJSON_AddStringToObject(n, "id", id->valuestring);
            cJSON_AddStringToObject(n, "type", "function");
            cJSON *nfn = cJSON_AddObjectToObject(n, "function");
            if (nfn == 0) {
                cJSON_Delete(n);
                cJSON_Delete(m);
                why = "bellek yetersiz";
                return false;
            }
            cJSON_AddStringToObject(nfn, "name", fname->valuestring);
            cJSON_AddStringToObject(nfn, "arguments", fargs->valuestring);
            cJSON_AddItemToArray(arr, n);
        }
    }
    out = m;
    return true;
}

} // namespace

struct AgentSession::Impl {
    Impl(const AgentConfig &c, ChatTransport t, const AgentUi &u)
        : cfg(c), transport(std::move(t)), ui(u), mode(c.mode), messages(0) {
        messages = cJSON_CreateArray();
        add_system_message();
    }

    ~Impl() {
        if (messages != 0)
            cJSON_Delete(messages);
        messages = 0;
    }

    // ---------------------------------------------------------------- gecmis

    // Gecmise ekler ve oturum kaydina (ui.on_history) bildirir. m'nin sahipligi alinir.
    bool append(cJSON *m) {
        cJSON_AddItemToArray(messages, m);
        if (ui.on_history) {
            char *txt = cJSON_PrintUnformatted(m);
            if (txt != 0) {
                const std::string line(txt);
                cJSON_free(txt);
                ui.on_history(line);
            }
        }
        return true;
    }

    // Sifir-token budama (core/prune.h). Esik altinda gecmis bayt bayt ayni kalir.
    // Disk kaydi (on_history) budanmaz; yalniz modele giden gecmis kisalir.
    void apply_prune(const PruneConfig &pc) {
        if (messages == 0)
            return;
        const PruneResult pr = prune_tool_results(messages_json(), pc);
        if (!pr.committed)
            return;
        cJSON *n = cJSON_Parse(pr.messages_json.c_str());
        if (n == 0)
            return;
        if (!cJSON_IsArray(n) || cJSON_GetArraySize(n) != cJSON_GetArraySize(messages)) {
            cJSON_Delete(n);
            return;
        }
        cJSON_Delete(messages);
        messages = n;
    }

    bool add_system_message() {
        if (messages == 0)
            return false;
        cJSON *m = cJSON_CreateObject();
        if (m == 0)
            return false;
        const std::string prompt =
            cfg.system_prompt.empty() ? default_system_prompt(cfg.tool_ctx.cwd_utf8)
                                      : cfg.system_prompt;
        cJSON_AddStringToObject(m, "role", "system");
        cJSON_AddStringToObject(m, "content", prompt.c_str());
        return append(m);
    }

    bool add_user_message(const std::string &text) {
        if (messages == 0)
            return false;
        cJSON *m = cJSON_CreateObject();
        if (m == 0)
            return false;
        cJSON_AddStringToObject(m, "role", "user");
        cJSON_AddStringToObject(m, "content", text.c_str());
        return append(m);
    }

    bool add_plain_assistant(const std::string &text) {
        if (messages == 0)
            return false;
        cJSON *m = cJSON_CreateObject();
        if (m == 0)
            return false;
        cJSON_AddStringToObject(m, "role", "assistant");
        cJSON_AddStringToObject(m, "content", text.c_str());
        return append(m);
    }

    bool add_tool_message(const std::string &call_id, const std::string &content) {
        if (messages == 0)
            return false;
        cJSON *m = cJSON_CreateObject();
        if (m == 0)
            return false;
        cJSON_AddStringToObject(m, "role", "tool");
        cJSON_AddStringToObject(m, "tool_call_id", call_id.c_str());
        cJSON_AddStringToObject(m, "content", content.c_str());
        return append(m);
    }

    // Id'siz gelen saglayici cagrilarina sabit bir yedek id verilir; assistant
    // tool_calls girdisi ile tool mesaji her zaman ayni kimligi tasir.
    std::vector<CallInfo> collect_calls(const StreamAccumulator &acc) const {
        const std::vector<ToolCallAccum> raw = acc.tool_calls();
        std::vector<CallInfo> out;
        out.reserve(raw.size());
        for (size_t i = 0; i < raw.size(); ++i) {
            CallInfo c;
            if (raw[i].id.empty())
                c.id = "call_rasat_" + std::to_string(i);
            else
                c.id = raw[i].id;
            c.name = raw[i].name;
            c.arguments = raw[i].arguments.empty() ? std::string("{}") : raw[i].arguments;
            c.args_valid = !raw[i].invalid_args && !c.name.empty();
            out.push_back(c);
        }
        return out;
    }

    bool add_tool_call_message(const StreamAccumulator &acc, const std::vector<CallInfo> &calls) {
        if (messages == 0)
            return false;
        cJSON *m = cJSON_CreateObject();
        if (m == 0)
            return false;
        cJSON_AddStringToObject(m, "role", "assistant");
        if (acc.content().empty())
            cJSON_AddNullToObject(m, "content");
        else
            cJSON_AddStringToObject(m, "content", acc.content().c_str());
        // DeepSeek dusunme modu cok adimli arac kullaniminda reasoning_content'i geri ister.
        if (!acc.reasoning().empty())
            cJSON_AddStringToObject(m, "reasoning_content", acc.reasoning().c_str());

        cJSON *arr = cJSON_AddArrayToObject(m, "tool_calls");
        if (arr == 0) {
            cJSON_Delete(m);
            return false;
        }
        for (size_t i = 0; i < calls.size(); ++i) {
            cJSON *tc = cJSON_CreateObject();
            if (tc == 0) {
                cJSON_Delete(m);
                return false;
            }
            cJSON_AddStringToObject(tc, "id", calls[i].id.c_str());
            cJSON_AddStringToObject(tc, "type", "function");
            cJSON *fn = cJSON_AddObjectToObject(tc, "function");
            if (fn != 0) {
                cJSON_AddStringToObject(fn, "name", calls[i].name.c_str());
                cJSON_AddStringToObject(fn, "arguments", calls[i].arguments.c_str());
            }
            cJSON_AddItemToArray(arr, tc);
        }
        return append(m);
    }

    // ---------------------------------------------------------------- istek

    std::string build_request() {
        if (messages == 0)
            return std::string();
        cJSON *root = cJSON_CreateObject();
        if (root == 0)
            return std::string();
        cJSON_AddStringToObject(root, "model", cfg.model.c_str());

        // v0.1: dusunme seviyesi. "" ise HICBIR alan eklenmez (bugunku istek
        // birebir korunur); dolu ise modele uygun alan(lar) reasoning.cpp yazar.
        reasoning_request_fields(cfg.model, cfg.reasoning_effort, root);

        cJSON *msgs = cJSON_Duplicate(messages, 1);
        if (msgs == 0) {
            cJSON_Delete(root);
            return std::string();
        }
        cJSON_AddItemToObject(root, "messages", msgs);

        const std::string tools = tools_json_array();
        if (!tools.empty()) {
            cJSON *arr = cJSON_Parse(tools.c_str());
            if (arr != 0 && cJSON_IsArray(arr))
                cJSON_AddItemToObject(root, "tools", arr);
            else if (arr != 0)
                cJSON_Delete(arr);
        }
        cJSON_AddStringToObject(root, "tool_choice", "auto");
        cJSON_AddBoolToObject(root, "stream", 1);
        cJSON *so = cJSON_AddObjectToObject(root, "stream_options");
        if (so != 0)
            cJSON_AddBoolToObject(so, "include_usage", 1);

        return json_print_and_free(root);
    }

    // ---------------------------------------------------------------- onay kapisi

    bool session_approved(const std::string &key) const {
        for (size_t i = 0; i < session_keys.size(); ++i) {
            if (session_keys[i] == key)
                return true;
        }
        return false;
    }

    void remember_session(const std::string &key) {
        if (key.empty() || session_approved(key))
            return;
        if (session_keys.size() >= kMaxSessionApprovals)
            return;
        session_keys.push_back(key);
    }

    // terminal anahtari: HER ZAMAN komutun birebir metni (proje karari 2026-12-06).
    // Kural kimligi (ornegin genel "guvenli listede degil" S12) anahtar olsaydi tek bir
    // "oturum boyunca" cevabi o oturumdaki tum liste disi komutlari onaysiz acardi.
    static std::string terminal_key(const ApprovalResult &ar, const std::string &command) {
        (void)ar;
        return "cmd:" + command;
    }

    // Onay sorusu ortak yolu (R27-U8 fail-closed): oturum anahtarı daha önce
    // onaylanmışsa sorulmadan geç; geri çağrı yoksa reddet; yalnız Yes/Session
    // çalıştırır, No ve bilinmeyen her değer reddeder.
    bool ask_gate(const std::string &name, const std::string &summary, const std::string &reason,
                  const std::string &session_key, std::string &skip_result) {
        if (!session_key.empty() && session_approved(session_key))
            return true;
        if (!ui.ask_approval) {
            skip_result = error_result("denied by user");
            return false;
        }
        const ApprovalAnswer ans = ui.ask_approval(name, summary, reason);
        switch (ans) {
        case ApprovalAnswer::Yes:
            return true;
        case ApprovalAnswer::Session:
            remember_session(session_key);
            return true;
        case ApprovalAnswer::No:
        default:
            skip_result = error_result("denied by user");
            return false;
        }
    }

    // Arac kapisindan gecirir. true: calistir; false: calistirma, skip_result dolu.
    // Karar nedenleri brief 4'te sabittir.
    bool gate(const std::string &name, const std::string &args_json, const ApprovalResult &ar,
              const std::string &command, std::string &skip_result) {
        const bool is_terminal = name == "terminal";
        const bool is_write = name == "write_file";
        const bool is_memory = name == "memory";

        if (is_terminal) {
            const Verdict v = apply_mode(ar, mode);
            if (v == Verdict::Block) {
                if (ui.on_notice)
                    ui.on_notice(std::string(L("blocked: ", "engellendi: ")) + ar.reason);
                skip_result = error_result("blocked by policy: " + ar.reason);
                return false;
            }
            if (v == Verdict::Ask)
                return ask_gate(name, command, ar.reason, terminal_key(ar, command), skip_result);
            return true;
        }

        if (is_write) {
            if (mode == ApprovalMode::Yolo)
                return true;
            // R27-U8: argümanda path/content okunamıyorsa kapı fail-closed reddeder;
            // sormadan çalıştırmak (eski davranış) sözleşme gereği yok.
            std::string path;
            std::string content;
            if (!args_string(args_json, "path", path) ||
                !args_string(args_json, "content", content)) {
                skip_result = error_result(std::string(L(
                    "invalid write arguments (path/content strings required)",
                    "geçersiz yazma argümanı (path/content string gerekli)")));
                return false;
            }
            // r27-O1: "oturum boyunca" yalniz AYNI yola gecerlidir; tek bir cevap
            // oturumdaki tum dosya yazmalarini (.env, config.yaml ...) acmaz.
            const std::string wkey = "write:" + path;
            const std::string summary =
                path + " (" + std::to_string((unsigned long long)content.size()) + " bayt)";
            return ask_gate(name, summary, "dosya yazma", wkey, skip_result);
        }

        if (is_memory) {
            // Kalici hafiza gelecekteki her oturumun sistem istemine girer: Normal
            // modda kullanici tam metni gorur ve onaylar (Hermes onaysiz yazar; Rasat
            // bilincli olarak daha siki). Tam metin onay oncesi transcript'e gider.
            if (mode == ApprovalMode::Yolo)
                return true;
            std::string parse_err;
            const std::string summary = memory_summary(args_json, parse_err);
            if (summary.empty()) {
                skip_result = error_result(
                    parse_err.empty() ? std::string("gecersiz hafiza argumani") : parse_err);
                return false;
            }
            // r27-O1: oturum onayi yalniz birebir ayni hafiza islemine gecerlidir.
            const std::string mkey = "mem:" + summary;
            return ask_gate(name, summary, "kalıcı hafızaya yazma", mkey, skip_result);
        }

        if (name == "read_file" || name == "list_dir") {
            // R27-O3: terminalde onay isteyen hassas/cwd-disi okuma, read_file ile
            // onaysiz gecemez. YOLO bugunku davranisini korur; Normal ve bilinmeyen
            // her mod (Plan benzeri degerler dahil) kapidan gecer. Oturum onayi
            // yol bazlidir (write ile ayni daraltma; bkz. ask_gate anahtari).
            if (mode == ApprovalMode::Yolo)
                return true;
            std::string rpath;
            if (!args_string(args_json, "path", rpath) || rpath.empty()) {
                skip_result = error_result(std::string(L("invalid read path argument",
                                                         "geçersiz okuma yolu argümanı")));
                return false;
            }
            const ReadPathInfo target = resolve_read_target(cfg.tool_ctx.cwd_utf8, rpath);
            bool inside_cwd = false;
            if (target.valid) {
                char cwd_drive = 0;
                std::vector<std::string> cwd_comps;
                if (parse_absolute_drive_path(cfg.tool_ctx.cwd_utf8, cwd_drive, cwd_comps) &&
                    target.drive == cwd_drive)
                    inside_cwd = path_inside_components(target.comps, cwd_comps);
            }
            const bool sensitive = target.network || !target.valid || !inside_cwd ||
                                   read_basename_sensitive(target.basename()) ||
                                   read_home_sensitive(target, memory_tool_get_home());
            if (!sensitive)
                return true;
            const std::string reason = std::string(
                L("sensitive file read / outside working folder",
                  "hassas dosya okuma / çalışma klasörü dışı"));
            return ask_gate(name, rpath, reason, read_session_key(target, rpath), skip_result);
        }

        // skills_list / skill_view: her modda Allow.
        return true;
    }

    std::string execute_call(const CallInfo &call) {
        const ToolSpec *spec = find_tool(call.name);
        if (spec == 0)
            return error_result("bilinmeyen araç: " + call.name);
        if (!call.args_valid)
            return error_result("geçersiz araç argümanı (JSON nesnesi değil)");

        ApprovalResult ar;
        std::string command;
        if (call.name == "terminal" && args_string(call.arguments, "command", command))
            ar = classify_command(command, cfg.tool_ctx.cwd_utf8);
        else if (call.name == "terminal")
            return error_result("\"command\" alanı (string) gerekli");

        std::string skip_result;
        if (!gate(call.name, call.arguments, ar, command, skip_result))
            return skip_result;

        if (ui.on_tool_start)
            ui.on_tool_start(call.name, call.arguments);
        std::string out = spec->fn != 0 ? spec->fn(call.arguments, cfg.tool_ctx)
                                        : error_result("araç işlevi tanımlı değil");
        if (ui.on_tool_end)
            ui.on_tool_end(call.name, out);
        return out;
    }

    // Arguman/ad hatasi olan turda hicbir arac calismaz; her cagri icin hata
    // tool mesaji yazilir ki model bir sonraki cagrida duzeltebilsin (brief 3.h).
    std::string call_error(const CallInfo &call) const {
        if (call.name.empty())
            return error_result("araç adı boş");
        if (!call.args_valid)
            return error_result("geçersiz araç argümanı (JSON nesnesi değil)");
        return error_result("bu turda hiçbir araç çalıştırılmadı: başka bir çağrının argümanı geçersiz");
    }

    // ---------------------------------------------------------------- tur

    TurnResult run(const std::string &user_text) {
        TurnResult result;
        // R7-K2: iptal bayragi burada SIFIRLANMAZ; cagiran tur baslamadan atomik
        // sifirlar. Aksi halde tur baslarken basilan "Durdur" sessizce silinirdi.
        if (messages == 0) {
            result.status = TurnStatus::ProtocolError;
            result.error = "bellek yetersiz: geçmiş oluşturulamadı";
            return result;
        }
        memory_tool_reset_turn(); // tur basi birlestirme hata tavani (Hermes turn_context)
        if (!add_user_message(user_text)) {
            result.status = TurnStatus::ProtocolError;
            result.error = "bellek yetersiz: kullanıcı mesajı eklenemedi";
            return result;
        }

        int iterations = 0;
        for (;;) {
            if (iterations >= cfg.max_iterations) {
                result.status = TurnStatus::MaxIterations;
                result.error = "en çok tur sayısına ulaşıldı (" +
                               std::to_string(cfg.max_iterations) + ")";
                return result;
            }
            if (cancelled(cfg.tool_ctx.cancel_flag)) {
                result.status = TurnStatus::Cancelled;
                result.error = "kullanıcı iptal etti";
                return result;
            }

            StreamAccumulator acc;
            acc.set_on_text(ui.on_text);

            if (cfg.prune_enabled)
                apply_prune(PruneConfig());
            std::string request = build_request();
            if (request.empty()) {
                result.status = TurnStatus::ProtocolError;
                result.error = "istek oluşturulamadı (bellek yetersiz)";
                return result;
            }

            volatile long *const cancel_flag = cfg.tool_ctx.cancel_flag;
            bool got_bytes = false;
            const BodySink sink = [&acc, &got_bytes, cancel_flag](const char *data,
                                                                  size_t len) -> bool {
                if (len > 0)
                    got_bytes = true;
                acc.feed(data, len);
                return !cancelled(cancel_flag);
            };

            // v0.0.4 retry (core/retry.h): yalniz govde akisi baslamadan once, en cok 3
            // fiziksel deneme. sleep_ms bos ise retry yok (ilk hata aynen doner).
            TransportResult tr;
            int attempt = 0;
            bool pruned_for_413 = false;
            for (;;) {
                ++attempt;
                if (transport) {
                    tr = transport(request, sink, cancel_flag);
                } else {
                    tr = TransportResult();
                    tr.ok = false;
                    tr.error = "taşıma tanımlı değil";
                    break;
                }
                if (tr.ok || tr.cancelled || cancelled(cancel_flag) || !cfg.sleep_ms || got_bytes)
                    break;
                RetryPolicy pol;
                pol.stream_started = got_bytes;
                pol.pruned_for_413 = pruned_for_413;
                const RetryDecision d =
                    decide_retry(tr.status, tr.retry_after, attempt, tr.retryable,
                                 (unsigned)(iterations * 131 + attempt), pol);
                if (!d.retry)
                    break;
                if (d.prune_then_retry) {
                    if (pruned_for_413)
                        break;
                    pruned_for_413 = true;
                    PruneConfig pc;
                    pc.min_gain_chars = 0;
                    apply_prune(pc);
                    const std::string again = build_request();
                    if (again.empty() || again == request)
                        break;
                    request = again;
                }
                if (ui.on_notice) {
                    std::string why = tr.status != 0 ? "HTTP " + std::to_string(tr.status)
                                                     : std::string(L("connection error", "bağlantı hatası"));
                    // 0 ms beklemede "0 sn sonra" denmez; toplam deneme sayisi
                    // politikanin max_attempts'indan gelir.
                    const std::string when =
                        d.wait_ms > 0
                            ? std::to_string((d.wait_ms + 999) / 1000) +
                                L(" s later, retrying", " sn sonra yeniden denenecek")
                            : std::string(L("retrying immediately", "hemen yeniden denenecek"));
                    ui.on_notice(why + "; " + when + L(" (attempt ", " (deneme ") +
                                 std::to_string(attempt + 1) + "/" +
                                 std::to_string(attempt + 1 > pol.max_attempts
                                                    ? attempt + 1
                                                    : pol.max_attempts) +
                                 ")");
                }
                long long left = d.wait_ms;
                while (left > 0 && !cancelled(cancel_flag)) {
                    const unsigned slice = left > 250 ? 250u : (unsigned)left;
                    cfg.sleep_ms(slice);
                    left -= slice;
                }
                if (cancelled(cancel_flag))
                    break;
            }
            acc.end();
            ++iterations;
            result.iterations = iterations;

            if (acc.usage().present) {
                result.usage.present = true;
                result.usage.prompt_tokens += acc.usage().prompt_tokens;
                result.usage.completion_tokens += acc.usage().completion_tokens;
                result.usage.total_tokens += acc.usage().total_tokens;
            }

            // c) iptal: o ana kadarki metin gecmise duz asistan mesaji olarak girer.
            if (tr.cancelled || cancelled(cancel_flag)) {
                if (!acc.content().empty() && !add_plain_assistant(acc.content())) {
                    result.status = TurnStatus::ProtocolError;
                    result.error = "bellek yetersiz: asistan mesajı eklenemedi";
                    return result;
                }
                result.status = TurnStatus::Cancelled;
                result.error = "kullanıcı iptal etti";
                return result;
            }

            // d) tasima hatasi: gecmise asistan mesaji eklenmez.
            if (!tr.ok) {
                std::string detail = tr.error;
                if (detail.empty()) {
                    if (tr.status != 0)
                        detail = "ağ hatası (HTTP " + std::to_string(tr.status) + ")";
                    else
                        detail = "ağ hatası";
                }
                if (!tr.error_body.empty()) {
                    const std::string brief = brief_error(tr.error_body, kMaxErrorBodySummary);
                    if (!brief.empty()) {
                        detail += ". ";
                        detail += brief;
                    }
                }
                result.status = TurnStatus::NetworkError;
                result.error = detail;
                return result;
            }

            // e) protokol hatasi: yalniz arguman/ad kaynakli red kurtarilabilir.
            if (acc.rejected() || !acc.complete() || !acc.error().empty()) {
                if (recoverable_tool_rejection(acc)) {
                    const std::vector<CallInfo> calls = collect_calls(acc);
                    if (!add_tool_call_message(acc, calls)) {
                        result.status = TurnStatus::ProtocolError;
                        result.error = "bellek yetersiz: asistan mesajı eklenemedi";
                        return result;
                    }
                    for (size_t i = 0; i < calls.size(); ++i) {
                        if (!add_tool_message(calls[i].id, call_error(calls[i]))) {
                            result.status = TurnStatus::ProtocolError;
                            result.error = "bellek yetersiz: araç mesajı eklenemedi";
                            return result;
                        }
                    }
                    continue;
                }
                result.status = TurnStatus::ProtocolError;
                result.error = protocol_error_text(acc);
                if (!acc.content().empty())
                    add_plain_assistant(acc.content());
                return result;
            }

            // f) metinle biten tur.
            if (!acc.has_tool_calls()) {
                if (!add_plain_assistant(acc.content())) {
                    result.status = TurnStatus::ProtocolError;
                    result.error = "bellek yetersiz: asistan mesajı eklenemedi";
                    return result;
                }
                if (!acc.reasoning().empty() && ui.on_reasoning)
                    ui.on_reasoning(acc.reasoning());
                result.status = TurnStatus::Done;
                return result;
            }

            // g) arac turu: assistant mesaji TUM cagrilari sirayla tasir.
            const std::vector<CallInfo> calls = collect_calls(acc);
            if (!add_tool_call_message(acc, calls)) {
                result.status = TurnStatus::ProtocolError;
                result.error = "bellek yetersiz: asistan mesajı eklenemedi";
                return result;
            }

            const std::vector<ToolCallAccum> execs = acc.executable_tool_calls();
            if (execs.empty()) {
                // h) hicbiri calistirilmaz; her cagri icin hata tool mesaji.
                for (size_t i = 0; i < calls.size(); ++i) {
                    if (!add_tool_message(calls[i].id, call_error(calls[i]))) {
                        result.status = TurnStatus::ProtocolError;
                        result.error = "bellek yetersiz: araç mesajı eklenemedi";
                        return result;
                    }
                }
                continue;
            }

            // i) cagrilar sirayla; her cagridan once iptal denetimi.
            for (size_t i = 0; i < calls.size(); ++i) {
                if (cancelled(cancel_flag)) {
                    for (size_t k = i; k < calls.size(); ++k) {
                        if (!add_tool_message(calls[k].id, error_result("cancelled by user"))) {
                            result.status = TurnStatus::ProtocolError;
                            result.error = "bellek yetersiz: araç mesajı eklenemedi";
                            return result;
                        }
                    }
                    result.status = TurnStatus::Cancelled;
                    result.error = "kullanıcı iptal etti";
                    return result;
                }
                const std::string out = execute_call(calls[i]);
                if (!add_tool_message(calls[i].id, out)) {
                    result.status = TurnStatus::ProtocolError;
                    result.error = "bellek yetersiz: araç mesajı eklenemedi";
                    return result;
                }
            }
            // Dongu surer: sonucu modele gonder.
        }
    }

    void clear() {
        if (messages != 0)
            cJSON_Delete(messages);
        messages = cJSON_CreateArray();
        add_system_message();
        session_keys.clear();
    }

    // v0.1: arşivden gelen geçmiş. Sistem istemi (messages[0]) korunur.
    // r19-K01/U01: her mesaj yinelenen anahtar (iç içe dahil), geçersiz UTF-8 ve
    // izin dışı alan taramasından geçer; mesaj YALNIZ izinli alanlardan temiz
    // yeniden kurulur. Yetim tool mesajı / kimliksiz tool_calls fail-closed
    // reddedilir. Sonda cevapsız tool_calls varsa o asistan mesajı ve sonrası
    // kırpılır (OpenAI/DeepSeek sözleşmesi; prune'ın "tool_call_id eşleşmesi
    // bozulmaz" kuralı). Başarıda oturum onayları sıfırlanır, diske yazılmaz.
    // Gezinme O(N): bağlı liste işaretçileri kullanılır (cJSON_GetArrayItem O(i)).
    bool restore_history(const std::vector<std::string> &api_messages, std::string &error) {
        error.clear();
        if (messages == 0) {
            error = "geçmiş oluşturulamadı (bellek yetersiz)";
            return false;
        }
        std::vector<cJSON *> clean;
        clean.reserve(api_messages.size());
        for (size_t i = 0; i < api_messages.size(); ++i) {
            const std::string &m = api_messages[i];
            const std::string where = " #" + std::to_string((long long)(i + 1));
            if (m.empty() || m.find('\0') != std::string::npos || json_has_nul_escape(m)) {
                error = "geçersiz mesaj" + where + ": boş, NUL ya da NUL kaçışı içeriyor";
                for (size_t k = 0; k < clean.size(); ++k)
                    cJSON_Delete(clean[k]);
                return false;
            }
            const char *end = 0;
            cJSON *o = cJSON_ParseWithLengthOpts(m.c_str(), m.size() + 1, &end, 1);
            if (o == 0 || !cJSON_IsObject(o)) {
                if (o != 0)
                    cJSON_Delete(o);
                error = "geçersiz mesaj" + where + ": JSON nesnesi değil";
                for (size_t k = 0; k < clean.size(); ++k)
                    cJSON_Delete(clean[k]);
                return false;
            }
            if (object_has_duplicate_keys(o)) {
                cJSON_Delete(o);
                error = "geçersiz mesaj" + where + ": yinelenen JSON anahtarı (reddedildi)";
                for (size_t k = 0; k < clean.size(); ++k)
                    cJSON_Delete(clean[k]);
                return false;
            }
            cJSON *built = 0;
            std::string why;
            const bool ok = build_clean_message(o, built, why);
            cJSON_Delete(o);
            if (!ok) {
                error = "geçersiz mesaj" + where + ": " + why;
                for (size_t k = 0; k < clean.size(); ++k)
                    cJSON_Delete(clean[k]);
                return false;
            }
            clean.push_back(built);
        }

        // Araç çağrısı eşleştirmesi tek geçişte: `pending` açık kimlikler, `call_start`
        // onları açan assistant mesajının indeksi. Yetim/eşleşmeyen tool mesajı
        // reddedilir; açık kimlik kapanmadan yeni mesaj gelirse o assistant ve sonrası
        // kırpılır (yarım tur).
        size_t keep = clean.size();
        // R27-U2: pending set ile O(log n) bulanır/silinir (doğrusal tarama +
        // vektör erase kuadratikti). Kimlikler tek mesajda zaten benzersiz
        // (build_clean_message seen_ids), set semantiği birebir korunur.
        std::set<std::string> pending;
        size_t call_start = 0;
        for (size_t i = 0; i < clean.size(); ++i) {
            const std::string r = message_role_of(clean[i]);
            if (r == "tool") {
                const cJSON *cid = cJSON_GetObjectItemCaseSensitive(clean[i], "tool_call_id");
                const std::string id = (cJSON_IsString(cid) && cid->valuestring != 0)
                                           ? std::string(cid->valuestring)
                                           : std::string();
                const std::set<std::string>::iterator hit = pending.find(id);
                if (hit == pending.end()) {
                    error = "geçersiz mesaj #" + std::to_string((long long)(i + 1)) +
                            ": karşılığı olmayan (yetim) tool mesajı";
                    for (size_t k = 0; k < clean.size(); ++k)
                        cJSON_Delete(clean[k]);
                    return false;
                }
                pending.erase(hit);
                continue;
            }
            if (!pending.empty()) {
                keep = call_start;
                break;
            }
            if (r == "assistant") {
                const cJSON *tc = cJSON_GetObjectItemCaseSensitive(clean[i], "tool_calls");
                if (cJSON_IsArray(tc) && cJSON_GetArraySize(tc) > 0) {
                    call_start = i;
                    pending.clear();
                    for (const cJSON *it = tc->child; it != 0; it = it->next) {
                        const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
                        if (cJSON_IsString(id) && id->valuestring != 0)
                            pending.insert(std::string(id->valuestring));
                    }
                }
            }
        }
        if (keep > clean.size())
            keep = clean.size();
        if (!pending.empty())
            keep = call_start;

        const cJSON *sys = (messages->child != 0) ? messages->child : 0;
        if (message_role_of(sys) != "system") {
            error = "sistem istemi bulunamadı";
            for (size_t k = 0; k < clean.size(); ++k)
                cJSON_Delete(clean[k]);
            return false;
        }
        cJSON *sysdup = cJSON_Duplicate(sys, 1);
        if (sysdup == 0) {
            error = "bellek yetersiz: sistem istemi kopyalanamadı";
            for (size_t k = 0; k < clean.size(); ++k)
                cJSON_Delete(clean[k]);
            return false;
        }
        cJSON *next = cJSON_CreateArray();
        if (next == 0) {
            cJSON_Delete(sysdup);
            error = "bellek yetersiz: geçmiş oluşturulamadı";
            for (size_t k = 0; k < clean.size(); ++k)
                cJSON_Delete(clean[k]);
            return false;
        }
        cJSON_AddItemToArray(next, sysdup);
        for (size_t i = 0; i < keep; ++i)
            cJSON_AddItemToArray(next, clean[i]);
        for (size_t i = keep; i < clean.size(); ++i)
            cJSON_Delete(clean[i]);
        cJSON_Delete(messages);
        messages = next;
        // r19-U01: yeniden kullanılan AgentSession'da eski oturumun "bu oturumda
        // onaylandı" izinleri yeni geçmişe sızmasın.
        session_keys.clear();
        return true;
    }

    size_t message_count() const {
        if (messages == 0)
            return 0;
        return (size_t)cJSON_GetArraySize(messages);
    }

    std::string messages_json() const {
        if (messages == 0)
            return std::string("[]");
        cJSON *dup = cJSON_Duplicate(messages, 1);
        if (dup == 0)
            return std::string("[]");
        return json_print_and_free(dup);
    }

    AgentConfig cfg;
    ChatTransport transport;
    AgentUi ui;
    ApprovalMode mode;
    cJSON *messages;
    std::vector<std::string> session_keys;
};

AgentSession::AgentSession(const AgentConfig &cfg, ChatTransport transport, const AgentUi &ui)
    : impl_(new Impl(cfg, std::move(transport), ui)) {}

AgentSession::~AgentSession() {}

TurnResult AgentSession::run_turn(const std::string &user_text_utf8) {
    TurnResult result;
    if (!impl_) {
        result.status = TurnStatus::ProtocolError;
        result.error = "oturum oluşturulamadı";
        return result;
    }
    try {
        return impl_->run(user_text_utf8);
    } catch (const std::bad_alloc &) {
        result.status = TurnStatus::ProtocolError;
        result.error = "bellek yetersiz";
        return result;
    } catch (...) {
        result.status = TurnStatus::ProtocolError;
        result.error = "beklenmeyen iç hata";
        return result;
    }
}

void AgentSession::clear() {
    if (impl_)
        impl_->clear();
}

bool AgentSession::restore_history(const std::vector<std::string> &api_messages,
                                   std::string &error) {
    error.clear();
    bool ok = false;
    if (!impl_) {
        error = "oturum oluşturulamadı";
    } else {
        try {
            ok = impl_->restore_history(api_messages, error);
        } catch (const std::bad_alloc &) {
            error = "bellek yetersiz";
            ok = false;
        } catch (...) {
            error = "beklenmeyen iç hata";
            ok = false;
        }
    }
    // r19-O03: sürdürme yazıcısı (on_history) ancak bu bildirimden sonra açılır.
    if (impl_ && impl_->ui.on_restore_done) {
        try {
            impl_->ui.on_restore_done(ok);
        } catch (...) {
            // arayüz geri çağrısı oturum durumunu bozmaz
        }
    }
    return ok;
}

void AgentSession::set_mode(ApprovalMode m) {
    if (impl_)
        impl_->mode = m;
}

void AgentSession::set_model(const std::string &model) {
    if (impl_)
        impl_->cfg.model = model;
}

void AgentSession::set_reasoning_effort(const std::string &effort) {
    if (impl_)
        impl_->cfg.reasoning_effort = effort;
}

std::string AgentSession::reasoning_effort() const {
    return impl_ ? impl_->cfg.reasoning_effort : std::string();
}

ApprovalMode AgentSession::mode() const { return impl_ ? impl_->mode : ApprovalMode::Normal; }

size_t AgentSession::message_count() const { return impl_ ? impl_->message_count() : 0; }

std::string AgentSession::messages_json() const {
    return impl_ ? impl_->messages_json() : std::string("[]");
}

} // namespace rasat
