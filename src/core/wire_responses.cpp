// Rasat Agent — OpenAI Responses API kablosu (POST {base}/responses).
//
// Ic bicim OpenAI chat.completions olarak kalir; bu dosya yalniz tasima sinirinda
// iki yonlu ceviri yapar:
//   translate_request_responses : chat.completions govdesi -> Responses govdesi
//   make_responses_stream_translator : Responses SSE -> sentetik chat.completions SSE
//
// Kaynak (salt-okuma): Hermes Agent v0.23.6, agent/codex_responses_adapter.py ve
// agent/transports/codex.py. Alinan zorunlu alanlar:
//   - store:false            (codex_responses_adapter.py:1171 "store": False)
//   - tools/tool_choice/parallel_tool_calls birlikte, yalniz araclar varken
//                            (agent/transports/codex.py:799-802; araclar yokken
//                             tool_choice/parallel_tool_calls 400 verir:
//                             agent/chat_completion_helpers.py:2149)
//   - tool semasi duz {type,name,description,strict,parameters}
//                            (codex_responses_adapter.py:441-452, 1038-1041)
//   - assistant tool_calls -> function_call, tool mesaji -> function_call_output
//                            (codex_responses_adapter.py:629-668)
//   - bos arguments "{}" olur (codex_responses_adapter.py:252-258)
//   - sistem istemi `instructions` (agent/transports/codex.py:753-758)
//   - reasoning kapaliyken include:[] (agent/transports/codex.py:635-636)
#include <string>
#include <vector>

#include "cJSON.h"
#include "json_guard.h"
#include "sse.h"
#include "stream_accum.h"
#include "wire.h"

