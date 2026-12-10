// rasat::translate_request_responses + make_responses_stream_translator birim testleri.
// Harici test kutuphanesi yok; kucuk CHECK makrolari kullanilir.
// Basarisizlikta exit 1, sonunda "N/N PASS" yazar.
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

#include "cJSON.h"
#include "../src/core/sse.h"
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

static void check_num(double got, double want, const char *what, int line) {
    ++g_checks;
    if (std::fabs(got - want) > 1e-9) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n  beklenen: %f\n  gelen  : %f\n", line, what, want, got);
    }
}

#define CHECK(x) check_impl((x), #x, __LINE__)
#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)
#define CHECK_INT(got, want) check_int((long long)(got), (long long)(want), #got, __LINE__)
#define CHECK_NUM(got, want) check_num((got), (want), #got, __LINE__)

namespace {

// --- JSON yardimcilari -----------------------------------------------------

struct JsonDoc {
    cJSON *root = 0;
    ~JsonDoc() {
        if (root != 0)
            cJSON_Delete(root);
    }
};

bool parse_json(const std::string &text, JsonDoc &doc) {
    doc.root = cJSON_Parse(text.c_str());
    return doc.root != 0;
}

const cJSON *J(const cJSON *o, const char *name) {
    if (o == 0 || !cJSON_IsObject(o))
        return 0;
    return cJSON_GetObjectItemCaseSensitive(o, name);
}

const cJSON *JI(const cJSON *a, int i) {
    if (a == 0 || !cJSON_IsArray(a))
        return 0;
    return cJSON_GetArrayItem(a, i);
}

std::string S(const cJSON *o, const char *name) {
    const cJSON *it = J(o, name);
    if (it == 0 || !cJSON_IsString(it) || it->valuestring == 0)
        return std::string();
    return std::string(it->valuestring);
}

long long I(const cJSON *o, const char *name) {
    const cJSON *it = J(o, name);
    if (it == 0 || !cJSON_IsNumber(it))
        return -1;
    return (long long)cJSON_GetNumberValue(it);
}

int count_of(const std::string &hay, const std::string &needle) {
    int n = 0;
    size_t p = 0;
    while ((p = hay.find(needle, p)) != std::string::npos) {
        ++n;
        p += needle.size();
    }
    return n;
}

// --- akis yardimcilari -----------------------------------------------------

std::string ev(const std::string &type, const std::string &json) {
    return "event: " + type + "\ndata: " + json + "\n\n";
}

struct Translation {
    std::string chat_sse;
    bool failed = false;
    std::string error;
    bool feed_ok = true;
};

unsigned g_seed = 1;

unsigned next_rand() {
    g_seed = g_seed * 1664525u + 1013904223u;
    return (g_seed >> 9) & 0x7fffffffu;
}

Translation run_stream(const std::string &target, unsigned seed, bool random_split) {
    Translation r;
    std::unique_ptr<rasat::StreamTranslator> tr = rasat::make_responses_stream_translator();
    rasat::BodySink sink = [&r](const char *data, size_t len) {
        r.chat_sse.append(data, len);
        return true;
    };
    if (!random_split) {
        r.feed_ok = tr->feed(target.data(), target.size(), sink);
    } else {
        g_seed = seed;
        size_t pos = 0;
        while (pos < target.size()) {
            size_t n = 1 + (next_rand() % 7);
            if (n > target.size() - pos)
                n = target.size() - pos;
            if (!tr->feed(target.data() + pos, n, sink)) {
                r.feed_ok = false;
                break;
            }
            pos += n;
        }
    }
    tr->end(sink);
    r.failed = tr->failed();
    r.error = tr->error();
    return r;
}

Translation run_stream(const std::string &target) { return run_stream(target, 1, false); }

void accumulate(const std::string &chat_sse, rasat::StreamAccumulator &acc) {
    acc.feed(chat_sse);
    acc.end();
}

bool read_fixture(const char *name, std::string &out) {
    const char *prefixes[] = {"tests/fixtures/wire/responses/", "../tests/fixtures/wire/responses/",
                              "../../tests/fixtures/wire/responses/",
                              "../../../tests/fixtures/wire/responses/"};
    for (int i = 0; i < 4; ++i) {
        const std::string path = std::string(prefixes[i]) + name;
        FILE *f = std::fopen(path.c_str(), "rb");
        if (f == 0)
            continue;
        out.clear();
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
            out.append(buf, n);
        std::fclose(f);
        return true;
    }
    return false;
}

// --- istek testleri --------------------------------------------------------

void test_request_basic() {
    const char *req = R"J({
      "model": "gpt-5.4",
      "messages": [
        {"role": "system", "content": "Sen Rasat'sin."},
        {"role": "system", "content": "Kisa cevap ver."},
        {"role": "user", "content": "Merhaba"}
      ],
      "tools": [
        {"type": "function",
         "function": {"name": "read_file", "description": "Dosya okur",
                      "parameters": {"type": "object", "properties": {"path": {"type": "string"}}},
                      "strict": true}}
      ],
      "tool_choice": "auto",
      "stream": true,
      "stream_options": {"include_usage": true},
      "max_tokens": 256,
      "temperature": 0.2
    })J";

    std::string out, error;
    CHECK(rasat::translate_request_responses(req, out, error));
    CHECK_STR(error, "");

    JsonDoc doc;
    CHECK(parse_json(out, doc));
    CHECK_STR(S(doc.root, "model"), "gpt-5.4");
    CHECK_STR(S(doc.root, "instructions"), "Sen Rasat'sin.\n\nKisa cevap ver.");
    CHECK(count_of(out, "\"max_tokens\"") == 0);
    CHECK(J(doc.root, "stream_options") == 0);
    CHECK(cJSON_IsTrue(J(doc.root, "stream")) != 0);
    CHECK(cJSON_IsFalse(J(doc.root, "store")) != 0);

    const cJSON *input = J(doc.root, "input");
    CHECK(cJSON_IsArray(input) != 0);
    CHECK_INT(cJSON_GetArraySize(input), 1);
    const cJSON *m0 = JI(input, 0);
    CHECK_STR(S(m0, "type"), "message");
    CHECK_STR(S(m0, "role"), "user");
    const cJSON *content = J(m0, "content");
    CHECK_INT(cJSON_GetArraySize(content), 1);
    CHECK_STR(S(JI(content, 0), "type"), "input_text");
    CHECK_STR(S(JI(content, 0), "text"), "Merhaba");

    const cJSON *tools = J(doc.root, "tools");
    CHECK_INT(cJSON_GetArraySize(tools), 1);
    const cJSON *t0 = JI(tools, 0);
    CHECK_STR(S(t0, "type"), "function");
    CHECK_STR(S(t0, "name"), "read_file");
    CHECK_STR(S(t0, "description"), "Dosya okur");
    CHECK(J(t0, "function") == 0); // ic ice function yok
    CHECK(cJSON_IsTrue(J(t0, "strict")) != 0);
    CHECK_STR(S(J(t0, "parameters"), "type"), "object");

    CHECK_STR(S(doc.root, "tool_choice"), "auto");
    CHECK(cJSON_IsTrue(J(doc.root, "parallel_tool_calls")) != 0);
    CHECK_INT(I(doc.root, "max_output_tokens"), 256);
    CHECK_NUM(cJSON_GetNumberValue(J(doc.root, "temperature")), 0.2);
    CHECK(cJSON_IsArray(J(doc.root, "include")) != 0);
    CHECK_INT(cJSON_GetArraySize(J(doc.root, "include")), 0);
}

