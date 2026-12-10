// rasat::translate_request_anthropic + rasat::make_anthropic_stream_translator testleri (t_wanth).
// Harici test kutuphanesi yok; kucuk CHECK makrolari kullanilir.
// Basarisizlikta exit 1, sonunda "N/N PASS" yazar.
//
// Kapsam: istek cevirisi (cok turlu arac gecmisi, system birlestirme, tool_result
// birlestirme, max_tokens varsayilani, reasoning_content dusurme, hata yollari) ve
// akis cevirisi (metin, arac cagrilari, thinking, max_tokens, error olayi, kesik
// akis, bilinmeyen olay, bozuk JSON, olay boyutu siniri, rastgele bolunmus besleme)
// StreamAccumulator ile uctan uca.
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "cJSON.h"

#include "../src/core/stream_accum.h"
#include "../src/core/wire.h"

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

static void check_int(long long got, long long want, const char *what, int line) {
    ++g_checks;
    if (got != want) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n  beklenen: %lld\n  gelen  : %lld\n", line, what, want, got);
    }
}

#define CHECK(x) check_impl((x), #x, __LINE__)
#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)
#define CHECK_INT(got, want) check_int((long long)(got), (long long)(want), #got, __LINE__)

namespace {

// ---------------------------------------------------------------- yardimcilar

static unsigned g_seed = 1;

static unsigned next_rand() {
    g_seed = g_seed * 1664525u + 1013904223u;
    return (g_seed >> 9) & 0x7fffffffu;
}

static size_t count_substr(const std::string &hay, const std::string &needle) {
    size_t n = 0;
    size_t pos = 0;
    while ((pos = hay.find(needle, pos)) != std::string::npos) {
        ++n;
        pos += needle.size();
    }
    return n;
}

static const cJSON *jget(const cJSON *o, const char *key) {
    if (o == 0 || !cJSON_IsObject(o))
        return 0;
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

static std::string jstr(const cJSON *o, const char *key) {
    const cJSON *it = jget(o, key);
    if (it == 0 || !cJSON_IsString(it) || it->valuestring == 0)
        return std::string();
    return std::string(it->valuestring);
}

static long long jnum(const cJSON *o, const char *key) {
    const cJSON *it = jget(o, key);
    if (it == 0 || !cJSON_IsNumber(it))
        return -1;
    return (long long)cJSON_GetNumberValue(it);
}

static cJSON *parse_json(const std::string &s) {
    const char *end = 0;
    return cJSON_ParseWithLengthOpts(s.data(), s.size() + 1, &end, 1);
}

static bool read_fixture(const char *name, std::string &out) {
    const char *prefixes[] = {"tests/fixtures/wire/anthropic/", "../tests/fixtures/wire/anthropic/",
                              "../../tests/fixtures/wire/anthropic/",
                              "../../../tests/fixtures/wire/anthropic/"};
    for (int i = 0; i < 4; ++i) {
        const std::string path = std::string(prefixes[i]) + name;
        FILE *f = std::fopen(path.c_str(), "rb");
        if (f == 0)
            continue;
        out.clear();
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0)
            out.append(buf, n);
        std::fclose(f);
        return true;
    }
    return false;
}

static std::string fx(const char *name) {
    std::string s;
    if (!read_fixture(name, s)) {
        std::fprintf(stderr, "FAIL: fixture okunamadi: %s\n", name);
        ++g_fail;
    }
    return s;
}

// Tek SSE olayi (event: + data: + bos satir).
static std::string ev(const std::string &type, const std::string &data) {
    return "event: " + type + "\ndata: " + data + "\n\n";
}

static std::string msg_start(const std::string &input_tokens) {
    return ev("message_start",
              "{\"type\":\"message_start\",\"message\":{\"id\":\"msg_t\",\"type\":\"message\","
              "\"role\":\"assistant\",\"model\":\"claude-sonnet-4-5\",\"content\":[],"
              "\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":" +
                  input_tokens + ",\"output_tokens\":1}}}");
}

// Cevirici ciktisini hem biriktirir hem StreamAccumulator'a besler.
class Run {
public:
    Run() : tr_(rasat::make_anthropic_stream_translator()) {}

    rasat::StreamAccumulator &acc() { return acc_; }
    rasat::StreamTranslator &tr() { return *tr_; }
    const std::string &sse() const { return sse_; }
    bool last_feed() const { return last_feed_; }