namespace rasat {

namespace {

const size_t kMaxResponsesToolCalls = 64;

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

// Negatif, kesirli, NaN/sonsuz veya sayi olmayan degerleri reddeder.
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

bool is_blank(const std::string &s) {
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            return false;
    }
    return true;
}

std::string index_label(const char *what, int i) {
    return std::string(what) + "[" + std::to_string(i) + "]";
}

// "messages[i].role" gibi konum etiketli Turkce hata uretir.
bool fail_at(std::string &error, const char *what, int i, const char *detail) {
    error = index_label(what, i) + ": " + detail;
    return false;
}

// ---------------------------------------------------------------- istek

// system/developer metinlerini tek `instructions` dizesinde birlestirir.
bool collect_instructions(const cJSON *messages, std::string &instructions, std::string &error) {
    const int count = cJSON_GetArraySize(messages);
    for (int i = 0; i < count; ++i) {
        const cJSON *m = cJSON_GetArrayItem(messages, i);
        if (m == 0 || !cJSON_IsObject(m))
            return fail_at(error, "messages", i, "nesne degil");
        std::string role;
        if (!get_string(obj_get(m, "role"), role))
            return fail_at(error, "messages", i, "role metin degil");
        if (role != "system")
            continue;
        std::string text;
        if (!get_string(obj_get(m, "content"), text))
            return fail_at(error, "messages", i, "system content metin degil");
        if (!instructions.empty())
            instructions += "\n\n";
        instructions += text;
    }
    return true;
}

bool add_text_message(cJSON *input, const char *role, const char *part_type, const std::string &text) {
    cJSON *item = cJSON_CreateObject();
    if (item == 0)
        return false;
    cJSON_AddStringToObject(item, "type", "message");
    cJSON_AddStringToObject(item, "role", role);
    cJSON *content = cJSON_AddArrayToObject(item, "content");
    if (content == 0) {
        cJSON_Delete(item);
        return false;
    }
    cJSON *part = cJSON_CreateObject();
    if (part == 0) {
        cJSON_Delete(item);
        return false;
    }
    cJSON_AddStringToObject(part, "type", part_type);
    cJSON_AddStringToObject(part, "text", text.c_str());
    cJSON_AddItemToArray(content, part);
    cJSON_AddItemToArray(input, item);
    return true;
}

// assistant mesajinin tool_calls dizisini function_call ogelerine cevirir.
bool add_tool_calls(const cJSON *m, cJSON *input, std::string &error, int mi) {
    const cJSON *tcs = obj_get(m, "tool_calls");
    if (tcs == 0 || cJSON_IsNull(tcs))
        return true;
    if (!cJSON_IsArray(tcs))
        return fail_at(error, "messages", mi, "tool_calls dizi degil");
    const int count = cJSON_GetArraySize(tcs);
    for (int i = 0; i < count; ++i) {
        const cJSON *tc = cJSON_GetArrayItem(tcs, i);
        if (tc == 0 || !cJSON_IsObject(tc))
            return fail_at(error, "messages", mi, "tool_calls elemani nesne degil");

        std::string type;
        if (get_string(obj_get(tc, "type"), type) && type != "function")
            return fail_at(error, "messages", mi, "tool_calls.type yalniz \"function\"");

        std::string call_id;
        if (!get_string(obj_get(tc, "id"), call_id) || call_id.empty())
            return fail_at(error, "messages", mi, "tool_calls.id yok");

        const cJSON *fn = obj_get(tc, "function");
        if (fn == 0 || !cJSON_IsObject(fn))
            return fail_at(error, "messages", mi, "tool_calls.function nesne degil");
        std::string name;
        if (!get_string(obj_get(fn, "name"), name) || is_blank(name))
            return fail_at(error, "messages", mi, "tool_calls.function.name yok");
        const cJSON *arg_it = obj_get(fn, "arguments");
        std::string arguments;
        if (arg_it != 0 && !cJSON_IsNull(arg_it)) {
            if (!get_string(arg_it, arguments))
                return fail_at(error, "messages", mi, "tool_calls.function.arguments metin degil");
        }
        if (is_blank(arguments))
            arguments = "{}"; // Hermes: _coerce_arguments bosu "{}" yapar

        cJSON *item = cJSON_CreateObject();
        if (item == 0)
            return false;
        cJSON_AddStringToObject(item, "type", "function_call");
        cJSON_AddStringToObject(item, "call_id", call_id.c_str());
        cJSON_AddStringToObject(item, "name", name.c_str());
        cJSON_AddStringToObject(item, "arguments", arguments.c_str());
        cJSON_AddItemToArray(input, item);
    }
    return true;
}

bool add_tool_output(const cJSON *m, cJSON *input, std::string &error, int mi) {
    std::string call_id;
    if (!get_string(obj_get(m, "tool_call_id"), call_id) || call_id.empty())
        return fail_at(error, "messages", mi, "tool_call_id yok");
    const cJSON *c = obj_get(m, "content");
    std::string text;
    if (c != 0 && !cJSON_IsNull(c) && !get_string(c, text))
        return fail_at(error, "messages", mi, "tool content metin degil");

    cJSON *item = cJSON_CreateObject();
    if (item == 0)
        return false;
    cJSON_AddStringToObject(item, "type", "function_call_output");
    cJSON_AddStringToObject(item, "call_id", call_id.c_str());
    cJSON_AddStringToObject(item, "output", text.c_str());
    cJSON_AddItemToArray(input, item);
    return true;
}

bool add_input_items(const cJSON *messages, cJSON *input, std::string &error, size_t &item_count) {
    const int count = cJSON_GetArraySize(messages);
    for (int i = 0; i < count; ++i) {
        const cJSON *m = cJSON_GetArrayItem(messages, i);
        if (m == 0 || !cJSON_IsObject(m))
            return fail_at(error, "messages", i, "nesne degil");
        std::string role;
        if (!get_string(obj_get(m, "role"), role))
            return fail_at(error, "messages", i, "role metin degil");
        if (role == "system")
            continue; // instructions'a tasindi
        const cJSON *content = obj_get(m, "content");

        if (role == "user") {
            std::string text;
            if (!get_string(content, text))
                return fail_at(error, "messages", i, "user content metin degil");
            if (!add_text_message(input, "user", "input_text", text))
                return false;
            ++item_count;
            continue;
        }
        if (role == "assistant") {
            std::string text;
            const bool has_text = get_string(content, text) && !text.empty();
            if (has_text) {
                if (!add_text_message(input, "assistant", "output_text", text))
                    return false;
                ++item_count;
            } else if (content != 0 && !cJSON_IsNull(content) && !cJSON_IsString(content)) {
                return fail_at(error, "messages", i, "assistant content metin degil");
            }
            if (!add_tool_calls(m, input, error, i))
                return false;
            const cJSON *tcs = obj_get(m, "tool_calls");
            if (tcs != 0 && cJSON_IsArray(tcs))
                item_count += (size_t)cJSON_GetArraySize(tcs);
            continue;
        }
        if (role == "tool") {
            if (!add_tool_output(m, input, error, i))
                return false;
            ++item_count;
            continue;
        }
        // Bilinmeyen rol sessizce dusurulmez.
        error = index_label("messages", i) + ": role \"" + role + "\" desteklenmiyor";
        return false;
    }
    return true;
}

// tools: chat {type:"function", function:{name,description,parameters}} ->
// Responses {type:"function", name, description, strict, parameters}
bool add_tools(const cJSON *in, cJSON *out, std::string &error, bool &has_tools) {
    const cJSON *tools = obj_get(in, "tools");
    has_tools = false;
    if (tools == 0 || cJSON_IsNull(tools))
        return true;
    if (!cJSON_IsArray(tools)) {
        error = "istekte tools dizi degil";
        return false;
    }
    const int count = cJSON_GetArraySize(tools);
    if (count == 0)
        return true;
    cJSON *arr = cJSON_AddArrayToObject(out, "tools");
    if (arr == 0)
        return false;
    for (int i = 0; i < count; ++i) {
        const cJSON *t = cJSON_GetArrayItem(tools, i);
        if (t == 0 || !cJSON_IsObject(t))
            return fail_at(error, "tools", i, "nesne degil");
        std::string type;
        if (!get_string(obj_get(t, "type"), type) || type != "function")
            return fail_at(error, "tools", i, "type yalniz \"function\"");

        const cJSON *fn = obj_get(t, "function");
        if (fn == 0 || !cJSON_IsObject(fn))
            return fail_at(error, "tools", i, "function nesne degil");
        std::string name;
        if (!get_string(obj_get(fn, "name"), name) || is_blank(name))
            return fail_at(error, "tools", i, "function.name yok");

        const cJSON *desc = obj_get(fn, "description");
        std::string description;
        if (desc != 0 && !cJSON_IsNull(desc) && !get_string(desc, description))
            return fail_at(error, "tools", i, "function.description metin degil");

        const cJSON *strict_it = obj_get(fn, "strict");
        if (strict_it != 0 && !cJSON_IsNull(strict_it) && !cJSON_IsBool(strict_it))
            return fail_at(error, "tools", i, "function.strict bool degil");

        const cJSON *params = obj_get(fn, "parameters");
        if (params != 0 && !cJSON_IsNull(params) && !cJSON_IsObject(params))
            return fail_at(error, "tools", i, "function.parameters nesne degil");

        cJSON *item = cJSON_CreateObject();
        if (item == 0)
            return false;
        cJSON_AddStringToObject(item, "type", "function");
        cJSON_AddStringToObject(item, "name", name.c_str());
        cJSON_AddStringToObject(item, "description", description.c_str());
        cJSON_AddBoolToObject(item, "strict", cJSON_IsTrue(strict_it) != 0);

        if (params == 0 || cJSON_IsNull(params)) {
            cJSON *empty = cJSON_CreateObject();
            if (empty == 0) {
                cJSON_Delete(item);
                return false;
            }
            cJSON_AddStringToObject(empty, "type", "object");
            cJSON_AddObjectToObject(empty, "properties");
            cJSON_AddItemToObject(item, "parameters", empty);
        } else {
            cJSON *dup = cJSON_Duplicate(params, 1);
            if (dup == 0) {
                cJSON_Delete(item);
                return false;
            }
            cJSON_AddItemToObject(item, "parameters", dup);
        }
        cJSON_AddItemToArray(arr, item);
    }
    has_tools = true;
    return true;
}

bool build_responses_body(const cJSON *in, cJSON *out, std::string &error) {
    std::string model;
    if (!get_string(obj_get(in, "model"), model) || is_blank(model)) {
        error = "istekte model yok";
        return false;
    }
    cJSON_AddStringToObject(out, "model", model.c_str());

    const cJSON *messages = obj_get(in, "messages");
    if (messages == 0 || !cJSON_IsArray(messages)) {
        error = "istekte messages dizisi yok";
        return false;
    }

    std::string instructions;
    if (!collect_instructions(messages, instructions, error))
        return false;
    if (!instructions.empty())
        cJSON_AddStringToObject(out, "instructions", instructions.c_str());

    cJSON *input = cJSON_AddArrayToObject(out, "input");
    if (input == 0)
        return false;
    size_t item_count = 0;
    if (!add_input_items(messages, input, error, item_count))
        return false;
    if (item_count == 0) {
        error = "cevrilecek mesaj yok";
        return false;
    }

    bool has_tools = false;
    if (!add_tools(in, out, error, has_tools))
        return false;
    const cJSON *in_choice = obj_get(in, "tool_choice");
    if (in_choice != 0 && !cJSON_IsNull(in_choice)) {
        std::string choice;
        if (!get_string(in_choice, choice) || choice != "auto") {
            error = "tool_choice yalniz \"auto\" destekleniyor";
            return false;
        }
    }
    if (has_tools) {
        // Uc alan birlikte gider; araclar yokken 400 verir (Hermes codex transport).
        cJSON_AddStringToObject(out, "tool_choice", "auto");
        cJSON_AddBoolToObject(out, "parallel_tool_calls", 1);
    }

    const cJSON *max_tokens = obj_get(in, "max_tokens");
    if (max_tokens != 0 && !cJSON_IsNull(max_tokens)) {
        long long v = 0;
        if (!get_count(max_tokens, v) || v <= 0) {
            error = "max_tokens gecerli pozitif sayi degil";
            return false;
        }
        cJSON_AddNumberToObject(out, "max_output_tokens", (double)v);
    }
    const cJSON *temperature = obj_get(in, "temperature");
    if (temperature != 0 && !cJSON_IsNull(temperature)) {
        if (!cJSON_IsNumber(temperature)) {
            error = "temperature sayi degil";
            return false;
        }
        cJSON_AddNumberToObject(out, "temperature", cJSON_GetNumberValue(temperature));
    }

    // Akis her zaman acik; stream_options Responses'ta yok (kullanim terminal olayda gelir).
    cJSON_AddBoolToObject(out, "stream", 1);
    cJSON_AddBoolToObject(out, "store", 0);
    // Sifreli reasoning geri oynatilmiyor: Hermes'in kapali dali (include: []).
    cJSON_AddArrayToObject(out, "include");
    return true;
}

// ---------------------------------------------------------------- akis

struct ToolSlot {
    int index = 0;
    long long output_index = -1;
    std::string item_id;
    std::string call_id;
};

class ResponsesTranslator : public StreamTranslator {
public:
    ResponsesTranslator() {
        parser_.set_handler([this](const SseEvent &ev) { handle_sse(ev); });
    }