void test_request_tool_history() {
    const char *req = R"J({
      "model": "muse-spark",
      "messages": [
        {"role": "system", "content": "sys"},
        {"role": "user", "content": "liste"},
        {"role": "assistant", "content": null, "reasoning_content": "gizli dusunme",
         "tool_calls": [
           {"id": "call_1", "type": "function", "function": {"name": "list_dir", "arguments": ""}},
           {"id": "call_2", "type": "function",
            "function": {"name": "read_file", "arguments": "{\"path\":\"a.txt\"}"}}
         ]},
        {"role": "tool", "tool_call_id": "call_1", "content": "a.txt\nb.txt"},
        {"role": "tool", "tool_call_id": "call_2", "content": "icerik"},
        {"role": "user", "content": "devam"}
      ]
    })J";

    std::string out, error;
    CHECK(rasat::translate_request_responses(req, out, error));
    CHECK_STR(error, "");
    // reasoning_content hedef govdeye hicbir bicimde sizmaz.
    CHECK(count_of(out, "reasoning_content") == 0);
    CHECK(count_of(out, "gizli dusunme") == 0);
    // Araclar yokken bu uc alan gonderilmez.
    CHECK(count_of(out, "\"tools\"") == 0);
    CHECK(count_of(out, "tool_choice") == 0);
    CHECK(count_of(out, "parallel_tool_calls") == 0);

    JsonDoc doc;
    CHECK(parse_json(out, doc));
    const cJSON *input = J(doc.root, "input");
    CHECK_INT(cJSON_GetArraySize(input), 6);

    const cJSON *it0 = JI(input, 0);
    CHECK_STR(S(it0, "type"), "message");
    CHECK_STR(S(it0, "role"), "user");
    CHECK_STR(S(JI(J(it0, "content"), 0), "text"), "liste");

    const cJSON *fc1 = JI(input, 1);
    CHECK_STR(S(fc1, "type"), "function_call");
    CHECK_STR(S(fc1, "call_id"), "call_1");
    CHECK_STR(S(fc1, "name"), "list_dir");
    CHECK_STR(S(fc1, "arguments"), "{}"); // bos arguments "{}" olur

    const cJSON *fc2 = JI(input, 2);
    CHECK_STR(S(fc2, "type"), "function_call");
    CHECK_STR(S(fc2, "call_id"), "call_2");
    CHECK_STR(S(fc2, "arguments"), "{\"path\":\"a.txt\"}");

    const cJSON *o1 = JI(input, 3);
    CHECK_STR(S(o1, "type"), "function_call_output");
    CHECK_STR(S(o1, "call_id"), "call_1");
    CHECK_STR(S(o1, "output"), "a.txt\nb.txt");

    const cJSON *o2 = JI(input, 4);
    CHECK_STR(S(o2, "call_id"), "call_2");
    CHECK_STR(S(o2, "output"), "icerik");

    const cJSON *it5 = JI(input, 5);
    CHECK_STR(S(it5, "role"), "user");
    CHECK_STR(S(JI(J(it5, "content"), 0), "text"), "devam");
}

