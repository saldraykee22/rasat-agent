// Rasat Agent — Anthropic Messages kablo ceviricisi (v0.1).
//
// Ic bicim OpenAI chat.completions olarak kalir (bkz. wire.h): istek govdesi
// Messages govdesine cevrilir, hedef SSE akisi sentetik chat.completions SSE
// akisina cevrilir. Boylece agent_loop/StreamAccumulator degismez.
//
// Kaynak (salt-okuma, Hermes Agent v0.23.6, MIT):
//   agent/anthropic_message_convert.py:144-160  tools -> {name, description, input_schema}
//   agent/anthropic_message_convert.py:398-441  assistant (metin + tool_use, bos icerik yer tutucusu)
//   agent/anthropic_message_convert.py:465-480  tool -> user icinde tool_result, ardisik sonuclar TEK mesaj
//   agent/anthropic_message_convert.py:745-786  system ayri parametre
//   agent/anthropic_adapter.py:121-143          model basina zorunlu max_tokens varsayilani
#include "wire.h"

#include <string>
#include <vector>

#include "cJSON.h"
#include "json_guard.h"
#include "sse.h"

namespace rasat {
namespace {

// StreamAccumulator/SseParser ile ayni sinirlar.
const size_t kMaxEventBytes = 1024 * 1024;
const size_t kMaxToolCalls = 64;
const size_t kMaxIdBytes = 512;

// Hermes agent/anthropic_adapter.py:125-134. En uzun alt dize kazanir; bilinmeyen
// model en yuksek guncel siniri alir (ayni dosya: "future models are unlikely to
// have *less*").
struct ModelOutputLimit {
    const char *key;
    long long limit;
};

const ModelOutputLimit kOutputLimits[] = {
    {"claude-fable", 128000},     {"claude-sonnet-5", 128000}, {"claude-opus-4-8", 128000},
    {"claude-opus-4-7", 128000},  {"claude-opus-4-6", 128000}, {"claude-sonnet-4-6", 64000},
    {"claude-opus-4-5", 64000},   {"claude-sonnet-4-5", 64000}, {"claude-haiku-4-5", 64000},
    {"claude-opus-4", 32000},     {"claude-sonnet-4", 64000},  {"claude-3-7-sonnet", 128000},
    {"claude-3-5-sonnet", 8192},  {"claude-3-5-haiku", 8192},  {"claude-3-opus", 4096},
    {"claude-3-sonnet", 4096},    {"claude-3-haiku", 4096},    {"minimax", 131072},
    {"qwen3", 65536},
};
const long long kDefaultOutputLimit = 128000;

const cJSON *obj_get(const cJSON *o, const char *name) {
    if (o == 0 || !cJSON_IsObject(o))
        return 0;
    return cJSON_GetObjectItemCaseSensitive(o, name);
}

bool get_string(const cJSON *it, std::string &out) {
    if (it == 0 || !cJSON_IsString(it) || it->valuestring == 0)
        return false;
    out.assign(it->valuestring);
    return true;
}

// Negatif, kesirli veya asan degerleri reddeder (double->long long UB yok).
bool get_count(const cJSON *it, long long &out) {
    if (it == 0 || !cJSON_IsNumber(it))
        return false;
    const double d = cJSON_GetNumberValue(it);
    if (!(d >= 0.0) || d > 9.0e15)
        return false;
    const long long v = (long long)d;
    if ((double)v != d)
        return false;
    out = v;
    return true;
}

bool get_positive_int(const cJSON *it, long long &out) {
    long long v = 0;
    if (!get_count(it, v) || v < 1 || v > 1000000000LL)
        return false;
    out = v;
    return true;
}

bool get_index(const cJSON *it, int &out) {
    long long v = 0;
    if (!get_count(it, v) || v > 65535)
        return false;
    out = (int)v;
    return true;
}

bool is_blank(const std::string &s) {
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            return false;
    }
    return true;
}

std::string ascii_lower_hyphen(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c == '.')
            c = '-';
        out.push_back(c);
    }
    return out;
}

long long default_max_tokens(const std::string &model) {
    const std::string m = ascii_lower_hyphen(model);
    const size_t count = sizeof(kOutputLimits) / sizeof(kOutputLimits[0]);
    size_t best = 0;
    long long limit = kDefaultOutputLimit;
    for (size_t i = 0; i < count; ++i) {
        const std::string key(kOutputLimits[i].key);
        if (m.find(key) == std::string::npos)
            continue;
        if (key.size() > best) {
            best = key.size();
            limit = kOutputLimits[i].limit;
        }
    }
    return limit;
}

// Anthropic arac kimligi [a-zA-Z0-9_-] ister (Hermes ayni kurali uygular).
std::string sanitize_tool_id(const std::string &id) {
    std::string out;
    out.reserve(id.size());
    for (size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        out.push_back(ok ? c : '_');
    }
    if (out.empty())
        out = "tool_0";
    return out;
}