    bool feed(const std::string &bytes) {
        rasat::BodySink sink = make_sink();
        last_feed_ = tr_->feed(bytes.data(), bytes.size(), sink);
        return last_feed_;
    }

    // Rastgele 1..7 baytlik parcalarla besler.
    bool feed_split(const std::string &bytes, unsigned seed) {
        g_seed = seed;
        size_t pos = 0;
        bool ok = true;
        while (pos < bytes.size()) {
            size_t n = 1 + (next_rand() % 7);
            if (n > bytes.size() - pos)
                n = bytes.size() - pos;
            if (!feed(bytes.substr(pos, n)))
                ok = false;
            pos += n;
        }
        return ok;
    }

    void end() {
        rasat::BodySink sink = make_sink();
        tr_->end(sink);
        acc_.end();
    }

private:
    rasat::BodySink make_sink() {
        return [this](const char *data, size_t len) {
            sse_.append(data, len);
            acc_.feed(data, len);
            return true;
        };
    }

    rasat::StreamAccumulator acc_;
    std::unique_ptr<rasat::StreamTranslator> tr_;
    std::string sse_;
    bool last_feed_ = true;
};

// ---------------------------------------------------------------- istek cevirisi

static cJSON *translate_or_report(const std::string &req, const char *what, int line) {
    std::string out;
    std::string error;
    const bool ok = rasat::translate_request_anthropic(req, out, error);
    check_impl(ok, what, line);
    if (!ok) {
        std::printf("  hata: %s\n", error.c_str());
        return 0;
    }
    cJSON *root = parse_json(out);
    check_impl(root != 0, "cevrilen istek gecerli JSON", line);
    return root;
}

static void check_rejected(const std::string &req, const char *what, int line) {
    std::string out;
    std::string error;
    const bool ok = rasat::translate_request_anthropic(req, out, error);
    check_impl(!ok, what, line);
    check_impl(!error.empty(), "hata metni bos degil", line);
}

static void check_default_max_tokens(const char *model, long long want, int line) {
    const std::string req = std::string("{\"model\":\"") + model +
                            "\",\"messages\":[{\"role\":\"user\",\"content\":\"selam\"}]}";
    cJSON *root = translate_or_report(req, "varsayilan max_tokens cevirisi", line);
    if (root == 0)
        return;
    check_int(jnum(root, "max_tokens"), want, "max_tokens", line);
    cJSON_Delete(root);
}

#define CHECK_MAX(model, want) check_default_max_tokens((model), (want), __LINE__)
#define TRANSLATE(req) translate_or_report((req), "istek cevirisi", __LINE__)
#define REJECTED(req) check_rejected((req), "istek reddedilmeli", __LINE__)

static void test_request_multi_turn() {
    const char *req = R"json({
  "model": "claude-sonnet-4-5-20250929",
  "messages": [
    {"role": "system", "content": "Sen Rasat'sin."},
    {"role": "system", "content": "Kisa yanit ver."},
    {"role": "user", "content": "Dosyayi oku"},
    {"role": "assistant", "content": null, "reasoning_content": "dusunce",
     "tool_calls": [
       {"id": "call_1", "type": "function",
        "function": {"name": "read_file", "arguments": "{\"path\":\"notlar/ozet.txt\"}"}},
       {"id": "call.2", "type": "function", "function": {"name": "terminal", "arguments": ""}}
     ]},
    {"role": "tool", "tool_call_id": "call_1", "content": "dosya icerigi"},
    {"role": "tool", "tool_call_id": "call.2", "content": ""},
    {"role": "assistant", "content": "Tamam"},
    {"role": "user", "content": "Devam"}
  ],
  "tools": [
    {"type": "function", "function": {"name": "read_file", "description": "Dosya okur",
      "parameters": {"type": "object", "properties": {"path": {"type": "string"}},
                     "required": ["path"]}}}
  ],
  "tool_choice": "auto",
  "stream": true,
  "stream_options": {"include_usage": true},
  "max_tokens": 2048,
  "temperature": 0.2
})json";

    cJSON *root = TRANSLATE(req);
    if (root == 0)
        return;

    CHECK_STR(jstr(root, "model"), "claude-sonnet-4-5-20250929");
    CHECK_STR(jstr(root, "system"), "Sen Rasat'sin.\nKisa yanit ver.");
    CHECK_INT(jnum(root, "max_tokens"), 2048);
    const cJSON *stream = jget(root, "stream");
    CHECK(stream != 0 && cJSON_IsTrue(stream));
    CHECK(jget(root, "stream_options") == 0); // atilir
    CHECK(jget(root, "reasoning_content") == 0);
    CHECK(jget(root, "tool_choice") != 0);
    CHECK_STR(jstr(jget(root, "tool_choice"), "type"), "auto");
    const cJSON *temp = jget(root, "temperature");
    CHECK(temp != 0 && cJSON_IsNumber(temp));

    const cJSON *msgs = jget(root, "messages");
    CHECK(msgs != 0 && cJSON_IsArray(msgs));
    CHECK_INT(cJSON_GetArraySize(msgs), 5);

    // 0: user metni
    const cJSON *m0 = cJSON_GetArrayItem(msgs, 0);
    CHECK_STR(jstr(m0, "role"), "user");
    const cJSON *c0 = jget(m0, "content");
    CHECK(c0 != 0 && cJSON_IsArray(c0) && cJSON_GetArraySize(c0) == 1);
    CHECK_STR(jstr(cJSON_GetArrayItem(c0, 0), "type"), "text");
    CHECK_STR(jstr(cJSON_GetArrayItem(c0, 0), "text"), "Dosyayi oku");

    // 1: assistant — yalniz iki tool_use blogu (reasoning_content dusuruldu)
    const cJSON *m1 = cJSON_GetArrayItem(msgs, 1);
    CHECK_STR(jstr(m1, "role"), "assistant");
    const cJSON *c1 = jget(m1, "content");
    CHECK(c1 != 0 && cJSON_IsArray(c1));
    CHECK_INT(cJSON_GetArraySize(c1), 2);
    const cJSON *u0 = cJSON_GetArrayItem(c1, 0);
    CHECK_STR(jstr(u0, "type"), "tool_use");
    CHECK_STR(jstr(u0, "id"), "call_1");
    CHECK_STR(jstr(u0, "name"), "read_file");
    const cJSON *in0 = jget(u0, "input");
    CHECK(in0 != 0 && cJSON_IsObject(in0));
    CHECK_STR(jstr(in0, "path"), "notlar/ozet.txt");
    const cJSON *u1 = cJSON_GetArrayItem(c1, 1);
    CHECK_STR(jstr(u1, "type"), "tool_use");
    CHECK_STR(jstr(u1, "id"), "call_2"); // "call.2" -> "call_2" (Anthropic id kurali)
    CHECK_STR(jstr(u1, "name"), "terminal");
    const cJSON *in1 = jget(u1, "input");
    CHECK(in1 != 0 && cJSON_IsObject(in1));
    CHECK_INT(cJSON_GetArraySize(in1), 0); // bos arguments -> {}

    // 2: iki tool sonucu TEK user mesajinda, tool_result bloklari olarak
    const cJSON *m2 = cJSON_GetArrayItem(msgs, 2);
    CHECK_STR(jstr(m2, "role"), "user");
    const cJSON *c2 = jget(m2, "content");
    CHECK(c2 != 0 && cJSON_IsArray(c2));
    CHECK_INT(cJSON_GetArraySize(c2), 2);
    const cJSON *r0 = cJSON_GetArrayItem(c2, 0);
    CHECK_STR(jstr(r0, "type"), "tool_result");
    CHECK_STR(jstr(r0, "tool_use_id"), "call_1");
    CHECK_STR(jstr(r0, "content"), "dosya icerigi");
    const cJSON *r1 = cJSON_GetArrayItem(c2, 1);
    CHECK_STR(jstr(r1, "type"), "tool_result");
    CHECK_STR(jstr(r1, "tool_use_id"), "call_2");
    CHECK_STR(jstr(r1, "content"), "(no output)");

    // 3-4: assistant + user metni
    const cJSON *m3 = cJSON_GetArrayItem(msgs, 3);
    CHECK_STR(jstr(m3, "role"), "assistant");
    CHECK_STR(jstr(cJSON_GetArrayItem(jget(m3, "content"), 0), "text"), "Tamam");
    const cJSON *m4 = cJSON_GetArrayItem(msgs, 4);
    CHECK_STR(jstr(m4, "role"), "user");
    CHECK_STR(jstr(cJSON_GetArrayItem(jget(m4, "content"), 0), "text"), "Devam");

    // tools -> {name, description, input_schema}
    const cJSON *tools = jget(root, "tools");
    CHECK(tools != 0 && cJSON_IsArray(tools) && cJSON_GetArraySize(tools) == 1);
    const cJSON *tool0 = cJSON_GetArrayItem(tools, 0);
    CHECK_STR(jstr(tool0, "name"), "read_file");
    CHECK_STR(jstr(tool0, "description"), "Dosya okur");
    CHECK(jget(tool0, "function") == 0);
    const cJSON *schema = jget(tool0, "input_schema");
    CHECK(schema != 0 && cJSON_IsObject(schema));
    const cJSON *props = jget(schema, "properties");
    CHECK(props != 0 && cJSON_IsObject(props));
    CHECK_STR(jstr(jget(props, "path"), "type"), "string");

    cJSON_Delete(root);
}