void test_request_no_system_no_tools() {
    const char *req = R"J({"model":"grok-4","messages":[{"role":"user","content":"selam"}]})J";
    std::string out, error;
    CHECK(rasat::translate_request_responses(req, out, error));
    JsonDoc doc;
    CHECK(parse_json(out, doc));
    CHECK(J(doc.root, "instructions") == 0);
    CHECK(J(doc.root, "tools") == 0);
    CHECK(J(doc.root, "tool_choice") == 0);
    CHECK(J(doc.root, "parallel_tool_calls") == 0);
    CHECK(cJSON_IsTrue(J(doc.root, "stream")) != 0);
}

void test_request_rejects() {
    struct Case {
        const char *json;
        const char *needle;
    };
    const Case cases[] = {
        {"bozuk json", "gecerli JSON"},
        {"", "bos"},
        {R"J({"model":"m","messages":[]})J", "cevrilecek mesaj"},
        {R"J({"messages":[{"role":"user","content":"x"}]})J", "model"},
        {R"J({"model":"m","messages":[{"role":"boss","content":"x"}]})J", "desteklenmiyor"},
        {R"J({"model":"m","messages":[{"role":"tool","content":"x"}]})J", "tool_call_id"},
        {R"J({"model":"m","messages":[{"role":"tool","tool_call_id":"c","content":42}]})J",
         "content metin"},
        {R"J({"model":"m","messages":[{"role":"assistant","content":5}]})J", "content metin"},
        {R"J({"model":"m","messages":[{"role":"user","content":"x"}],"max_tokens":"cok"})J",
         "max_tokens"},
        {R"J({"model":"m","messages":[{"role":"user","content":"x"}],"temperature":"sicak"})J",
         "temperature"},
        {R"J({"model":"m","messages":[{"role":"user","content":"x"}],"tool_choice":"none"})J",
         "tool_choice"},
        {R"J({"model":"m","messages":[{"role":"user","content":"x"}] "tools":[]})J", "gecerli JSON"},
        {R"J({"model":"m\u0000","messages":[{"role":"user","content":"x"}]})J", "NUL"},
        {R"J({"model":"m","messages":[{"role":"assistant","content":null,"tool_calls":[{"type":"function","function":{"name":"t","arguments":"{}"}}]}]})J",
         "tool_calls.id"},
        {R"J({"model":"m","messages":[{"role":"user","content":"x"}],"tools":[{"type":"web_search"}]})J",
         "type yalniz"},
    };
    const int n = (int)(sizeof(cases) / sizeof(cases[0]));
    for (int i = 0; i < n; ++i) {
        std::string out, error;
        const bool ok = rasat::translate_request_responses(cases[i].json, out, error);
        CHECK(!ok);
        CHECK(!error.empty());
        CHECK(error.find(cases[i].needle) != std::string::npos);
        CHECK(out.empty());
    }
}