std::string json_print_free(cJSON *root) {
    if (root == 0)
        return std::string();
    char *s = cJSON_PrintUnformatted(root);
    std::string out = (s != 0) ? std::string(s) : std::string();
    if (s != 0)
        cJSON_free(s);
    cJSON_Delete(root);
    return out;
}

bool fail(std::string &error, const std::string &message) {
    error = message;
    return false;
}

bool add_text_block(cJSON *blocks, const std::string &text) {
    cJSON *block = cJSON_CreateObject();
    if (block == 0)
        return false;
    cJSON_AddStringToObject(block, "type", "text");
    cJSON_AddStringToObject(block, "text", text.c_str());
    return cJSON_AddItemToArray(blocks, block) != 0;
}

// system mesaji: metin ya da yalniz metin parcalarindan olusan dizi.
bool read_system_text(const cJSON *content, std::string &out, std::string &error) {
    if (content == 0 || cJSON_IsNull(content))
        return true;
    if (cJSON_IsString(content)) {
        out.assign(content->valuestring != 0 ? content->valuestring : "");
        return true;
    }
    if (!cJSON_IsArray(content))
        return fail(error, "system mesaji metin olmali");
    const int count = cJSON_GetArraySize(content);
    for (int i = 0; i < count; ++i) {
        const cJSON *part = cJSON_GetArrayItem(content, i);
        std::string text;
        if (cJSON_IsString(part)) {
            text.assign(part->valuestring != 0 ? part->valuestring : "");
        } else if (cJSON_IsObject(part)) {
            std::string ptype;
            get_string(obj_get(part, "type"), ptype);
            if (ptype != "text" && ptype != "input_text")
                return fail(error, "system mesaji yalniz metin icerebilir");
            if (!get_string(obj_get(part, "text"), text))
                return fail(error, "system metin parcasi gecersiz");
        } else {
            return fail(error, "system mesaji metin olmali");
        }
        if (out.empty())
            out = text;
        else
            out += "\n" + text;
    }
    return true;
}

// user/assistant icerigi: metin ya da metin parcalari. Gorsel/coklu ortam yok.
bool content_to_blocks(const cJSON *content, cJSON *blocks, std::string &error) {
    if (content == 0 || cJSON_IsNull(content))
        return true;
    if (cJSON_IsString(content)) {
        const std::string text = content->valuestring != 0 ? content->valuestring : "";
        if (is_blank(text))
            return true;
        return add_text_block(blocks, text);
    }
    if (!cJSON_IsArray(content))
        return fail(error, "mesaj icerigi metin ya da parca dizisi olmali");
    const int count = cJSON_GetArraySize(content);
    for (int i = 0; i < count; ++i) {
        const cJSON *part = cJSON_GetArrayItem(content, i);
        if (cJSON_IsString(part)) {
            const std::string text = part->valuestring != 0 ? part->valuestring : "";
            if (!is_blank(text) && !add_text_block(blocks, text))
                return fail(error, "bellek yetersiz");
            continue;
        }
        if (!cJSON_IsObject(part))
            return fail(error, "icerik parcasi nesne ya da metin olmali");
        std::string ptype;
        get_string(obj_get(part, "type"), ptype);
        if (ptype == "text" || ptype == "input_text") {
            std::string text;
            if (!get_string(obj_get(part, "text"), text))
                return fail(error, "metin parcasi gecersiz");
            if (!is_blank(text) && !add_text_block(blocks, text))
                return fail(error, "bellek yetersiz");
            continue;
        }
        if (ptype == "image_url" || ptype == "input_image" || ptype == "image" ||
            ptype == "input_audio" || ptype == "file")
            return fail(error, "gorsel/coklu ortam icerigi Anthropic kablosunda desteklenmiyor");
        return fail(error, "taninmayan icerik parcasi: " +
                               (ptype.empty() ? std::string("(tur yok)") : ptype));
    }
    return true;
}