static void test_request_tool_choice_function() {
    const char *req = R"json({
  "model": "claude-3-5-haiku-20241022",
  "messages": [{"role": "user", "content": "x"}],
  "tools": [{"type": "function", "function": {"name": "read_file", "parameters": {}}}],
  "tool_choice": {"type": "function", "function": {"name": "read_file"}}
})json";
    cJSON *root = TRANSLATE(req);
    if (root == 0)
        return;
    CHECK_STR(jstr(jget(root, "tool_choice"), "type"), "tool");
    CHECK_STR(jstr(jget(root, "tool_choice"), "name"), "read_file");
    CHECK_INT(jnum(root, "max_tokens"), 8192); // claude-3-5-haiku tablosu
    const cJSON *tools = jget(root, "tools");
    const cJSON *schema = jget(cJSON_GetArrayItem(tools, 0), "input_schema");
    CHECK(schema != 0 && cJSON_IsObject(schema));
    cJSON_Delete(root);
}

static void test_request_default_max_tokens() {
    CHECK_MAX("claude-3-5-sonnet-20241022", 8192);
    CHECK_MAX("claude-3-opus-20240229", 4096);
    CHECK_MAX("claude-sonnet-4-5-20250929", 64000);
    CHECK_MAX("claude-opus-4-7", 128000);
    CHECK_MAX("minimax-m2", 131072);
    CHECK_MAX("qwen3-coder-plus", 65536);
    CHECK_MAX("gelecekteki-bir-model", 128000);
}