// --- akis testleri ---------------------------------------------------------

void test_stream_text_fixture() {
    std::string target;
    CHECK(read_fixture("text.sse", target));
    const Translation r = run_stream(target);
    CHECK(!r.failed);
    CHECK_STR(r.error, "");
    CHECK(count_of(r.chat_sse, "\"finish_reason\":\"stop\"") == 1);
    CHECK(r.chat_sse.size() > 6);
    CHECK_STR(r.chat_sse.substr(r.chat_sse.size() - 14), "data: [DONE]\n\n");

    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK_STR(acc.content(), "Merhaba dunya!");
    CHECK_STR(acc.finish_reason(), "stop");
    CHECK(acc.complete());
    CHECK(!acc.truncated());
    CHECK(!acc.rejected());
    CHECK(acc.saw_done());
    CHECK(acc.usage().present);
    CHECK_INT(acc.usage().prompt_tokens, 21);
    CHECK_INT(acc.usage().completion_tokens, 9);
    CHECK_INT(acc.usage().total_tokens, 30);
}

void test_stream_split_feed_is_stable() {
    std::string target;
    CHECK(read_fixture("text.sse", target));
    const std::string baseline = run_stream(target, 1, false).chat_sse;
    CHECK(!baseline.empty());
    for (unsigned seed = 1; seed <= 25; ++seed) {
        const Translation r = run_stream(target, seed, true);
        CHECK(!r.failed);
        CHECK(r.feed_ok);
        CHECK(r.chat_sse == baseline);
    }
}

void test_stream_tool_parallel_fixture() {
    std::string target;
    CHECK(read_fixture("tool_parallel.sse", target));
    const Translation r = run_stream(target);
    CHECK(!r.failed);
    CHECK(count_of(r.chat_sse, "\"finish_reason\":\"tool_calls\"") == 1);

    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK(!acc.rejected());
    CHECK_STR(acc.finish_reason(), "tool_calls");
    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 2);
    if (calls.size() == 2) {
        CHECK_INT(calls[0].index, 0);
        CHECK_STR(calls[0].id, "call_a");
        CHECK_STR(calls[0].name, "read_file");
        CHECK_STR(calls[0].arguments, "{\"path\":\"a.txt\"}");
        CHECK_INT(calls[1].index, 1);
        CHECK_STR(calls[1].id, "call_b");
        CHECK_STR(calls[1].name, "list_dir");
        CHECK_STR(calls[1].arguments, "{\"dir\":\".\"}");
    }
    const std::vector<rasat::ToolCallAccum> runnable = acc.executable_tool_calls();
    CHECK_INT(runnable.size(), 2);
    CHECK(acc.usage().present);
    CHECK_INT(acc.usage().total_tokens, 60);
}