// assistant tool_calls -> tool_use bloklari (input = arguments JSON nesnesi).
bool add_tool_use_blocks(const cJSON *tool_calls, cJSON *blocks, std::string &error) {
    if (tool_calls == 0 || cJSON_IsNull(tool_calls))
        return true;
    if (!cJSON_IsArray(tool_calls))
        return fail(error, "tool_calls dizi olmali");
    const int count = cJSON_GetArraySize(tool_calls);
    for (int i = 0; i < count; ++i) {
        const cJSON *call = cJSON_GetArrayItem(tool_calls, i);
        if (!cJSON_IsObject(call))
            return fail(error, "tool_calls elemani nesne olmali");
        std::string id;
        std::string name;
        if (!get_string(obj_get(call, "id"), id) || is_blank(id))
            return fail(error, "arac cagrisinda id yok");
        const cJSON *fn = obj_get(call, "function");
        if (!cJSON_IsObject(fn))
            return fail(error, "arac cagrisinda function yok");
        if (!get_string(obj_get(fn, "name"), name) || is_blank(name))
            return fail(error, "arac cagrisinda ad yok");

        cJSON *input = 0;
        const cJSON *args = obj_get(fn, "arguments");
        if (args == 0 || cJSON_IsNull(args)) {
            input = cJSON_CreateObject();
        } else if (!cJSON_IsString(args)) {
            return fail(error, "arac argumani metin olmali: " + name);
        } else {
            const std::string raw = args->valuestring != 0 ? args->valuestring : "";
            if (is_blank(raw)) {
                input = cJSON_CreateObject();
            } else {
                const char *end = 0;
                input = cJSON_ParseWithLengthOpts(raw.data(), raw.size() + 1, &end, 1);
                if (input == 0 || !cJSON_IsObject(input)) {
                    if (input != 0)
                        cJSON_Delete(input);
                    return fail(error, "arac argumani gecerli JSON nesnesi degil: " + name);
                }
            }
        }
        if (input == 0)
            return fail(error, "bellek yetersiz");

        cJSON *block = cJSON_CreateObject();
        if (block == 0) {
            cJSON_Delete(input);
            return fail(error, "bellek yetersiz");
        }
        const std::string safe_id = sanitize_tool_id(id);
        cJSON_AddStringToObject(block, "type", "tool_use");
        cJSON_AddStringToObject(block, "id", safe_id.c_str());
        cJSON_AddStringToObject(block, "name", name.c_str());
        cJSON_AddItemToObject(block, "input", input);
        if (!cJSON_AddItemToArray(blocks, block)) {
            cJSON_Delete(block);
            return fail(error, "bellek yetersiz");
        }
    }
    return true;
}

// tool mesaji -> user rolunde tool_result blogu (Anthropic siralama kurali).
bool make_tool_result_block(const cJSON *message, cJSON *blocks, std::string &error) {
    std::string id;
    if (!get_string(obj_get(message, "tool_call_id"), id) || is_blank(id))
        return fail(error, "tool mesajinda tool_call_id yok");
    std::string content;
    const cJSON *raw = obj_get(message, "content");
    if (raw != 0 && !cJSON_IsNull(raw)) {
        if (!cJSON_IsString(raw))
            return fail(error, "tool mesaji icerigi metin olmali");
        content.assign(raw->valuestring != 0 ? raw->valuestring : "");
    }
    if (content.empty())
        content = "(no output)"; // Hermes: agent/anthropic_message_convert.py:443-463

    cJSON *block = cJSON_CreateObject();
    if (block == 0)
        return fail(error, "bellek yetersiz");
    const std::string safe_id = sanitize_tool_id(id);
    cJSON_AddStringToObject(block, "type", "tool_result");
    cJSON_AddStringToObject(block, "tool_use_id", safe_id.c_str());
    cJSON_AddStringToObject(block, "content", content.c_str());
    if (!cJSON_AddItemToArray(blocks, block)) {
        cJSON_Delete(block);
        return fail(error, "bellek yetersiz");
    }
    return true;
}

// Ardisik ayni rol tek mesajda birlesir (Anthropic siralama kurali).
bool append_message(cJSON *messages, const char *role, cJSON *blocks) {
    if (blocks == 0)
        return false;
    const int count = cJSON_GetArraySize(messages);
    if (count > 0) {
        cJSON *last = cJSON_GetArrayItem(messages, count - 1);
        std::string last_role;
        if (get_string(obj_get(last, "role"), last_role) && last_role == role) {
            cJSON *last_content = cJSON_GetObjectItemCaseSensitive(last, "content");
            if (cJSON_IsArray(last_content)) {
                while (cJSON_GetArraySize(blocks) > 0) {
                    cJSON *item = cJSON_DetachItemFromArray(blocks, 0);
                    if (item == 0)
                        break;
                    if (!cJSON_AddItemToArray(last_content, item)) {
                        cJSON_Delete(item);
                        cJSON_Delete(blocks);
                        return false;
                    }
                }
                cJSON_Delete(blocks);
                return true;
            }
        }
    }
    cJSON *message = cJSON_CreateObject();
    if (message == 0) {
        cJSON_Delete(blocks);
        return false;
    }
    cJSON_AddStringToObject(message, "role", role);
    cJSON_AddItemToObject(message, "content", blocks);
    if (!cJSON_AddItemToArray(messages, message)) {
        cJSON_Delete(message);
        return false;
    }
    return true;
}

cJSON *empty_schema() {
    cJSON *schema = cJSON_CreateObject();
    if (schema == 0)
        return 0;
    cJSON_AddStringToObject(schema, "type", "object");
    cJSON_AddObjectToObject(schema, "properties");
    return schema;
}