static void test_request_blank_messages() {
    const char *req = R"json({
  "model": "claude-sonnet-4-5",
  "messages": [
    {"role": "user", "content": "   "},
    {"role": "assistant", "content": ""}
  ]
})json";
    cJSON *root = TRANSLATE(req);
    if (root == 0)
        return;
    const cJSON *msgs = jget(root, "messages");
    const cJSON *m0 = cJSON_GetArrayItem(msgs, 0);
    CHECK_STR(jstr(cJSON_GetArrayItem(jget(m0, "content"), 0), "text"), "(empty message)");
    const cJSON *m1 = cJSON_GetArrayItem(msgs, 1);
    CHECK_STR(jstr(cJSON_GetArrayItem(jget(m1, "content"), 0), "text"), "(empty)");
    cJSON_Delete(root);
}

static void test_request_rejections() {
    // Bozuk arac argumani (gecerli JSON nesnesi degil).
    REJECTED(R"json({"model":"m","messages":[
      {"role":"assistant","content":null,"tool_calls":[
        {"id":"c1","type":"function","function":{"name":"read_file","arguments":"{bozuk"}}]},
      {"role":"user","content":"x"}]})json");

    // Arguman bir dizi (nesne sart).
    REJECTED(R"json({"model":"m","messages":[
      {"role":"assistant","content":null,"tool_calls":[
        {"id":"c1","type":"function","function":{"name":"read_file","arguments":"[1,2]"}}]},
      {"role":"user","content":"x"}]})json");

    // Yinelenen arac adi (Anthropic 400 verir).
    REJECTED(R"json({"model":"m","messages":[{"role":"user","content":"x"}],
      "tools":[{"type":"function","function":{"name":"a","parameters":{}}},
               {"type":"function","function":{"name":"a","parameters":{}}}]})json");

    // Gorsel / cok parcali icerik desteklenmiyor.
    REJECTED(R"json({"model":"m","messages":[
      {"role":"user","content":[{"type":"text","text":"bak"},
        {"type":"image_url","image_url":{"url":"data:image/png;base64,AA"}}]}]})json");

    // Bilinmeyen rol.
    REJECTED(R"json({"model":"m","messages":[{"role":"developer","content":"x"}]})json");

    // tool mesajinda tool_call_id yok.
    REJECTED(R"json({"model":"m","messages":[{"role":"tool","content":"x"}]})json");

    // Gecersiz max_tokens.
    REJECTED(R"json({"model":"m","messages":[{"role":"user","content":"x"}],"max_tokens":0})json");
    REJECTED(R"json({"model":"m","messages":[{"role":"user","content":"x"}],"max_tokens":1.5})json");

    // Bozuk istek JSON'u.
    REJECTED("{bozuk");

    // Model yok.
    REJECTED(R"json({"messages":[{"role":"user","content":"x"}]})json");
}