    bool feed(const char *data, size_t len, const BodySink &out) override {
        if (failed_ || ended_)
            return !failed_;
        out_ = &out;
        sink_ok_ = true;
        parser_.feed(data, len);
        if (parser_.overflow())
            fail("SSE olay boyutu siniri asildi");
        out_ = 0;
        return !failed_ && sink_ok_;
    }

    void end(const BodySink &out) override {
        if (ended_)
            return;
        ended_ = true;
        out_ = &out;
        sink_ok_ = true;
        if (!failed_ && !finished_)
            parser_.finish(); // yarim olay islenir; finish gorulmediyse URETILMEZ
        if (parser_.overflow())
            fail("SSE olay boyutu siniri asildi");
        out_ = 0;
    }

    bool failed() const override { return failed_; }
    std::string error() const override { return error_; }

private:
    // --- yazma ---

    void write_data(const std::string &json) {
        if (out_ == 0 || !*out_ || !sink_ok_)
            return;
        std::string line("data: ");
        line += json;
        line += "\n\n";
        if (!(*out_)(line.data(), line.size()))
            sink_ok_ = false;
    }

    // Sahipligi alir.
    void emit(cJSON *chunk) {
        if (chunk == 0) {
            fail("akis parcasi olusturulamadi");
            return;
        }
        char *printed = cJSON_PrintUnformatted(chunk);
        cJSON_Delete(chunk);
        if (printed == 0) {
            fail("akis parcasi olusturulamadi");
            return;
        }
        write_data(std::string(printed));
        cJSON_free(printed);
    }