bool add_tools(const cJSON *req, cJSON *out, std::string &error) {
    const cJSON *tools = obj_get(req, "tools");
    if (tools == 0 || cJSON_IsNull(tools))
        return true;
    if (!cJSON_IsArray(tools))
        return fail(error, "tools dizi olmali");
    const int count = cJSON_GetArraySize(tools);
    if (count == 0)
        return true;

    cJSON *array = cJSON_CreateArray();
    if (array == 0)
        return fail(error, "bellek yetersiz");
    std::vector<std::string> names;
    for (int i = 0; i < count; ++i) {
        const cJSON *tool = cJSON_GetArrayItem(tools, i);
        if (!cJSON_IsObject(tool)) {
            cJSON_Delete(array);
            return fail(error, "arac tanimi nesne olmali");
        }
        const cJSON *fn = obj_get(tool, "function");
        if (!cJSON_IsObject(fn)) {
            cJSON_Delete(array);
            return fail(error, "arac taniminda function yok");
        }
        std::string name;
        if (!get_string(obj_get(fn, "name"), name) || is_blank(name)) {
            cJSON_Delete(array);
            return fail(error, "arac taniminda ad yok");
        }
        for (size_t k = 0; k < names.size(); ++k) {
            if (names[k] == name) {
                cJSON_Delete(array);
                return fail(error, "tekrarlanan arac adi: " + name);
            }
        }
        names.push_back(name);
        std::string description;
        get_string(obj_get(fn, "description"), description);

        const cJSON *params = obj_get(fn, "parameters");
        cJSON *schema = 0;
        if (params == 0 || cJSON_IsNull(params)) {
            schema = empty_schema();
        } else if (!cJSON_IsObject(params)) {
            cJSON_Delete(array);
            return fail(error, "arac parametreleri nesne olmali: " + name);
        } else {
            schema = cJSON_Duplicate(params, 1);
        }
        if (schema == 0) {
            cJSON_Delete(array);
            return fail(error, "bellek yetersiz");
        }
        cJSON *out_tool = cJSON_CreateObject();
        if (out_tool == 0) {
            cJSON_Delete(schema);
            cJSON_Delete(array);
            return fail(error, "bellek yetersiz");
        }
        cJSON_AddStringToObject(out_tool, "name", name.c_str());
        cJSON_AddStringToObject(out_tool, "description", description.c_str());
        cJSON_AddItemToObject(out_tool, "input_schema", schema);
        if (!cJSON_AddItemToArray(array, out_tool)) {
            cJSON_Delete(out_tool);
            cJSON_Delete(array);
            return fail(error, "bellek yetersiz");
        }
    }
    cJSON_AddItemToObject(out, "tools", array);
    return true;
}

bool add_tool_choice(const cJSON *req, cJSON *out, std::string &error) {
    const cJSON *choice = obj_get(req, "tool_choice");
    if (choice == 0 || cJSON_IsNull(choice))
        return true;
    if (cJSON_IsString(choice)) {
        const std::string value = choice->valuestring != 0 ? choice->valuestring : "";
        cJSON *mapped = cJSON_CreateObject();
        if (mapped == 0)
            return fail(error, "bellek yetersiz");
        if (value == "auto") {
            cJSON_AddStringToObject(mapped, "type", "auto");
        } else if (value == "required" || value == "any") {
            cJSON_AddStringToObject(mapped, "type", "any");
        } else if (value == "none") {
            cJSON_AddStringToObject(mapped, "type", "none");
        } else {
            cJSON_Delete(mapped);
            return fail(error, "desteklenmeyen tool_choice: " + value);
        }
        cJSON_AddItemToObject(out, "tool_choice", mapped);
        return true;
    }
    if (cJSON_IsObject(choice)) {
        std::string type;
        get_string(obj_get(choice, "type"), type);
        if (type != "function")
            return fail(error, "tool_choice nesnesi function turu olmali");
        const cJSON *fn = obj_get(choice, "function");
        std::string name;
        if (!cJSON_IsObject(fn) || !get_string(obj_get(fn, "name"), name) || is_blank(name))
            return fail(error, "tool_choice arac adi yok");
        cJSON *mapped = cJSON_CreateObject();
        if (mapped == 0)
            return fail(error, "bellek yetersiz");
        cJSON_AddStringToObject(mapped, "type", "tool");
        cJSON_AddStringToObject(mapped, "name", name.c_str());
        cJSON_AddItemToObject(out, "tool_choice", mapped);
        return true;
    }
    return fail(error, "tool_choice bicimi taninmiyor");
}