// ---------------------------------------------------------------- akis cevirisi

static void test_stream_text() {
    Run r;
    CHECK(r.feed(fx("text.sse")));
    CHECK(!r.tr().failed());
    r.end();

    CHECK_STR(r.acc().content(), "Merhaba dünya, hazırım.");
    CHECK_STR(r.acc().reasoning(), "");
    CHECK_STR(r.acc().finish_reason(), "stop");
    CHECK(!r.acc().truncated());
    CHECK(!r.acc().rejected());
    CHECK(r.acc().saw_done());
    CHECK(r.acc().usage().present);
    CHECK_INT(r.acc().usage().prompt_tokens, 27);
    CHECK_INT(r.acc().usage().completion_tokens, 14);
    CHECK_INT(r.acc().usage().total_tokens, 41);
    CHECK_INT(count_substr(r.sse(), "data: [DONE]"), 1);
    CHECK_INT(count_substr(r.sse(), "\"finish_reason\":\"stop\""), 1);
    CHECK_INT(r.acc().parse_errors(), 0);
}

static void test_stream_text_split() {
    const std::string bytes = fx("text.sse");
    for (unsigned seed = 1; seed <= 3; ++seed) {
        Run r;
        r.feed_split(bytes, seed * 7919u);
        r.end();
        CHECK_STR(r.acc().content(), "Merhaba dünya, hazırım.");
        CHECK_STR(r.acc().finish_reason(), "stop");
        CHECK(!r.acc().rejected());
        CHECK_INT(r.acc().parse_errors(), 0);
        CHECK(r.acc().saw_done());
    }
}

static void test_stream_tools() {
    Run r;
    CHECK(r.feed(fx("tools.sse")));
    CHECK(!r.tr().failed());
    r.end();

    CHECK_STR(r.acc().content(), "Bir bakayım.");
    CHECK_STR(r.acc().finish_reason(), "tool_calls");
    CHECK(!r.acc().rejected());
    CHECK(!r.acc().truncated());

    const std::vector<rasat::ToolCallAccum> calls = r.acc().tool_calls();
    CHECK_INT(calls.size(), 2);
    if (calls.size() != 2)
        return;
    CHECK_STR(calls[0].id, "toolu_01AbCdEfGh");
    CHECK_STR(calls[0].name, "read_file");
    CHECK_STR(calls[0].arguments, "{\"path\":\"notlar/ozet.txt\"}");
    CHECK_STR(calls[1].id, "toolu_02IjKlMnOp");
    CHECK_STR(calls[1].name, "terminal");
    CHECK_STR(calls[1].arguments, "{\"command\":\"dir\"}");
    CHECK_INT(calls[0].index, 0);
    CHECK_INT(calls[1].index, 1);

    const std::vector<rasat::ToolCallAccum> live = r.acc().executable_tool_calls();
    CHECK_INT(live.size(), 2);
}