void test_stream_tool_slot_matching() {
    const std::string target =
        ev("response.output_item.added",
           R"J({"type":"response.output_item.added","output_index":3,"item":{"id":"fc_x","type":"function_call","call_id":"call_x","name":"t","arguments":""}})J") +
        // item_id yok: output_index ile eslesir
        ev("response.function_call_arguments.delta",
           R"J({"type":"response.function_call_arguments.delta","output_index":3,"delta":"{\"a\":1}"})J") +
        // hicbir cagriya uymayan parca yok sayilir
        ev("response.function_call_arguments.delta",
           R"J({"type":"response.function_call_arguments.delta","item_id":"yok","output_index":9,"delta":"{\"b\":2}"})J") +
        ev("response.completed",
           R"J({"type":"response.completed","response":{"status":"completed"}})J");

    const Translation r = run_stream(target);
    CHECK(!r.failed);
    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 1);
    if (!calls.empty()) {
        CHECK_STR(calls[0].id, "call_x");
        CHECK_STR(calls[0].arguments, "{\"a\":1}");
    }
    CHECK_STR(acc.finish_reason(), "tool_calls");
}

void test_stream_tool_call_cap() {
    // r27-O2: 64 tavan; bos kimlikli ogeler de sayilir.
    std::string target;
    for (int i = 0; i < 65; ++i) {
        const std::string id = (i % 2 == 0) ? ("fc_" + std::to_string(i)) : std::string();
        target += ev("response.output_item.added",
                     "{\"type\":\"response.output_item.added\",\"output_index\":" +
                         std::to_string(i) + ",\"item\":{\"id\":\"" + id +
                         "\",\"type\":\"function_call\",\"call_id\":\"c" + std::to_string(i) +
                         "\",\"name\":\"t\",\"arguments\":\"\"}}");
    }
    target += ev("response.completed",
                 R"J({"type":"response.completed","response":{"status":"completed"}})J");
    const Translation r = run_stream(target);
    CHECK(r.failed);
    CHECK(count_of(r.chat_sse, "tool_call sayisi siniri asildi") == 1);

    std::string ok;
    for (int i = 0; i < 64; ++i)
        ok += ev("response.output_item.added",
                 "{\"type\":\"response.output_item.added\",\"output_index\":" + std::to_string(i) +
                     ",\"item\":{\"id\":\"fc_" + std::to_string(i) +
                     "\",\"type\":\"function_call\",\"call_id\":\"c" + std::to_string(i) +
                     "\",\"name\":\"t\",\"arguments\":\"\"}}");
    ok += ev("response.completed",
             R"J({"type":"response.completed","response":{"status":"completed"}})J");
    CHECK(!run_stream(ok).failed);
}

void test_stream_text_and_tool() {
    const std::string target =
        ev("response.output_text.delta",
           R"J({"type":"response.output_text.delta","item_id":"msg_1","output_index":0,"delta":"Once bakiyorum."})J") +
        ev("response.output_item.added",
           R"J({"type":"response.output_item.added","output_index":1,"item":{"id":"fc_1","type":"function_call","call_id":"call_1","name":"read_file","arguments":"{\"path\":\"a.txt\"}"}})J") +
        ev("response.completed",
           R"J({"type":"response.completed","response":{"status":"completed"}})J");

    const Translation r = run_stream(target);
    CHECK(!r.failed);
    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK_STR(acc.content(), "Once bakiyorum.");
    CHECK_STR(acc.finish_reason(), "tool_calls");
    const std::vector<rasat::ToolCallAccum> runnable = acc.executable_tool_calls();
    CHECK_INT(runnable.size(), 1);
    if (!runnable.empty())
        CHECK_STR(runnable[0].arguments, "{\"path\":\"a.txt\"}");
}