bool build_anthropic_request(const cJSON *req, std::string &out_json, std::string &error) {
    // v0.1 KARARI — DUSUNME SEVIYESI ANTHROPIC KABLOSUNDA UYGULANMAZ (proje sozlesmesi:
    // "guvenli yapilamiyorsa yok say ve gerekcelendir").
    //  * Hermes seviyeyi thinking + output_config.effort (yeni modeller) ya da
    //    thinking.budget_tokens (eski modeller) alanlarina cevirir
    //    (agent/anthropic_adapter.py:685-711 `_thinking_kwargs`).
    //  * Thinking acilinca Anthropic, arac cagrisindan sonra gecmiste O TURUN
    //    IMZALI thinking blogunu aynen geri gonderilmesini sart kosar
    //    (agent/anthropic_message_convert.py:561-628 `_keep_valid_thinking` /
    //    `_manage_thinking_signatures`; agent/anthropic_thinking_replay.py:1-20
    //    imza 400'u icin oturumluk bastirma makinesi).
    //  * Rasat'in akisi StreamAccumulator'da yalniz metni (reasoning_content) tutar,
    //    imzayi saklamaz -> thinking acilirsa ILK ARAC CAGRISINDAN SONRA her istek
    //    400 olur.
    //  Cozum: `reasoning_effort` bu ceviricide bilinmeyen alan gibi atilir; istekte
    //  thinking/output_config alani hic uretilmez. (Ileride imzali replay eklenirse
    //  esleme buraya girer; tam tablo f-effort raporunda SEFE ONERI.)
    std::string model;
    if (!get_string(obj_get(req, "model"), model) || is_blank(model))
        return fail(error, "model alani yok");

    const cJSON *messages = obj_get(req, "messages");
    if (!cJSON_IsArray(messages) || cJSON_GetArraySize(messages) == 0)
        return fail(error, "messages dizisi yok");

    long long max_tokens = 0;
    const cJSON *mt = obj_get(req, "max_tokens");
    if (mt != 0 && !cJSON_IsNull(mt)) {
        if (!get_positive_int(mt, max_tokens))
            return fail(error, "gecersiz max_tokens");
    } else {
        max_tokens = default_max_tokens(model);
    }

    cJSON *out = cJSON_CreateObject();
    cJSON *out_messages = cJSON_CreateArray();
    if (out == 0 || out_messages == 0) {
        if (out_messages != 0)
            cJSON_Delete(out_messages);
        cJSON_Delete(out);
        return fail(error, "bellek yetersiz");
    }
    cJSON_AddStringToObject(out, "model", model.c_str());
    cJSON_AddNumberToObject(out, "max_tokens", (double)max_tokens);

    // system parametresi: tum system mesajlari tek metinde birlesir.
    std::string system;
    const int message_count = cJSON_GetArraySize(messages);
    for (int i = 0; i < message_count; ++i) {
        const cJSON *message = cJSON_GetArrayItem(messages, i);
        if (!cJSON_IsObject(message)) {
            cJSON_Delete(out_messages);
            cJSON_Delete(out);
            return fail(error, "mesaj nesne olmali");
        }
        std::string role;
        if (!get_string(obj_get(message, "role"), role)) {
            cJSON_Delete(out_messages);
            cJSON_Delete(out);
            return fail(error, "mesaj rolu yok");
        }
        if (role != "system")
            continue;
        std::string part;
        if (!read_system_text(obj_get(message, "content"), part, error)) {
            cJSON_Delete(out_messages);
            cJSON_Delete(out);
            return false;
        }
        if (part.empty())
            continue;
        if (system.empty())
            system = part;
        else
            system += "\n" + part;
    }
    if (!system.empty())
        cJSON_AddStringToObject(out, "system", system.c_str());

    for (int i = 0; i < message_count; ++i) {
        const cJSON *message = cJSON_GetArrayItem(messages, i);
        std::string role;
        get_string(obj_get(message, "role"), role);
        if (role == "system")
            continue;

        cJSON *blocks = cJSON_CreateArray();
        if (blocks == 0) {
            cJSON_Delete(out_messages);
            cJSON_Delete(out);
            return fail(error, "bellek yetersiz");
        }
        bool ok = true;
        if (role == "assistant") {
            ok = content_to_blocks(obj_get(message, "content"), blocks, error) &&
                 add_tool_use_blocks(obj_get(message, "tool_calls"), blocks, error);
            // Bos assistant mesaji (icerik yok, arac yok) yer tutucu ister.
            if (ok && cJSON_GetArraySize(blocks) == 0)
                ok = add_text_block(blocks, "(empty)");
        } else if (role == "user") {
            ok = content_to_blocks(obj_get(message, "content"), blocks, error);
            if (ok && cJSON_GetArraySize(blocks) == 0)
                ok = add_text_block(blocks, "(empty message)");
        } else if (role == "tool") {
            ok = make_tool_result_block(message, blocks, error);
        } else {
            cJSON_Delete(blocks);
            cJSON_Delete(out_messages);
            cJSON_Delete(out);
            return fail(error, "bilinmeyen mesaj rolu: " + role);
        }
        if (!ok) {
            cJSON_Delete(blocks);
            cJSON_Delete(out_messages);
            cJSON_Delete(out);
            return false;
        }
        const char *wire_role = (role == "assistant") ? "assistant" : "user";
        if (!append_message(out_messages, wire_role, blocks)) {
            cJSON_Delete(out_messages);
            cJSON_Delete(out);
            return fail(error, "bellek yetersiz");
        }
    }
    cJSON_AddItemToObject(out, "messages", out_messages);

    if (!add_tools(req, out, error) || !add_tool_choice(req, out, error)) {
        cJSON_Delete(out);
        return false;
    }

    cJSON_AddBoolToObject(out, "stream", 1);

    const cJSON *temperature = obj_get(req, "temperature");
    if (temperature != 0 && !cJSON_IsNull(temperature)) {
        if (!cJSON_IsNumber(temperature)) {
            cJSON_Delete(out);
            return fail(error, "gecersiz temperature");
        }
        cJSON_AddNumberToObject(out, "temperature", cJSON_GetNumberValue(temperature));
    }

    out_json = json_print_free(out);
    if (out_json.empty())
        return fail(error, "bellek yetersiz");
    return true;
}