static void test_stream_tools_split() {
    const std::string bytes = fx("tools.sse");
    for (unsigned seed = 1; seed <= 3; ++seed) {
        Run r;
        r.feed_split(bytes, seed * 104729u);
        r.end();
        const std::vector<rasat::ToolCallAccum> calls = r.acc().tool_calls();
        CHECK_INT(calls.size(), 2);
        if (calls.size() != 2)
            continue;
        CHECK_STR(calls[0].arguments, "{\"path\":\"notlar/ozet.txt\"}");
        CHECK_STR(calls[1].arguments, "{\"command\":\"dir\"}");
        CHECK_STR(r.acc().finish_reason(), "tool_calls");
        CHECK(!r.acc().rejected());
    }
}

static void test_stream_thinking() {
    Run r;
    CHECK(r.feed(fx("thinking.sse")));
    r.end();

    CHECK_STR(r.acc().reasoning(), "Önce dosyaya bakmalıyım.");
    CHECK_STR(r.acc().content(), "Dosyayı okuyorum.");
    CHECK_STR(r.acc().finish_reason(), "stop");
    CHECK(!r.acc().rejected());
    // signature_delta yok sayilir; ciktida imza tasinmaz.
    CHECK(count_substr(r.sse(), "signature") == 0);
}

static void test_stream_max_tokens() {
    Run r;
    const std::string s = msg_start("15") +
                          ev("content_block_start",
                             "{\"type\":\"content_block_start\",\"index\":0,\"content_block\":"
                             "{\"type\":\"text\",\"text\":\"\"}}") +
                          ev("content_block_delta",
                             "{\"type\":\"content_block_delta\",\"index\":0,\"delta\":"
                             "{\"type\":\"text_delta\",\"text\":\"Uzun yanit\"}}") +
                          ev("message_delta",
                             "{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"max_tokens\","
                             "\"stop_sequence\":null},\"usage\":{\"output_tokens\":8}}") +
                          ev("message_stop", "{\"type\":\"message_stop\"}");
    CHECK(r.feed(s));
    r.end();

    CHECK_STR(r.acc().content(), "Uzun yanit");
    CHECK_STR(r.acc().finish_reason(), "length");
    CHECK(r.acc().truncated());
    CHECK(r.acc().rejected());
    CHECK_INT(r.acc().executable_tool_calls().size(), 0);
}

static void test_stream_error_event() {
    Run r;
    CHECK(!r.feed(fx("error.sse")));
    CHECK(r.tr().failed());
    CHECK_STR(r.tr().error(), "Overloaded");
    r.end();

    CHECK_STR(r.acc().error(), "Overloaded");
    CHECK(r.acc().rejected());
    CHECK_STR(r.acc().finish_reason(), "");
    CHECK(!r.acc().saw_done());
}

static void test_stream_cut() {
    Run r;
    CHECK(r.feed(fx("cut.sse")));
    CHECK(!r.tr().failed());
    r.end();

    CHECK_STR(r.acc().content(), "Yarım kalan yanıt");
    CHECK_STR(r.acc().finish_reason(), "");
    CHECK(r.acc().truncated());
    CHECK(!r.acc().saw_done());
    CHECK_INT(count_substr(r.sse(), "finish_reason\":\""), 0);
    CHECK_INT(count_substr(r.sse(), "data: [DONE]"), 0);
}

static void test_stream_unknown_event_ignored() {
    Run r;
    const std::string s = msg_start("4") +
                          ev("some_future_event", "{\"type\":\"future_thing\",\"x\":1}") +
                          ev("content_block_start",
                             "{\"type\":\"content_block_start\",\"index\":0,\"content_block\":"
                             "{\"type\":\"text\",\"text\":\"\"}}") +
                          ev("content_block_delta",
                             "{\"type\":\"content_block_delta\",\"index\":0,\"delta\":"
                             "{\"type\":\"text_delta\",\"text\":\"tamam\"}}") +
                          ev("content_block_delta",
                             "{\"type\":\"content_block_delta\",\"index\":0,\"delta\":"
                             "{\"type\":\"gelecek_delta_turu\",\"y\":2}}") +
                          ev("message_delta",
                             "{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"},"
                             "\"usage\":{\"output_tokens\":3}}") +
                          ev("message_stop", "{\"type\":\"message_stop\"}");
    CHECK(r.feed(s));
    r.end();

    CHECK(!r.tr().failed());
    CHECK_STR(r.acc().content(), "tamam");
    CHECK_STR(r.acc().finish_reason(), "stop");
    CHECK(r.acc().saw_done());
    CHECK(!r.acc().rejected());
}