    void emit_delta(const char *field, const std::string &text) {
        if (text.empty())
            return;
        cJSON *root = cJSON_CreateObject();
        cJSON *choices = cJSON_AddArrayToObject(root, "choices");
        cJSON *ch = cJSON_CreateObject();
        cJSON_AddNumberToObject(ch, "index", 0);
        cJSON *delta = cJSON_AddObjectToObject(ch, "delta");
        cJSON_AddStringToObject(delta, field, text.c_str());
        cJSON_AddNullToObject(ch, "finish_reason");
        cJSON_AddItemToArray(choices, ch);
        emit(root);
    }

    void emit_tool_delta(const ToolSlot &slot, const std::string &arguments) {
        cJSON *root = cJSON_CreateObject();
        cJSON *choices = cJSON_AddArrayToObject(root, "choices");
        cJSON *ch = cJSON_CreateObject();
        cJSON_AddNumberToObject(ch, "index", 0);
        cJSON *delta = cJSON_AddObjectToObject(ch, "delta");
        cJSON *arr = cJSON_AddArrayToObject(delta, "tool_calls");
        cJSON *tc = cJSON_CreateObject();
        cJSON_AddNumberToObject(tc, "index", (double)slot.index);
        cJSON_AddStringToObject(tc, "type", "function");
        cJSON *fn = cJSON_AddObjectToObject(tc, "function");
        cJSON_AddStringToObject(fn, "arguments", arguments.c_str());
        cJSON_AddItemToArray(arr, tc);
        cJSON_AddNullToObject(ch, "finish_reason");
        cJSON_AddItemToArray(choices, ch);
        emit(root);
    }