// ---------------------------------------------------------------- akis cevirisi

struct BlockTool {
    int block_index;
    int tool_index;
};

class AnthropicTranslator : public StreamTranslator {
public:
    AnthropicTranslator() {
        parser_.set_handler([this](const SseEvent &ev) { handle_event(ev); });
    }

    bool feed(const char *data, size_t len, const BodySink &out) override {
        if (failed_)
            return false;
        if (ended_ || done_)
            return true;
        out_ = &out;
        parser_.feed(data, len);
        if (parser_.overflow() && !failed_)
            fail_stream("gelen olay boyutu siniri asildi");
        out_ = 0;
        return !failed_ && !sink_failed_;
    }

    void end(const BodySink &out) override {
        if (ended_)
            return;
        ended_ = true;
        if (done_)
            return;
        out_ = &out;
        parser_.finish(); // yarim kalan olay islenir
        if (parser_.overflow() && !failed_)
            fail_stream("gelen olay boyutu siniri asildi");
        out_ = 0;
    }

    bool failed() const override { return failed_; }
    std::string error() const override { return error_; }

private:
    // --- cikti ---------------------------------------------------------

    bool send_raw(const std::string &chunk) {
        if (out_ == 0)
            return false;
        if (!(*out_)(chunk.data(), chunk.size())) {
            sink_failed_ = true;
            return false;
        }
        return true;
    }

    bool send_chunk(cJSON *root) {
        if (root == 0) {
            fail_stream("bellek yetersiz");
            return false;
        }
        const std::string json = json_print_free(root);
        if (json.empty()) {
            fail_stream("bellek yetersiz");
            return false;
        }
        if (json.size() > kMaxEventBytes) {
            fail_stream("cevrilen olay boyutu siniri asildi");
            return false;
        }
        return send_raw("data: " + json + "\n\n");
    }

    void fail_stream(const std::string &message) {
        if (!failed_) {
            failed_ = true;
            error_ = message;
        }
        if (error_chunk_sent_)
            return;
        error_chunk_sent_ = true;
        cJSON *root = cJSON_CreateObject();
        if (root == 0)
            return;
        cJSON *err = cJSON_AddObjectToObject(root, "error");
        if (err != 0)
            cJSON_AddStringToObject(err, "message", message.c_str());
        (void)send_chunk(root);
    }

    // choices[0] sarmali tek delta parcasi.
    cJSON *make_chunk(cJSON *delta, const char *finish_reason) {
        cJSON *root = cJSON_CreateObject();
        if (root == 0) {
            if (delta != 0)
                cJSON_Delete(delta);
            return 0;
        }
        cJSON *choices = cJSON_AddArrayToObject(root, "choices");
        cJSON *choice = cJSON_CreateObject();
        if (choices == 0 || choice == 0) {
            if (choice != 0)
                cJSON_Delete(choice);
            if (delta != 0)
                cJSON_Delete(delta);
            cJSON_Delete(root);
            return 0;
        }
        cJSON_AddNumberToObject(choice, "index", 0);
        if (delta != 0)
            cJSON_AddItemToObject(choice, "delta", delta);
        if (finish_reason != 0)
            cJSON_AddStringToObject(choice, "finish_reason", finish_reason);
        else
            cJSON_AddNullToObject(choice, "finish_reason");
        cJSON_AddItemToArray(choices, choice);
        return root;
    }

    void send_text(const char *field, const std::string &text) {
        cJSON *delta = cJSON_CreateObject();
        if (delta == 0) {
            fail_stream("bellek yetersiz");
            return;
        }
        cJSON_AddStringToObject(delta, field, text.c_str());
        (void)send_chunk(make_chunk(delta, 0));
    }

    void send_tool_start(int tool_index, const std::string &id, const std::string &name) {
        cJSON *delta = cJSON_CreateObject();
        if (delta == 0) {
            fail_stream("bellek yetersiz");
            return;
        }
        cJSON *calls = cJSON_AddArrayToObject(delta, "tool_calls");
        cJSON *call = cJSON_CreateObject();
        if (calls == 0 || call == 0) {
            if (call != 0)
                cJSON_Delete(call);
            cJSON_Delete(delta);
            fail_stream("bellek yetersiz");
            return;
        }
        cJSON_AddNumberToObject(call, "index", tool_index);
        cJSON_AddStringToObject(call, "id", id.c_str());
        cJSON_AddStringToObject(call, "type", "function");
        cJSON *fn = cJSON_AddObjectToObject(call, "function");
        if (fn != 0) {
            cJSON_AddStringToObject(fn, "name", name.c_str());
            cJSON_AddStringToObject(fn, "arguments", "");
        }
        cJSON_AddItemToArray(calls, call);
        (void)send_chunk(make_chunk(delta, 0));
    }