static void test_stream_broken_json() {
    Run r;
    const std::string s = msg_start("4") + ev("content_block_delta", "{\"type\":");
    CHECK(!r.feed(s));
    CHECK(r.tr().failed());
    CHECK(r.tr().error().find("bozuk") != std::string::npos);
    r.end();

    CHECK(r.acc().rejected());
    CHECK_STR(r.acc().finish_reason(), "");
}

static void test_stream_unknown_stop_reason() {
    Run r;
    const std::string s = msg_start("4") +
                          ev("message_delta",
                             "{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"pause_turn\"},"
                             "\"usage\":{\"output_tokens\":3}}");
    CHECK(!r.feed(s));
    CHECK(r.tr().failed());
    CHECK(r.tr().error().find("pause_turn") != std::string::npos);
    r.end();

    CHECK(r.acc().rejected());
    CHECK_STR(r.acc().finish_reason(), "");
}

static void test_stream_oversize_event() {
    Run r;
    std::string big = "event: content_block_delta\ndata: {\"type\":\"content_block_delta\","
                      "\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"";
    big.append(1024 * 1024, 'a');
    big += "\"}}\n\n";
    CHECK(!r.feed(big));
    CHECK(r.tr().failed());
    CHECK(r.tr().error().find("sinir") != std::string::npos);
    r.end();
    CHECK(r.acc().rejected());
}

static void test_stream_end_idempotent() {
    Run r;
    CHECK(r.feed(fx("text.sse")));
    r.end();
    r.end();
    CHECK_INT(count_substr(r.sse(), "data: [DONE]"), 1);
    CHECK_STR(r.acc().finish_reason(), "stop");
    CHECK(!r.acc().rejected());
}

static void test_stream_tool_without_block() {
    // input_json_delta, taninmayan bir blok index'ine gelirse fail-closed.
    Run r;
    const std::string s = msg_start("4") +
                          ev("content_block_delta",
                             "{\"type\":\"content_block_delta\",\"index\":7,\"delta\":"
                             "{\"type\":\"input_json_delta\",\"partial_json\":\"{}\"}}");
    CHECK(!r.feed(s));
    CHECK(r.tr().failed());
    CHECK(!r.tr().error().empty());
    r.end();
}

// v0.1: dusunme seviyesi Anthropic kablosunda UYGULANMAZ (gerekce:
// wire_anthropic.cpp basindaki karar). Alan bilinmeyen alan gibi atilir; govdede
// thinking/output_config uretilmez ve istek, alan yokmus gibi birebir aynidir.
static void test_request_reasoning_effort_ignored() {
    const char *with_effort =
        "{\"model\":\"claude-sonnet-4-6\",\"reasoning_effort\":\"high\",\"messages\":"
        "[{\"role\":\"user\",\"content\":\"selam\"}]}";
    const char *plain =
        "{\"model\":\"claude-sonnet-4-6\",\"messages\":[{\"role\":\"user\",\"content\":\"selam\"}]}";

    cJSON *root = TRANSLATE(with_effort);
    CHECK(root != 0);
    CHECK(jget(root, "reasoning_effort") == 0);
    CHECK(jget(root, "thinking") == 0);
    CHECK(jget(root, "output_config") == 0);
    cJSON_Delete(root);

    std::string a;
    std::string b;
    std::string error;
    CHECK(rasat::translate_request_anthropic(with_effort, a, error));
    CHECK(rasat::translate_request_anthropic(plain, b, error));
    CHECK_STR(a, b);
}

} // namespace

int main() {
    test_request_multi_turn();
    test_request_tool_choice_function();
    test_request_default_max_tokens();
    test_request_blank_messages();
    test_request_rejections();
    test_request_reasoning_effort_ignored();

    test_stream_text();
    test_stream_text_split();
    test_stream_tools();
    test_stream_tools_split();
    test_stream_thinking();
    test_stream_max_tokens();
    test_stream_error_event();
    test_stream_cut();
    test_stream_unknown_event_ignored();
    test_stream_broken_json();
    test_stream_unknown_stop_reason();
    test_stream_oversize_event();
    test_stream_end_idempotent();
    test_stream_tool_without_block();

    std::printf("%d/%d PASS\n", g_checks - g_fail, g_checks);
    return g_fail == 0 ? 0 : 1;
}