void test_stream_reasoning_fixture() {
    std::string target;
    CHECK(read_fixture("reasoning.sse", target));
    const Translation r = run_stream(target);
    CHECK(!r.failed);
    CHECK(count_of(r.chat_sse, "\"reasoning_content\"") == 2);

    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK_STR(acc.reasoning(), "Once dusunuyorum.");
    CHECK_STR(acc.content(), "Cevap.");
    CHECK_STR(acc.finish_reason(), "stop");
    CHECK(!acc.rejected());
}

void test_stream_incomplete_fixture() {
    std::string target;
    CHECK(read_fixture("incomplete_length.sse", target));
    const Translation r = run_stream(target);
    CHECK(!r.failed);
    CHECK(count_of(r.chat_sse, "\"finish_reason\":\"length\"") == 1);

    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK_STR(acc.finish_reason(), "length");
    CHECK_STR(acc.content(), "Kisa cevap");
    CHECK(acc.complete());
    CHECK(acc.truncated());
    CHECK(acc.rejected());
    CHECK_INT(acc.usage().total_tokens, 9);
}

void test_stream_incomplete_content_filter() {
    const std::string target =
        ev("response.incomplete",
           R"J({"type":"response.incomplete","response":{"status":"incomplete","incomplete_details":{"reason":"content_filter"}}})J");
    const Translation r = run_stream(target);
    CHECK(!r.failed);
    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK_STR(acc.finish_reason(), "content_filter");
    CHECK(acc.truncated());
}

void test_stream_failure_fixture() {
    std::string target;
    CHECK(read_fixture("failure.sse", target));
    const Translation r = run_stream(target);
    CHECK(r.failed);
    CHECK(r.error.find("kapasitesi") != std::string::npos);
    CHECK(count_of(r.chat_sse, "\"error\"") == 1);
    CHECK(count_of(r.chat_sse, "\"finish_reason\":\"") == 0);
    CHECK(count_of(r.chat_sse, "[DONE]") == 0);

    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK(acc.rejected());
    CHECK(!acc.complete());
    CHECK(acc.error().find("kapasitesi") != std::string::npos);
}

void test_stream_error_event() {
    const std::string target = ev("error", R"J({"type":"error","message":"kotu istek"})J");
    const Translation r = run_stream(target);
    CHECK(r.failed);
    CHECK(r.error.find("kotu istek") != std::string::npos);
    CHECK(count_of(r.chat_sse, "\"error\"") == 1);
    CHECK(count_of(r.chat_sse, "\"finish_reason\":\"") == 0);
}

void test_stream_broken_json() {
    const std::string target = "event: response.output_text.delta\ndata: {\"type\":\n\n";
    const Translation r = run_stream(target);
    CHECK(r.failed);
    CHECK(!r.error.empty());
    CHECK(count_of(r.chat_sse, "\"error\"") == 1);
    CHECK(count_of(r.chat_sse, "\"finish_reason\":\"") == 0);

    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK(acc.rejected());
    CHECK(!acc.complete());
}

void test_stream_nul_escape_fails() {
    const Translation r = run_stream("data: {\"type\":\"response.completed\",\"x\":\"\\u0000\"}\n\n");
    CHECK(r.failed);
    CHECK(!r.error.empty());
    CHECK(count_of(r.chat_sse, "[DONE]") == 0);
}

void test_stream_cut_without_terminal() {
    std::string target;
    CHECK(read_fixture("no_completed.sse", target));
    const Translation r = run_stream(target);
    CHECK(!r.failed);
    CHECK(count_of(r.chat_sse, "\"finish_reason\":\"") == 0);
    CHECK(count_of(r.chat_sse, "[DONE]") == 0);

    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK_STR(acc.content(), "Yarim");
    CHECK(!acc.complete());
    CHECK(acc.truncated());
    CHECK(acc.rejected());
}