    void emit_tool_added(const ToolSlot &slot, const std::string &name, const std::string &arguments) {
        cJSON *root = cJSON_CreateObject();
        cJSON *choices = cJSON_AddArrayToObject(root, "choices");
        cJSON *ch = cJSON_CreateObject();
        cJSON_AddNumberToObject(ch, "index", 0);
        cJSON *delta = cJSON_AddObjectToObject(ch, "delta");
        cJSON *arr = cJSON_AddArrayToObject(delta, "tool_calls");
        cJSON *tc = cJSON_CreateObject();
        cJSON_AddNumberToObject(tc, "index", (double)slot.index);
        if (!slot.call_id.empty())
            cJSON_AddStringToObject(tc, "id", slot.call_id.c_str());
        cJSON_AddStringToObject(tc, "type", "function");
        cJSON *fn = cJSON_AddObjectToObject(tc, "function");
        cJSON_AddStringToObject(fn, "name", name.c_str());
        cJSON_AddStringToObject(fn, "arguments", arguments.c_str());
        cJSON_AddItemToArray(arr, tc);
        cJSON_AddNullToObject(ch, "finish_reason");
        cJSON_AddItemToArray(choices, ch);
        emit(root);
    }

    void emit_finish(const char *reason) {
        cJSON *root = cJSON_CreateObject();
        cJSON *choices = cJSON_AddArrayToObject(root, "choices");
        cJSON *ch = cJSON_CreateObject();
        cJSON_AddNumberToObject(ch, "index", 0);
        cJSON_AddObjectToObject(ch, "delta");
        cJSON_AddStringToObject(ch, "finish_reason", reason);
        cJSON_AddItemToArray(choices, ch);
        emit(root);
    }

    void emit_usage(long long prompt, long long completion, long long total) {
        cJSON *root = cJSON_CreateObject();
        cJSON_AddArrayToObject(root, "choices");
        cJSON *usage = cJSON_AddObjectToObject(root, "usage");
        cJSON_AddNumberToObject(usage, "prompt_tokens", (double)prompt);
        cJSON_AddNumberToObject(usage, "completion_tokens", (double)completion);
        cJSON_AddNumberToObject(usage, "total_tokens", (double)total);
        emit(root);
    }

    void emit_error_chunk(const std::string &message) {
        cJSON *root = cJSON_CreateObject();
        cJSON *err = cJSON_AddObjectToObject(root, "error");
        cJSON_AddStringToObject(err, "message", message.c_str());
        emit(root);
    }

