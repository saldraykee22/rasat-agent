#include "prune.h"

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "cJSON.h"
#include "core/json_guard.h"

namespace rasat {
namespace {

const char kDedupStub[] = "[Duplicate tool output - same content as a more recent call]";

bool role_is(const cJSON *m, const char *role) {
    if (m == 0)
        return false;
    const cJSON *r = cJSON_GetObjectItemCaseSensitive(m, "role");
    return cJSON_IsString(r) && r->valuestring != 0 && std::strcmp(r->valuestring, role) == 0;
}

std::string string_field(const cJSON *m, const char *key) {
    if (m == 0)
        return std::string();
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(m, key);
    if (!cJSON_IsString(v) || v->valuestring == 0)
        return std::string();
    return std::string(v->valuestring);
}

// UTF-8 kod noktasi sayisi. Gecersiz/yarim diziler tek karakter sayilir; boylece
// bozuk gecmis yuzunden sayim sasmaz ve dongu her zaman ilerler.
long long utf8_char_count(const std::string &s) {
    long long n = 0;
    size_t i = 0;
    const size_t size = s.size();
    while (i < size) {
        const unsigned char c = (unsigned char)s[i];
        size_t len = 0;
        if (c < 0x80)
            len = 1;
        else if (c >= 0xC2 && c <= 0xDF)
            len = 2;
        else if (c >= 0xE0 && c <= 0xEF)
            len = 3;
        else if (c >= 0xF0 && c <= 0xF4)
            len = 4;
        if (len == 0 || i + len > size) {
            ++n;
            ++i;
            continue;
        }
        bool ok = true;
        for (size_t k = 1; k < len; ++k) {
            if (((unsigned char)s[i + k] & 0xC0) != 0x80) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            ++n;
            ++i;
            continue;
        }
        i += len;
        ++n;
    }
    return n;
}

bool set_content(cJSON *msg, const std::string &text) {
    cJSON *item = cJSON_CreateString(text.c_str());
    if (item == 0)
        return false;
    if (!cJSON_ReplaceItemInObjectCaseSensitive(msg, "content", item)) {
        cJSON_Delete(item);
        return false;
    }
    return true;
}

// assistant tool_calls: id -> function.name. Ayni id iki kez gorulurse ilk kayit
// kalir (deterministik).
void collect_tool_names(const cJSON *arr, std::map<std::string, std::string> &out) {
    const int n = cJSON_GetArraySize(arr);
    for (int i = 0; i < n; ++i) {
        const cJSON *m = cJSON_GetArrayItem(arr, i);
        if (!role_is(m, "assistant"))
            continue;
        const cJSON *calls = cJSON_GetObjectItemCaseSensitive(m, "tool_calls");
        if (!cJSON_IsArray(calls))
            continue;
        const int cn = cJSON_GetArraySize(calls);
        for (int k = 0; k < cn; ++k) {
            const cJSON *tc = cJSON_GetArrayItem(calls, k);
            const std::string id = string_field(tc, "id");
            if (id.empty())
                continue;
            const cJSON *fn = cJSON_GetObjectItemCaseSensitive(tc, "function");
            const std::string name = string_field(fn, "name");
            if (name.empty())
                continue;
            if (out.find(id) == out.end())
                out[id] = name;
        }
    }
}

PruneResult noop(const std::string &input, const char *error) {
    PruneResult r;
    r.messages_json = input;
    r.error = error == 0 ? std::string() : std::string(error);
    return r;
}

} // namespace

PruneResult prune_tool_results(const std::string &messages_json, const PruneConfig &cfg) {
    if (messages_json.find('\0') != std::string::npos)
        return noop(messages_json, "girdi NUL bayt iceriyor");
    // "\u0000" gibi NUL ureten kacislar: cJSON degeri icinde NUL bayti birakir,
    // cikti serilestirmesi icerigi sessizce kirpar (veri kaybi). Ayni kapilar
    // stream_accum'da da kullanilir; burada da fail-closed reddedilir.
    if (json_has_nul_escape(messages_json))
        return noop(messages_json, "girdi NUL ureten kacis iceriyor");
    cJSON *parsed = cJSON_Parse(messages_json.c_str());
    if (parsed == 0)
        return noop(messages_json, "girdi gecerli JSON degil");
    if (!cJSON_IsArray(parsed)) {
        cJSON_Delete(parsed);
        return noop(messages_json, "girdi JSON dizi degil");
    }

    cJSON *dup = cJSON_Duplicate(parsed, 1);
    cJSON_Delete(parsed);
    if (dup == 0)
        return noop(messages_json, "bellek yetersiz");

    const int n = cJSON_GetArraySize(dup);
    if (n <= 0) {
        cJSON_Delete(dup);
        return noop(messages_json, 0);
    }

    // Korumali bolge: son K mesaj ile calisan turun basi (son user mesaji) birlesimi.
    long long boundary = (long long)n - (long long)cfg.protect_last_n;
    if (boundary < 0)
        boundary = 0;
    if (boundary > n)
        boundary = n;
    int turn_start = n;
    for (int i = n - 1; i >= 0; --i) {
        if (role_is(cJSON_GetArrayItem(dup, i), "user")) {
            turn_start = i;
            break;
        }
    }
    int protect_start = (int)(boundary < turn_start ? boundary : turn_start);
    // Paralel arac sonuclari grubunu ortadan bolme: sinir bir tool satirinda
    // baslarsa grubun basina cek.
    while (protect_start > 0 && protect_start < n &&
           role_is(cJSON_GetArrayItem(dup, protect_start), "tool"))
        --protect_start;

    std::map<std::string, std::string> names;
    collect_tool_names(dup, names);
    std::vector<char> deduped((size_t)n, 0);
    // Dedup yer tutucusunun isaret ettigi (en yeni) kopya: buyuk-sonuc gecisi
    // bu mesaji stub'lamaz, yoksa yer tutucu budanmis bir mesaji gosterirdi.
    std::vector<char> dedup_ref((size_t)n, 0);
    long long saved = 0;
    int replaced = 0;

    // 1) Birebir ayni tool sonuclari: en yenisi kalir, eskiler tek satira iner.
    //    Tarama sondan basa; korumali bolgedeki yeni kopya referans olabilir
    //    (kayipsiz), ama oradaki mesajlarin kendisi degistirilmez.
    std::map<std::string, int> seen;
    for (int i = n - 1; i >= 0; --i) {
        cJSON *m = cJSON_GetArrayItem(dup, i);
        if (!role_is(m, "tool"))
            continue;
        const std::string content = string_field(m, "content");
        // Esik karakter sayisidir (bayt degil): cok baytli Turkce icerik
        // dedup'a erken girmez.
        if (utf8_char_count(content) < (long long)cfg.dedup_min_chars)
            continue;
        if (seen.find(content) == seen.end()) {
            seen[content] = i;
            continue;
        }
        if (i >= protect_start)
            continue;
        const long long before = utf8_char_count(content);
        if (!set_content(m, std::string(kDedupStub)))
            continue;
        deduped[(size_t)i] = 1;
        dedup_ref[(size_t)seen[content]] = 1;
        ++replaced;
        saved += before - utf8_char_count(std::string(kDedupStub));
    }

    // 2) Korumali bolge disindaki buyuk tool sonuclari tek satira iner.
    for (int i = 0; i < protect_start; ++i) {
        if (deduped[(size_t)i] || dedup_ref[(size_t)i])
            continue;
        cJSON *m = cJSON_GetArrayItem(dup, i);
        if (!role_is(m, "tool"))
            continue;
        const std::string content = string_field(m, "content");
        const long long chars = utf8_char_count(content);
        if (chars <= (long long)cfg.large_tool_chars)
            continue;
        std::string name;
        const std::map<std::string, std::string>::const_iterator it =
            names.find(string_field(m, "tool_call_id"));
        if (it != names.end())
            name = it->second;
        if (name.empty())
            name = "unknown";
        const std::string stub = "[" + name + "] (" + std::to_string(chars) +
                                 " chars result, pruned)";
        if (!set_content(m, stub))
            continue;
        ++replaced;
        saved += chars - (long long)stub.size();
    }

    // 3) Kazanc esigi altinda commit yok: cikti girdinin birebir aynisi.
    if (replaced == 0 || saved < cfg.min_gain_chars) {
        cJSON_Delete(dup);
        return noop(messages_json, 0);
    }

    char *printed = cJSON_PrintUnformatted(dup);
    cJSON_Delete(dup);
    if (printed == 0)
        return noop(messages_json, "bellek yetersiz");

    PruneResult r;
    r.messages_json.assign(printed);
    cJSON_free(printed);
    r.saved_chars = saved;
    r.replaced = replaced;
    r.committed = true;
    return r;
}

} // namespace rasat