void test_stream_unknown_events_ignored() {
    const std::string target =
        ev("response.created", R"J({"type":"response.created","response":{"status":"in_progress"}})J") +
        ev("response.yeni.bilinmeyen", R"J({"type":"response.yeni.bilinmeyen","x":1})J") +
        ev("response.content_part.added",
           R"J({"type":"response.content_part.added","item_id":"msg_1","content_index":0,"part":{"type":"output_text","text":""}})J") +
        ev("response.output_text.done",
           R"J({"type":"response.output_text.done","item_id":"msg_1","text":"yok sayilir"})J") +
        ev("response.output_text.delta",
           R"J({"type":"response.output_text.delta","item_id":"msg_1","output_index":0,"delta":"gozlemlendi"})J") +
        ev("response.completed", R"J({"type":"response.completed","response":{"status":"completed"}})J");

    const Translation r = run_stream(target);
    CHECK(!r.failed);
    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK_STR(acc.content(), "gozlemlendi");
    CHECK_STR(acc.finish_reason(), "stop");
}

void test_stream_event_field_fallback() {
    std::string target;
    CHECK(read_fixture("event_field.sse", target));
    const Translation r = run_stream(target);
    CHECK(!r.failed);
    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK_STR(acc.content(), "alan fallback");
    CHECK_STR(acc.finish_reason(), "stop");
    CHECK(!acc.usage().present); // usage yoksa usage parcasi uretilmez
}

void test_stream_duplicate_terminal_ignored() {
    const std::string target =
        ev("response.output_text.delta",
           R"J({"type":"response.output_text.delta","item_id":"msg_1","output_index":0,"delta":"bir"})J") +
        ev("response.completed", R"J({"type":"response.completed","response":{"status":"completed"}})J") +
        ev("response.output_text.delta",
           R"J({"type":"response.output_text.delta","item_id":"msg_1","output_index":0,"delta":"iki"})J") +
        ev("response.completed", R"J({"type":"response.completed","response":{"status":"completed"}})J");

    const Translation r = run_stream(target);
    CHECK(!r.failed);
    CHECK(count_of(r.chat_sse, "\"finish_reason\":\"") == 1);
    CHECK(count_of(r.chat_sse, "[DONE]") == 1);
    rasat::StreamAccumulator acc;
    accumulate(r.chat_sse, acc);
    CHECK_STR(acc.content(), "bir");
}

void test_stream_sink_rejection_stops() {
    std::unique_ptr<rasat::StreamTranslator> tr = rasat::make_responses_stream_translator();
    const std::string target =
        ev("response.output_text.delta",
           R"J({"type":"response.output_text.delta","delta":"x"})J");
    int calls = 0;
    rasat::BodySink sink = [&calls](const char *, size_t) {
        ++calls;
        return false;
    };
    CHECK(!tr->feed(target.data(), target.size(), sink));
    CHECK(!tr->failed()); // out reddi hata degil: akis kesilir
    CHECK_INT(calls, 1);
}

} // namespace

int main() {
    test_request_basic();
    test_request_tool_history();
    test_request_no_system_no_tools();
    test_request_rejects();
    test_stream_text_fixture();
    test_stream_split_feed_is_stable();
    test_stream_tool_parallel_fixture();
    test_stream_tool_slot_matching();
    test_stream_text_and_tool();
    test_stream_tool_call_cap();
    test_stream_reasoning_fixture();
    test_stream_incomplete_fixture();
    test_stream_incomplete_content_filter();
    test_stream_failure_fixture();
    test_stream_error_event();
    test_stream_broken_json();
    test_stream_nul_escape_fails();
    test_stream_cut_without_terminal();
    test_stream_unknown_events_ignored();
    test_stream_event_field_fallback();
    test_stream_duplicate_terminal_ignored();
    test_stream_sink_rejection_stops();

    std::printf("%d/%d PASS\n", g_checks - g_fail, g_checks);
    return g_fail == 0 ? 0 : 1;
}