    void fail(const std::string &message) {
        if (failed_)
            return;
        failed_ = true;
        error_ = message;
        emit_error_chunk(message);
        parser_.abort();
    }

    // --- olaylar ---

    void handle_sse(const SseEvent &ev) {
        if (failed_ || finished_)
            return;
        if (ev.data.empty())
            return;
        if (ev.data == "[DONE]")
            return; // Responses akisinda [DONE] beklenmez; yok sayilir
        if (ev.data.size() > StreamAccumulator::kMaxEventBytes) {
            fail("SSE olay boyutu siniri asildi");
            return;
        }
        if (json_has_nul_escape(ev.data)) {
            fail("akista bozuk JSON olayi");
            return;
        }
        cJSON *root = cJSON_ParseWithLengthOpts(ev.data.data(), ev.data.size() + 1, 0, 1);
        if (root == 0) {
            fail("akista bozuk JSON olayi");
            return;
        }
        std::string type;
        get_string(obj_get(root, "type"), type);
        if (type.empty())
            type = ev.type;
        handle_event(root, type);
        cJSON_Delete(root);
    }

    void handle_event(const cJSON *root, const std::string &type) {
        if (type == "response.output_text.delta") {
            std::string d;
            if (get_string(obj_get(root, "delta"), d))
                emit_delta("content", d);
            return;
        }
        if (type == "response.reasoning_summary_text.delta" ||
            type == "response.reasoning_text.delta") {
            std::string d;
            if (get_string(obj_get(root, "delta"), d))
                emit_delta("reasoning_content", d);
            return;
        }
        if (type == "response.output_item.added") {
            add_output_item(root);
            return;
        }
        if (type == "response.function_call_arguments.delta") {
            std::string d;
            if (!get_string(obj_get(root, "delta"), d) || d.empty())
                return;
            ToolSlot *slot = find_slot(root);
            if (slot != 0)
                emit_tool_delta(*slot, d);
            return;
        }
        if (type == "response.completed") {
            finish_from(root, false);
            return;
        }
        if (type == "response.incomplete") {
            finish_from(root, true);
            return;
        }
        if (type == "response.failed") {
            provider_error(root, "saglayici akisi basarisiz");
            return;
        }
        if (type == "error") {
            provider_error(root, "saglayici hata olayi");
            return;
        }
        // Bilinen yasam dongusu olaylari (created, in_progress, *.done,
        // content_part.*) ve bilinmeyen turler yok sayilir.
    }

    void add_output_item(const cJSON *root) {
        const cJSON *item = obj_get(root, "item");
        std::string itype;
        if (!get_string(obj_get(item, "type"), itype) || itype != "function_call")
            return;

        std::string item_id;
        get_string(obj_get(item, "id"), item_id);
        if (!item_id.empty()) {
            for (size_t i = 0; i < slots_.size(); ++i) {
                if (slots_[i].item_id == item_id)
                    return; // ayni oge iki kez duyuruldu
            }
        }

        // r27-O2: Anthropic ceviricisiyle ayni tavan; bozuk/kotucul akista slots_
        // sinirsiz buyumesin ve kimlik taramasi kuadratige donmesin.
        if (slots_.size() >= kMaxResponsesToolCalls) {
            fail("tool_call sayisi siniri asildi");
            return;
        }

        ToolSlot slot;
        slot.index = (int)slots_.size();
        slot.item_id = item_id;
        std::string v;
        if (get_string(obj_get(item, "call_id"), v))
            slot.call_id = v;
        if (slot.call_id.empty())
            slot.call_id = item_id; // call_id yoksa oge kimligi eslestirme icin yeter
        long long n = 0;
        if (get_count(obj_get(root, "output_index"), n))
            slot.output_index = n;

        std::string name;
        get_string(obj_get(item, "name"), name);
        std::string arguments;
        get_string(obj_get(item, "arguments"), arguments);
        slots_.push_back(slot);
        emit_tool_added(slot, name, arguments);
    }