    void send_tool_arguments(int tool_index, const std::string &partial) {
        cJSON *delta = cJSON_CreateObject();
        if (delta == 0) {
            fail_stream("bellek yetersiz");
            return;
        }
        cJSON *calls = cJSON_AddArrayToObject(delta, "tool_calls");
        cJSON *call = cJSON_CreateObject();
        if (calls == 0 || call == 0) {
            if (call != 0)
                cJSON_Delete(call);
            cJSON_Delete(delta);
            fail_stream("bellek yetersiz");
            return;
        }
        cJSON_AddNumberToObject(call, "index", tool_index);
        cJSON *fn = cJSON_AddObjectToObject(call, "function");
        if (fn != 0)
            cJSON_AddStringToObject(fn, "arguments", partial.c_str());
        cJSON_AddItemToArray(calls, call);
        (void)send_chunk(make_chunk(delta, 0));
    }

    void send_usage() {
        if (!has_input_ && !has_output_)
            return;
        cJSON *root = cJSON_CreateObject();
        if (root == 0) {
            fail_stream("bellek yetersiz");
            return;
        }
        cJSON_AddArrayToObject(root, "choices"); // usage parcasi bos choices tasir
        cJSON *usage = cJSON_AddObjectToObject(root, "usage");
        if (usage == 0) {
            cJSON_Delete(root);
            fail_stream("bellek yetersiz");
            return;
        }
        cJSON_AddNumberToObject(usage, "prompt_tokens", (double)input_tokens_);
        cJSON_AddNumberToObject(usage, "completion_tokens", (double)output_tokens_);
        cJSON_AddNumberToObject(usage, "total_tokens", (double)(input_tokens_ + output_tokens_));
        (void)send_chunk(root);
    }

    void send_done() {
        if (done_)
            return;
        done_ = true;
        (void)send_raw("data: [DONE]\n\n");
    }

    // --- girdi ---------------------------------------------------------

    int find_tool(int block_index) const {
        for (size_t i = 0; i < block_tools_.size(); ++i) {
            if (block_tools_[i].block_index == block_index)
                return block_tools_[i].tool_index;
        }
        return -1;
    }

    void read_usage(const cJSON *usage) {
        if (usage == 0 || !cJSON_IsObject(usage))
            return;
        long long value = 0;
        if (get_count(obj_get(usage, "input_tokens"), value)) {
            input_tokens_ = value;
            has_input_ = true;
        }
        if (get_count(obj_get(usage, "output_tokens"), value)) {
            output_tokens_ = value;
            has_output_ = true;
        }
    }

    void on_message_start(const cJSON *root) {
        read_usage(obj_get(obj_get(root, "message"), "usage"));
    }

    void on_block_start(const cJSON *root) {
        const cJSON *block = obj_get(root, "content_block");
        std::string type;
        get_string(obj_get(block, "type"), type);
        if (type != "tool_use")
            return; // text/thinking/bilinmeyen blok: cikti uretilmez

        int block_index = 0;
        if (!get_index(obj_get(root, "index"), block_index)) {
            fail_stream("icerik blogu index'i gecersiz");
            return;
        }
        std::string id;
        std::string name;
        if (!get_string(obj_get(block, "id"), id) || is_blank(id)) {
            fail_stream("arac blogunda id yok");
            return;
        }
        if (!get_string(obj_get(block, "name"), name) || is_blank(name)) {
            fail_stream("arac blogunda ad yok");
            return;
        }
        if (id.size() > kMaxIdBytes) {
            fail_stream("arac kimligi cok uzun");
            return;
        }
        if (find_tool(block_index) >= 0) {
            fail_stream("yinelenen icerik blogu index'i");
            return;
        }
        if (block_tools_.size() >= kMaxToolCalls) {
            fail_stream("tool_call sayisi siniri asildi");
            return;
        }
        BlockTool entry;
        entry.block_index = block_index;
        entry.tool_index = tool_count_++;
        block_tools_.push_back(entry);
        send_tool_start(entry.tool_index, id, name);
    }