    ToolSlot *find_slot(const cJSON *event) {
        std::string item_id;
        if (get_string(obj_get(event, "item_id"), item_id) && !item_id.empty()) {
            for (size_t i = 0; i < slots_.size(); ++i) {
                if (slots_[i].item_id == item_id)
                    return &slots_[i];
            }
        }
        long long n = 0;
        if (get_count(obj_get(event, "output_index"), n)) {
            for (size_t i = 0; i < slots_.size(); ++i) {
                if (slots_[i].output_index == n)
                    return &slots_[i];
            }
        }
        return 0; // hicbir cagriya uymayan parca yok sayilir
    }

    void finish_from(const cJSON *root, bool incomplete) {
        if (finished_)
            return;
        finished_ = true;

        const cJSON *resp = obj_get(root, "response");
        const char *reason = "stop";
        if (incomplete) {
            std::string why;
            const cJSON *details = obj_get(resp, "incomplete_details");
            get_string(obj_get(details, "reason"), why);
            // Bilinmeyen kesilme nedeni de kesik sayilir (fail-open degil).
            reason = (why == "content_filter") ? "content_filter" : "length";
        } else if (!slots_.empty()) {
            reason = "tool_calls";
        }
        emit_finish(reason);

        const cJSON *usage = obj_get(resp, "usage");
        if (usage != 0 && cJSON_IsObject(usage)) {
            long long prompt = 0, completion = 0, total = 0;
            const bool has_prompt = get_count(obj_get(usage, "input_tokens"), prompt);
            const bool has_completion = get_count(obj_get(usage, "output_tokens"), completion);
            if (has_prompt || has_completion) {
                if (!get_count(obj_get(usage, "total_tokens"), total))
                    total = prompt + completion;
                emit_usage(prompt, completion, total);
            }
        }
        write_data("[DONE]");
        parser_.abort();
    }

    void provider_error(const cJSON *root, const char *fallback) {
        std::string message;
        // response.failed: hata response.error altinda; "error" olayi: kok altinda.
        const cJSON *err = obj_get(obj_get(root, "response"), "error");
        if (err == 0)
            err = obj_get(root, "error");
        if (err != 0 && cJSON_IsObject(err)) {
            get_string(obj_get(err, "message"), message);
            if (is_blank(message))
                get_string(obj_get(err, "code"), message);
        } else if (err != 0) {
            get_string(err, message);
        }
        if (is_blank(message))
            get_string(obj_get(root, "message"), message);
        if (is_blank(message))
            message = fallback;

        failed_ = true;
        error_ = "saglayici hatasi: " + message;
        emit_error_chunk(message);
        parser_.abort();
    }

    SseParser parser_;
    const BodySink *out_ = 0;
    bool sink_ok_ = true;
    bool finished_ = false;
    bool ended_ = false;
    bool failed_ = false;
    std::string error_;
    std::vector<ToolSlot> slots_;
};

} // namespace

bool translate_request_responses(const std::string &chat_request_json, std::string &out_json,
                                 std::string &error) {
    error.clear();
    if (chat_request_json.empty()) {
        error = "istek govdesi bos";
        return false;
    }
    if (json_has_nul_escape(chat_request_json)) {
        error = "istek JSON'unda NUL kacisi var";
        return false;
    }
    cJSON *in = cJSON_ParseWithLengthOpts(chat_request_json.data(),
                                          chat_request_json.size() + 1, 0, 1);
    if (in == 0) {
        error = "istek gecerli JSON degil";
        return false;
    }
    cJSON *out = cJSON_CreateObject();
    if (out == 0) {
        cJSON_Delete(in);
        error = "istek govdesi olusturulamadi";
        return false;
    }
    if (!build_responses_body(in, out, error)) {
        cJSON_Delete(in);
        cJSON_Delete(out);
        return false;
    }
    char *printed = cJSON_PrintUnformatted(out);
    cJSON_Delete(in);
    cJSON_Delete(out);
    if (printed == 0) {
        error = "istek govdesi yazilamadi";
        return false;
    }
    out_json.assign(printed);
    cJSON_free(printed);
    return true;
}

std::unique_ptr<StreamTranslator> make_responses_stream_translator() {
    return std::unique_ptr<StreamTranslator>(new ResponsesTranslator());
}

} // namespace rasat