    void on_block_delta(const cJSON *root) {
        const cJSON *delta = obj_get(root, "delta");
        if (delta == 0 || !cJSON_IsObject(delta)) {
            fail_stream("delta nesnesi yok");
            return;
        }
        std::string type;
        get_string(obj_get(delta, "type"), type);

        if (type == "text_delta") {
            std::string text;
            if (!get_string(obj_get(delta, "text"), text)) {
                fail_stream("text_delta metni gecersiz");
                return;
            }
            if (!text.empty())
                send_text("content", text);
            return;
        }
        if (type == "thinking_delta") {
            std::string text;
            if (!get_string(obj_get(delta, "thinking"), text)) {
                fail_stream("thinking_delta metni gecersiz");
                return;
            }
            if (!text.empty())
                send_text("reasoning_content", text);
            return;
        }
        if (type == "input_json_delta") {
            std::string partial;
            if (!get_string(obj_get(delta, "partial_json"), partial)) {
                fail_stream("input_json_delta govdesi gecersiz");
                return;
            }
            int block_index = 0;
            if (!get_index(obj_get(root, "index"), block_index)) {
                fail_stream("icerik blogu index'i gecersiz");
                return;
            }
            const int tool_index = find_tool(block_index);
            if (tool_index < 0) {
                fail_stream("bilinmeyen arac blogu");
                return;
            }
            if (!partial.empty())
                send_tool_arguments(tool_index, partial);
            return;
        }
        if (type == "signature_delta")
            return; // imza chat.completions akisinda tasinmaz
        // Bilinmeyen delta turu: ileriye uyum icin yok sayilir.
    }

    void on_message_delta(const cJSON *root) {
        read_usage(obj_get(root, "usage"));
        std::string reason;
        const cJSON *delta = obj_get(root, "delta");
        if (delta != 0 && cJSON_IsObject(delta))
            get_string(obj_get(delta, "stop_reason"), reason);

        if (reason.empty()) {
            send_usage();
            return;
        }

        const char *finish = 0;
        if (reason == "end_turn" || reason == "stop_sequence")
            finish = "stop";
        else if (reason == "tool_use")
            finish = "tool_calls";
        else if (reason == "max_tokens")
            finish = "length";
        else if (reason == "refusal")
            finish = "content_filter";

        if (finish == 0) {
            // Fail-closed: taninmayan bitis nedeni tamamlanmis tur sayilmaz
            // (agent yarim/askida kalmis turu basariyla karistirmasin).
            fail_stream("bilinmeyen stop_reason: " + reason);
            return;
        }
        if (finish_sent_) {
            fail_stream("ikinci stop_reason");
            return;
        }
        finish_sent_ = true;
        (void)send_chunk(make_chunk(0, finish));
        send_usage();
    }

    void on_error(const cJSON *root) {
        std::string message;
        if (!get_string(obj_get(obj_get(root, "error"), "message"), message) || message.empty())
            message = "Anthropic akis hatasi";
        fail_stream(message);
    }

    void handle_event(const SseEvent &ev) {
        if (failed_ || done_ || out_ == 0)
            return;
        if (ev.data.empty())
            return;
        if (ev.data.size() > kMaxEventBytes) {
            fail_stream("gelen olay boyutu siniri asildi");
            return;
        }
        const char *end = 0;
        cJSON *root = cJSON_ParseWithLengthOpts(ev.data.data(), ev.data.size() + 1, &end, 1);
        if (root == 0) {
            fail_stream("bozuk JSON olayi");
            return;
        }
        std::string type;
        if (!get_string(obj_get(root, "type"), type) || type.empty())
            type = ev.type;

        if (type == "message_start")
            on_message_start(root);
        else if (type == "content_block_start")
            on_block_start(root);
        else if (type == "content_block_delta")
            on_block_delta(root);
        else if (type == "message_delta")
            on_message_delta(root);
        else if (type == "message_stop")
            send_done();
        else if (type == "error")
            on_error(root);
        // ping ve bilinmeyen olay turleri yok sayilir (Anthropic ileriye uyum kurali).

        cJSON_Delete(root);
    }

    SseParser parser_;
    const BodySink *out_ = 0;
    bool failed_ = false;
    bool sink_failed_ = false;
    bool ended_ = false;
    bool done_ = false;
    bool finish_sent_ = false;
    bool error_chunk_sent_ = false;
    bool has_input_ = false;
    bool has_output_ = false;
    long long input_tokens_ = 0;
    long long output_tokens_ = 0;
    int tool_count_ = 0;
    std::vector<BlockTool> block_tools_;
    std::string error_;
};

} // namespace

bool translate_request_anthropic(const std::string &chat_request_json, std::string &out_json,
                                 std::string &error) {
    out_json.clear();
    error.clear();
    if (json_has_nul_escape(chat_request_json))
        return fail(error, "istekte NUL kacisi var");
    const char *end = 0;
    cJSON *req = cJSON_ParseWithLengthOpts(chat_request_json.data(), chat_request_json.size() + 1,
                                           &end, 1);
    if (req == 0)
        return fail(error, "istek govdesi gecerli JSON degil");
    if (!cJSON_IsObject(req)) {
        cJSON_Delete(req);
        return fail(error, "istek govdesi JSON nesnesi olmali");
    }
    const bool ok = build_anthropic_request(req, out_json, error);
    cJSON_Delete(req);
    return ok;
}

std::unique_ptr<StreamTranslator> make_anthropic_stream_translator() {
    return std::unique_ptr<StreamTranslator>(new AnthropicTranslator());
}

} // namespace rasat
