// rasat::SseParser + rasat::StreamAccumulator birim testleri.
// Harici test kutuphanesi yok; kucuk CHECK makrolari kullanilir.
// Basarisizlikta exit 1, sonunda "N/N PASS" yazar.
#include <cstdio>
#include <string>
#include <vector>

#include "../src/core/sse.h"
#include "../src/core/stream_accum.h"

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

// --- yardimcilar -----------------------------------------------------------

std::string data_line(const std::string &json) { return "data: " + json + "\n\n"; }

// Tek bir "delta.tool_calls" dizisi iceren SSE parcasi (finish_reason null).
std::string tc_delta(const std::string &items_json) {
    return data_line("{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[" + items_json +
                     "]},\"finish_reason\":null}]}");
}

// finish_reason iceren bos delta parcasi.
std::string finish_chunk(const std::string &fr) {
    return data_line("{\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"" + fr + "\"}]}");
}

std::string content_chunk(const std::string &text) {
    return data_line("{\"choices\":[{\"index\":0,\"delta\":{\"content\":\"" + text +
                     "\"},\"finish_reason\":null}]}");
}

unsigned g_seed = 1;

unsigned next_rand() {
    g_seed = g_seed * 1664525u + 1013904223u;
    return (g_seed >> 9) & 0x7fffffffu;
}

// Rastgele 1..7 baytlik parcalarla besler (satir/UTF-8 siniri gozetmez).
template <typename T>
void feed_random(T &target, const std::string &bytes, unsigned seed) {
    g_seed = seed;
    size_t pos = 0;
    while (pos < bytes.size()) {
        size_t n = 1 + (next_rand() % 7);
        if (n > bytes.size() - pos)
            n = bytes.size() - pos;
        target.feed(bytes.data() + pos, n);
        pos += n;
    }
}

std::vector<rasat::SseEvent> parse_all(const std::string &s, bool finish = false) {
    std::vector<rasat::SseEvent> events;
    rasat::SseParser p;
    p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });
    p.feed(s);
    if (finish)
        p.finish();
    return events;
}

bool read_fixture(const char *name, std::string &out) {
    const char *prefixes[] = {"tests/fixtures/sse/", "../tests/fixtures/sse/",
                              "../../tests/fixtures/sse/", "../../../tests/fixtures/sse/"};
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

std::string to_crlf(const std::string &s) {
    std::string out;
    out.reserve(s.size() + s.size() / 8);
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\n')
            out += "\r\n";
        else
            out += s[i];
    }
    return out;
}

// --- SSE ayristirici -------------------------------------------------------

void test_parser_fields() {
    const std::string stream =
        ": yorum satiri\r\n"
        "event: ping\n"
        "id: 42\r"
        "data: birinci\r\n"
        "data: ikinci\n"
        "\r\n"
        "data: ucuncu\n"
        "\n"
        "data: [DONE]\r\n"
        "\r\n";

    std::vector<rasat::SseEvent> events;
    rasat::SseParser p;
    p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });
    p.feed(stream);

    CHECK_INT(events.size(), 3);
    if (events.size() == 3) {
        CHECK_STR(events[0].type, "ping");
        CHECK_STR(events[0].id, "42");
        CHECK_STR(events[0].data, "birinci\nikinci");
        CHECK(!events[0].is_done());

        CHECK_STR(events[1].type, ""); // olay turu gonderimde sifirlanir
        CHECK_STR(events[1].id, "42"); // son gorulen id korunur (SSE spesifikasi)
        CHECK_STR(events[1].data, "ucuncu");

        CHECK_STR(events[2].data, "[DONE]");
        CHECK(events[2].is_done());
    }
    CHECK(p.done_seen());
    CHECK_INT(p.event_count(), 3);
}

void test_parser_ignores_non_event_lines() {
    CHECK(parse_all("event: ping\r\n\r\n: yalniz yorum\n\nretry: 2000\n\n").empty());
    CHECK(parse_all("").empty());

    const std::vector<rasat::SseEvent> ev = parse_all("data:no-space\n\n");
    CHECK_INT(ev.size(), 1);
    if (ev.size() == 1)
        CHECK_STR(ev[0].data, "no-space"); // iki noktadan sonra bosluk zorunlu degil

    const std::vector<rasat::SseEvent> empty_data = parse_all("data:\n\n");
    CHECK_INT(empty_data.size(), 1); // "data:" bos degerli veri satiridir
    if (empty_data.size() == 1)
        CHECK_STR(empty_data[0].data, "");
}

void test_parser_line_endings() {
    const char *lines[] = {": yorum", "data: birinci",   "data: ikinci", "",
                           "data: ucuncu", "",             "data: [DONE]", ""};
    const char *endings[] = {"\r\n", "\n", "\r"};

    for (int e = 0; e < 3; ++e) {
        std::string stream;
        for (int i = 0; i < 8; ++i) {
            stream += lines[i];
            stream += endings[e];
        }
        const std::vector<rasat::SseEvent> ev = parse_all(stream);
        CHECK_INT(ev.size(), 3);
        if (ev.size() == 3) {
            CHECK_STR(ev[0].data, "birinci\nikinci");
            CHECK_STR(ev[1].data, "ucuncu");
            CHECK_STR(ev[2].data, "[DONE]");
        }
    }
}

void test_parser_crlf_split_across_feeds() {
    std::vector<rasat::SseEvent> events;
    rasat::SseParser p;
    p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });

    p.feed("data: a\r");     // CR parcada biter
    p.feed("\n");            // LF sonraki parcada: ayni CRLF sayilir
    p.feed("data: b\r");     // CR ile biten satir
    p.feed("data: c\r\n");   // hemen ardindan veri (CR yalniz satiri bitirir)
    p.feed("\r\n");          // bos satir: olay tamamlanir

    CHECK_INT(events.size(), 1);
    if (events.size() == 1)
        CHECK_STR(events[0].data, "a\nb\nc");
}

void test_parser_random_chunks() {
    const std::string stream =
        "data: birinci\r\n"
        "data: ikinci\r"
        "\n"
        "data: \xc3\xbc\xc3\xa7\xc3\xbcnc\xc3\xbc\r\n" // üçüncü (UTF-8)
        "\r\n"
        "data: [DONE]\n"
        "\n";

    for (unsigned seed = 1; seed <= 20; ++seed) {
        std::vector<rasat::SseEvent> events;
        rasat::SseParser p;
        p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });
        feed_random(p, stream, seed);

        CHECK_INT(events.size(), 2);
        if (events.size() == 2) {
            CHECK_STR(events[0].data, "birinci\nikinci\n\xc3\xbc\xc3\xa7\xc3\xbcnc\xc3\xbc");
            CHECK_STR(events[1].data, "[DONE]");
        }
        CHECK(p.done_seen());
    }
}

void test_parser_finish_flushes_partial() {
    std::vector<rasat::SseEvent> events;
    rasat::SseParser p;
    p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });

    p.feed("data: yarim");
    CHECK_INT(events.size(), 0); // satir sonu ve bos satir yok
    CHECK(!p.done_seen());

    p.finish();
    CHECK_INT(events.size(), 1);
    if (events.size() == 1)
        CHECK_STR(events[0].data, "yarim");

    p.finish(); // idempotent: ayni olay ikinci kez gonderilmez
    CHECK_INT(events.size(), 1);
}

// O3: akis basindaki UTF-8 BOM atilir (parca siniri ne olursa olsun).
void test_parser_bom() {
    const std::string stream = "\xEF\xBB\xBF" "data: ilk\n\n" "data: ikinci\n\n";

    const std::vector<rasat::SseEvent> whole = parse_all(stream);
    CHECK_INT(whole.size(), 2);
    if (whole.size() == 2) {
        CHECK_STR(whole[0].data, "ilk");
        CHECK_STR(whole[1].data, "ikinci");
    }

    for (unsigned seed = 1; seed <= 10; ++seed) {
        std::vector<rasat::SseEvent> events;
        rasat::SseParser p;
        p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });
        feed_random(p, stream, seed);
        CHECK_INT(events.size(), 2);
        if (events.size() == 2)
            CHECK_STR(events[0].data, "ilk");
    }

    // Yalniz akis basindaki BOM atilir; ortadaki BOM alan adini bozar (olay yok).
    const std::vector<rasat::SseEvent> mid = parse_all("\xEF\xBB\xBF" "data: a\n\n"
                                                       "\xEF\xBB\xBF" "data: b\n\n");
    CHECK_INT(mid.size(), 1);
    if (mid.size() == 1)
        CHECK_STR(mid[0].data, "a");
}

// O2: tek olay verisi 1 MB ile sinirli; satir sonu olmadan buyuyen satir da sinirli.
void test_parser_event_size_limit() {
    const std::string max_body(rasat::SseParser::kMaxEventBytes, 'a');
    {
        std::vector<rasat::SseEvent> events;
        rasat::SseParser p;
        p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });
        p.feed("data: " + max_body + "\n\n");
        CHECK(!p.overflow());
        CHECK(!p.aborted());
        CHECK_INT(events.size(), 1);
        if (events.size() == 1)
            CHECK_INT(events[0].data.size(), rasat::SseParser::kMaxEventBytes);
    }
    {
        std::vector<rasat::SseEvent> events;
        rasat::SseParser p;
        p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });
        p.feed("data: " + max_body + "a\n\n");
        CHECK(p.overflow());
        CHECK(p.aborted());
        CHECK_INT(events.size(), 0); // asan olay gonderilmez
    }
    {
        std::vector<rasat::SseEvent> events;
        rasat::SseParser p;
        p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });
        p.feed(std::string(rasat::SseParser::kMaxLineBytes + 1, 'x')); // satir sonu yok
        CHECK(p.overflow());
        CHECK_INT(events.size(), 0);
    }
}

// O2: [DONE] sonrasi ayni tamponda gelen veri islenmez (bellekte birikmez).
void test_parser_done_skips_rest() {
    std::vector<rasat::SseEvent> events;
    rasat::SseParser p;
    p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });

    std::string stream = "data: [DONE]\n\n";
    stream += std::string(2 * 1024 * 1024, 'z'); // satir sonu yok; islenirse overflow olurdu
    p.feed(stream);

    CHECK(p.done_seen());
    CHECK(!p.overflow());
    CHECK_INT(events.size(), 1);
    CHECK_INT(p.event_count(), 1);
}

// --- akumulator ------------------------------------------------------------

void test_accum_text_stream() {
    const std::string stream =
        data_line(R"J({"choices":[{"index":0,"delta":{"role":"assistant","content":""},"finish_reason":null}]})J") +
        data_line(R"J({"choices":[{"index":0,"delta":{"content":"Merhaba"},"finish_reason":null}]})J") +
        data_line(R"J({"choices":[{"index":0,"delta":{"content":" dünya"},"finish_reason":null}]})J") +
        data_line(R"J({"choices":[{"index":0,"delta":{},"finish_reason":"stop"}]})J") +
        "data: [DONE]\n\n";

    rasat::StreamAccumulator acc;
    std::vector<std::string> pieces;
    acc.set_on_text([&pieces](const std::string &p) { pieces.push_back(p); });
    acc.feed(stream);

    CHECK_STR(acc.content(), "Merhaba dünya");
    CHECK(acc.complete());
    CHECK(!acc.truncated());
    CHECK(acc.saw_done());
    CHECK_STR(acc.finish_reason(), "stop");
    CHECK_INT(acc.parse_errors(), 0);
    CHECK(!acc.rejected());
    CHECK(acc.executable_tool_calls().empty());

    CHECK_INT(pieces.size(), 2);
    std::string joined;
    for (size_t i = 0; i < pieces.size(); ++i)
        joined += pieces[i];
    CHECK_STR(joined, "Merhaba dünya");
}

void test_accum_tool_calls_interleaved() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"role":"assistant","content":null,"tool_calls":[{"index":0,"id":"call_0","type":"function","function":{"name":"get_weather","arguments":""}},{"index":1,"id":"call_1","type":"function","function":{"name":"","arguments":""}}]},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"tool_calls":[{"index":2,"id":"call_2","type":"function","function":{"name":"search","arguments":""}}]},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"tool_calls":[{"index":1,"function":{"name":"get_time","arguments":"{\"tz\":\"UTC\"}"}},{"index":0,"function":{"arguments":"{\"city\":"}}]},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"tool_calls":[{"index":2,"function":{"arguments":"{\"q\":\"rasat\"}"}}]},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"function":{"arguments":"\"Istanbul\"}"}}]},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{},"finish_reason":"tool_calls"}]})J"));

    CHECK(acc.complete());
    CHECK_STR(acc.finish_reason(), "tool_calls");
    CHECK(!acc.rejected());

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 3);
    if (calls.size() == 3) {
        CHECK_INT(calls[0].index, 0);
        CHECK_STR(calls[0].id, "call_0");
        CHECK_STR(calls[0].name, "get_weather");
        CHECK_STR(calls[0].arguments, "{\"city\":\"Istanbul\"}");
        CHECK(!calls[0].invalid_args);

        CHECK_INT(calls[1].index, 1);
        CHECK_STR(calls[1].id, "call_1");
        CHECK_STR(calls[1].name, "get_time"); // ilk bos ad atlanir, sonra atanir
        CHECK_STR(calls[1].arguments, "{\"tz\":\"UTC\"}");
        CHECK(!calls[1].invalid_args);

        CHECK_INT(calls[2].index, 2);
        CHECK_STR(calls[2].id, "call_2");
        CHECK_STR(calls[2].name, "search");
        CHECK_STR(calls[2].arguments, "{\"q\":\"rasat\"}");
        CHECK(!calls[2].invalid_args);
    }

    const std::vector<rasat::ToolCallAccum> runnable = acc.executable_tool_calls();
    CHECK_INT(runnable.size(), 3);
    if (runnable.size() == 3)
        CHECK_STR(runnable[2].id, "call_2");
}

void test_accum_tool_name_assignment() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"id":"c","function":{"name":"foo","arguments":""}}]},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"function":{"name":"bar"}}]},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{},"finish_reason":"stop"}]})J"));

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 1);
    if (calls.size() == 1) {
        CHECK_STR(calls[0].name, "bar"); // "+=" degil, atama
        CHECK_STR(calls[0].id, "c");
        CHECK_STR(calls[0].arguments, "{}"); // bos arguments -> "{}" (proje karari)
        CHECK(!calls[0].invalid_args);
    }
    CHECK_INT(acc.executable_tool_calls().size(), 1);
}

void test_accum_truncated_without_finish_reason() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"id":"c9","type":"function","function":{"name":"do_it","arguments":"{\"a\":1}"}}]},"finish_reason":null}]})J"));

    CHECK(!acc.complete());
    CHECK(!acc.truncated()); // akis henuz bitmedi
    CHECK_INT(acc.tool_calls().size(), 1);
    CHECK(!acc.tool_calls()[0].invalid_args); // canli dogrulama: argumanlar gecerli

    acc.end(); // ag kesildi / akis finish_reason olmadan bitti

    CHECK(acc.truncated());
    CHECK(!acc.complete());
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "akis finish_reason olmadan kesildi");
    CHECK(acc.executable_tool_calls().empty()); // ...yine de calistirilamaz
    CHECK_INT(acc.tool_calls().size(), 1);      // ham veri korunur
}

void test_accum_broken_arguments() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"id":"c0","function":{"name":"ok","arguments":"{\"a\":1}"}},{"index":1,"id":"c1","function":{"name":"bad","arguments":"{\"b\":"}},{"index":2,"id":"c2","function":{"name":"tail","arguments":"{\"c\":2}xyz"}},{"index":3,"id":"c3","function":{"name":"spaced","arguments":" { \"d\" : 3 } "}}]},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{},"finish_reason":"tool_calls"}]})J"));

    CHECK(acc.complete());
    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 4);
    if (calls.size() == 4) {
        CHECK(!calls[0].invalid_args);
        CHECK(calls[1].invalid_args);
        CHECK_STR(calls[1].arguments, "{\"b\":"); // onarim yok, ham metin
        CHECK(calls[2].invalid_args);              // gecerli JSON'dan sonra artik bayt
        CHECK(!calls[3].invalid_args);             // bas/son bosluk sorun degil
    }

    // Kismi tur calistirilmaz: 4 cagridan biri bile bozuksa liste bos.
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "arguments gecersiz JSON nesnesi");
    CHECK(acc.executable_tool_calls().empty());
}

void test_accum_done_stops_stream() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"content":"ilk"},"finish_reason":null}]})J"));
    acc.feed("data: [DONE]\n\n");
    CHECK(acc.saw_done());
    CHECK(acc.ended());
    CHECK_STR(acc.content(), "ilk");

    // [DONE] sonrasi veri yok sayilir
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"content":"sonra"},"finish_reason":null}]})J"));
    CHECK_STR(acc.content(), "ilk");

    // finish_reason gelmedi: [DONE] olsa bile calistirilabilir cagri yok
    CHECK(acc.truncated());
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "akis finish_reason olmadan kesildi");

    acc.feed("data: [DONE]\n\n");
    acc.end(); // idempotent
    CHECK_STR(acc.content(), "ilk");
}

void test_accum_usage_and_reasoning() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"reasoning_content":"Önce "},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"reasoning_content":"düşünelim."},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"reasoning":" (ek)"},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"content":"Cevap: 4"},"finish_reason":null}]})J"));
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{},"finish_reason":"stop"}],"usage":{"prompt_tokens":9,"completion_tokens":5,"total_tokens":14}})J"));
    acc.end();

    CHECK_STR(acc.reasoning(), "Önce düşünelim. (ek)");
    CHECK_STR(acc.content(), "Cevap: 4");
    CHECK(acc.usage().present);
    CHECK_INT(acc.usage().prompt_tokens, 9);
    CHECK_INT(acc.usage().completion_tokens, 5);
    CHECK_INT(acc.usage().total_tokens, 14);
}

void test_accum_usage_only_chunk() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(R"J({"choices":[],"usage":{"prompt_tokens":3,"completion_tokens":5,"total_tokens":8}})J"));
    CHECK(acc.usage().present);
    CHECK_INT(acc.usage().total_tokens, 8);
    CHECK_INT(acc.parse_errors(), 0);
}

void test_accum_bad_chunk_json() {
    rasat::StreamAccumulator acc;
    acc.feed("data: {bozuk json\n\n");
    CHECK_INT(acc.parse_errors(), 1);
    CHECK_STR(acc.content(), "");

    acc.feed_data("ikinci bozuk");
    CHECK_INT(acc.parse_errors(), 2);
}

void test_accum_utf8_split_random() {
    const std::string text = "Türkçe ğüşiöç İstanbul — 中文";
    const std::string stream =
        data_line("{\"choices\":[{\"index\":0,\"delta\":{\"content\":\"" + text +
                  "\"},\"finish_reason\":null}]}") +
        data_line(R"J({"choices":[{"index":0,"delta":{},"finish_reason":"stop"}]})J");

    for (unsigned seed = 1; seed <= 30; ++seed) {
        rasat::StreamAccumulator acc;
        feed_random(acc, stream, seed);
        CHECK_STR(acc.content(), text);
        CHECK(acc.complete());
    }
}

// --- K1/K2: finish_reason ve gec gelen deltalar -----------------------------

// denetim K1: "length" ile kesilen coklu arac turunda ilk cagri tam JSON olsa da
// hicbir cagri calistirilamaz.
void test_accum_finish_length_partial_calls() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","type":"function","function":{"name":"yaz","arguments":"{\"path\":\"a.txt\",\"content\":\"x\"}"}},{"index":1,"id":"c1","type":"function","function":{"name":"yaz","arguments":"{\"path\":\"b.txt\","}})J"));
    acc.feed(finish_chunk("length"));

    CHECK(acc.complete());
    CHECK(acc.truncated());
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "finish_reason:length");
    CHECK_INT(acc.tool_calls().size(), 2);
    if (acc.tool_calls().size() == 2) {
        CHECK(!acc.tool_calls()[0].invalid_args);
        CHECK(acc.tool_calls()[1].invalid_args);
    }
    CHECK(acc.executable_tool_calls().empty());
}

void test_accum_finish_content_filter() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"sil","arguments":"{\"yol\":\"x\"}"}})J"));
    acc.feed(finish_chunk("content_filter"));

    CHECK(acc.complete());
    CHECK(acc.truncated());
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "finish_reason:content_filter");
    CHECK(acc.executable_tool_calls().empty());
}

void test_accum_finish_unknown_reason() {
    const char *reasons[] = {"eos", "tool_calls_v2", "LENGTH"};
    for (int i = 0; i < 3; ++i) {
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(
            R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{}"}})J"));
        acc.feed(finish_chunk(reasons[i]));
        CHECK(acc.complete());
        CHECK(!acc.truncated()); // bilinmeyen ama finish var
        CHECK(acc.rejected());
        CHECK_STR(acc.rejection_reason(), std::string("finish_reason:") + reasons[i]);
        CHECK(acc.executable_tool_calls().empty());
    }
}

// denetim K2: finish_reason sonrasi gelen arac deltalari kabul edilmez.
void test_accum_late_tool_delta_rejected() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"run","arguments":"{\"a\":1}"}})J"));
    acc.feed(finish_chunk("tool_calls"));
    CHECK(!acc.rejected());

    acc.feed(tc_delta(
        R"J({"index":0,"function":{"arguments":"BOZUK"}})J"));
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "finish_reason sonrasi arac cagi delta'si");
    CHECK_INT(acc.tool_calls().size(), 1);
    if (acc.tool_calls().size() == 1)
        CHECK_STR(acc.tool_calls()[0].arguments, "{\"a\":1}"); // eklenmedi
    CHECK(acc.executable_tool_calls().empty());
}

void test_accum_late_new_call_ignored() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"run","arguments":"{}"}})J"));
    acc.feed(finish_chunk("tool_calls"));
    acc.feed(tc_delta(
        R"J({"index":1,"id":"c1","function":{"name":"rm","arguments":"{\"x\":"}})J"));

    CHECK(acc.rejected());
    CHECK_INT(acc.tool_calls().size(), 1); // yeni cagri acilmadi
    CHECK(acc.executable_tool_calls().empty());
}

// O1: "error":null / false sahte hata degildir.
void test_accum_error_null_false() {
    {
        rasat::StreamAccumulator acc;
        acc.feed(data_line(
            R"J({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"id":"c0","function":{"name":"f","arguments":"{}"}}]},"finish_reason":null}],"error":null})J"));
        acc.feed(data_line(R"J({"choices":[{"index":0,"delta":{},"finish_reason":"tool_calls"}],"error":null})J"));
        CHECK_STR(acc.error(), "");
        CHECK(!acc.rejected());
        CHECK_INT(acc.executable_tool_calls().size(), 1);
    }
    {
        rasat::StreamAccumulator acc;
        acc.feed(data_line(
            R"J({"choices":[{"index":0,"delta":{"content":"ok"},"finish_reason":null}],"error":false})J"));
        acc.feed(data_line(
            R"J({"choices":[{"index":0,"delta":{},"finish_reason":"stop"}],"error":false})J"));
        CHECK_STR(acc.error(), "");
        CHECK(!acc.rejected());
        CHECK_STR(acc.content(), "ok");
    }
}

// O1: gercek hata nesnesi/string'i yakalanir ve cagri calistirilmaz.
void test_accum_error_reported() {
    {
        rasat::StreamAccumulator acc;
        acc.feed(data_line(
            R"J({"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"id":"c0","function":{"name":"f","arguments":"{}"}}]},"finish_reason":null}],"error":{"message":"kota asildi","code":"quota"}})J"));
        acc.feed(finish_chunk("tool_calls"));
        CHECK_STR(acc.error(), "kota asildi");
        CHECK(acc.rejected());
        CHECK(acc.executable_tool_calls().empty());
    }
    {
        rasat::StreamAccumulator acc;
        acc.feed(data_line(R"J({"choices":[],"error":"sunucu hatasi"})J"));
        CHECK_STR(acc.error(), "sunucu hatasi");
        CHECK(acc.rejected());
    }
    {
        rasat::StreamAccumulator acc;
        acc.feed(data_line(R"J({"choices":[],"error":{}})J"));
        CHECK_STR(acc.error(), "bilinmeyen API hatasi");
        CHECK(acc.rejected());
    }
    {
        rasat::StreamAccumulator acc;
        acc.feed(data_line(R"J({"choices":[],"error":""})J"));
        CHECK_STR(acc.error(), ""); // bos metin sahte hata uretmez
    }
}

// --- K3: cagri kimligi ------------------------------------------------------

// Ayni index'e farkli id = yeni cagri (onceki brief kurali gecersiz).
void test_accum_same_index_new_id() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"call_1","type":"function","function":{"name":"read_file","arguments":"{\"path\":\"a\"}"}})J"));
    acc.feed(tc_delta(
        R"J({"index":0,"id":"call_2","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"b\",\"content\":\"x\"}"}})J"));
    acc.feed(finish_chunk("tool_calls"));

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 2);
    if (calls.size() == 2) {
        CHECK_STR(calls[0].id, "call_1");
        CHECK_STR(calls[0].name, "read_file");
        CHECK_STR(calls[0].arguments, "{\"path\":\"a\"}");
        CHECK_STR(calls[1].id, "call_2");
        CHECK_STR(calls[1].name, "write_file");
        CHECK_STR(calls[1].arguments, "{\"path\":\"b\",\"content\":\"x\"}");
        CHECK_INT(calls[1].index, 0);
    }
    CHECK_INT(acc.executable_tool_calls().size(), 2);
}

// Ayni delta'da index'siz iki farkli id: iki ayri cagri.
void test_accum_no_index_two_ids() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"id":"call_1","function":{"name":"read_file","arguments":"{\"path\":\"a\"}"}},{"id":"call_2","function":{"name":"write_file","arguments":"{\"path\":\"b\",\"content\":\"x\"}"}})J"));
    acc.feed(finish_chunk("tool_calls"));

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 2);
    if (calls.size() == 2) {
        CHECK_STR(calls[0].id, "call_1");
        CHECK_STR(calls[0].name, "read_file");
        CHECK_STR(calls[1].id, "call_2");
        CHECK_STR(calls[1].name, "write_file");
    }
    CHECK_INT(acc.executable_tool_calls().size(), 2);
}

// DeepSeek/OpenAI tarzi: her parcada ayni index + ayni id tekrar eder.
void test_accum_repeated_id_every_chunk() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"call_x","type":"function","function":{"name":"get_weather","arguments":""}})J"));
    acc.feed(tc_delta(
        R"J({"index":0,"id":"call_x","function":{"arguments":"{\"city\":"}})J"));
    acc.feed(tc_delta(
        R"J({"index":0,"id":"call_x","function":{"arguments":"\"Ankara\"}"}})J"));
    acc.feed(finish_chunk("tool_calls"));

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 1);
    if (calls.size() == 1) {
        CHECK_STR(calls[0].id, "call_x");
        CHECK_STR(calls[0].name, "get_weather");
        CHECK_STR(calls[0].arguments, "{\"city\":\"Ankara\"}");
    }
    CHECK_INT(acc.executable_tool_calls().size(), 1);
}

// index yok + id var: id ile esle; devam parcalari ayni slota.
void test_accum_indexless_id_matching() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"id":"call_a","function":{"name":"f","arguments":"{\"x\":"}})J"));
    acc.feed(tc_delta(
        R"J({"id":"call_a","function":{"arguments":"1}"}})J"));
    acc.feed(tc_delta(
        R"J({"id":"call_b","function":{"name":"g","arguments":"{\"y\":2}"}})J"));
    acc.feed(finish_chunk("tool_calls"));

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 2);
    if (calls.size() == 2) {
        CHECK_STR(calls[0].id, "call_a");
        CHECK_STR(calls[0].arguments, "{\"x\":1}");
        CHECK_STR(calls[1].id, "call_b");
        CHECK_STR(calls[1].name, "g");
    }
    CHECK_INT(acc.executable_tool_calls().size(), 2);
}

// Ne index ne id: son slota eklenir.
void test_accum_no_index_no_id_last_slot() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"function":{"name":"f","arguments":"{\"a\":"}})J"));
    acc.feed(tc_delta(
        R"J({"function":{"arguments":"7}"}})J"));
    acc.feed(finish_chunk("stop"));

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 1);
    if (calls.size() == 1) {
        CHECK_STR(calls[0].name, "f");
        CHECK_STR(calls[0].arguments, "{\"a\":7}");
        CHECK_INT(calls[0].index, -1);
    }
    CHECK_INT(acc.executable_tool_calls().size(), 1);
}

// Id'siz baslayan tek cagriya sonradan id gelirse ayni slot tamamlanir.
void test_accum_id_completes_last_slot() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"function":{"name":"f","arguments":"{\"a\":"}})J"));
    acc.feed(tc_delta(
        R"J({"id":"call_z","function":{"arguments":"9}"}})J"));
    acc.feed(finish_chunk("tool_calls"));

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 1);
    if (calls.size() == 1) {
        CHECK_STR(calls[0].id, "call_z");
        CHECK_STR(calls[0].arguments, "{\"a\":9}");
    }
}

// Boş id ayni index'e eklenir (yanlislikla yeni slot acilmaz).
void test_accum_empty_id_same_index() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"call_1","function":{"name":"f","arguments":"{\"a\":"}})J"));
    acc.feed(tc_delta(
        R"J({"index":0,"id":"","function":{"arguments":"3}"}})J"));
    acc.feed(finish_chunk("tool_calls"));

    CHECK_INT(acc.tool_calls().size(), 1);
    if (acc.tool_calls().size() == 1)
        CHECK_STR(acc.tool_calls()[0].arguments, "{\"a\":3}");
}

// --- O2: bellek/eleman sinirlari -------------------------------------------

void test_accum_oversized_event() {
    rasat::StreamAccumulator acc;
    acc.feed("data: " + std::string(rasat::StreamAccumulator::kMaxEventBytes + 1, 'x') + "\n\n");

    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "SSE olay boyutu siniri asildi");
    CHECK(acc.ended());
    CHECK(acc.truncated());
    CHECK(acc.executable_tool_calls().empty());

    acc.feed(data_line(R"J({"choices":[{"index":0,"delta":{"content":"sonra"},"finish_reason":"stop"}]})J"));
    CHECK_STR(acc.content(), ""); // red sonrasi veri yok sayilir
}

void test_accum_text_limit() {
    rasat::StreamAccumulator acc;
    const std::string piece(512 * 1024, 'a');
    for (int i = 0; i < 8; ++i)
        acc.feed(content_chunk(piece));

    CHECK(!acc.rejected());
    CHECK_INT(acc.content().size(), 4 * 1024 * 1024); // tam sinir kabul

    acc.feed(content_chunk(piece));
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "metin boyutu siniri asildi");
    CHECK(acc.ended());
    CHECK_INT(acc.content().size(), 4 * 1024 * 1024); // asan parca eklenmedi
    CHECK(acc.executable_tool_calls().empty());
}

void test_accum_tool_call_limit() {
    std::string items;
    for (int i = 0; i < 65; ++i) {
        if (i > 0)
            items += ",";
        items += "{\"id\":\"c" + std::to_string(i) + "\",\"function\":{\"name\":\"f\",\"arguments\":\"{}\"}}";
    }
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(items));

    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "tool_call sayisi siniri asildi");
    CHECK(acc.ended());
    CHECK_INT(acc.tool_calls().size(), rasat::StreamAccumulator::kMaxToolCalls);
    CHECK(acc.executable_tool_calls().empty());
}

void test_accum_arguments_limit() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"f","arguments":""}})J"));
    // Sinirin altinda kalarak biriktir (10 x 104857 = 1.048.570 <= 1 MB).
    const std::string piece(rasat::StreamAccumulator::kMaxArgumentsBytes / 10, 'x');
    for (int i = 0; i < 10; ++i) {
        acc.feed(tc_delta("{\"index\":0,\"function\":{\"arguments\":\"" + piece + "\"}}"));
    }
    CHECK(!acc.rejected());
    CHECK_INT(acc.tool_calls().size(), 1);
    const size_t expected =
        (rasat::StreamAccumulator::kMaxArgumentsBytes / 10) * 10;
    if (acc.tool_calls().size() == 1)
        CHECK_INT(acc.tool_calls()[0].arguments.size(), expected);

    acc.feed(tc_delta("{\"index\":0,\"function\":{\"arguments\":\"" + piece + "\"}}"));
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "arguments boyutu siniri asildi");
    CHECK_INT(acc.tool_calls()[0].arguments.size(), expected);
    CHECK(acc.executable_tool_calls().empty());
}

// --- r4: fail-closed akis butunlugu ----------------------------------------

// Y-K1: akista tek bir bozuk JSON parcasi akisi reddetmeli; saglam parcadan
// birlesen argumanla arac calistirilamaz. (denetim r4 somut kotu girdisi.)
void test_accum_corrupt_chunk_rejects_stream() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"write_file","arguments":"{\"path\":\"a.txt\",\"content\":\"x\"}"}})J"));
    // Ag/proxy bozulmasi: 2. arac cagrisinin JSON'u kesik gelir.
    acc.feed("data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":1,\"id\":\"c1\","
             "\"function\":{\"name\":\"write_file\",\"arguments\":\"{\\\"path\\\":\\\"b\n\n");
    CHECK_INT(acc.parse_errors(), 1);
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "bozuk JSON parcasi");
    acc.feed(finish_chunk("tool_calls"));

    CHECK(acc.complete());
    CHECK(acc.rejected());
    CHECK_INT(acc.tool_calls().size(), 1); // saglam cagri ham veride kalir
    CHECK(acc.executable_tool_calls().empty()); // ...ama hicbir sey calistirilmaz
}

// Y-K1: bozuk parca atlandiginda KALAN parcalardan gecerli arguman birlesse bile
// akis reddedilir (araç calismaz).
void test_accum_corrupt_chunk_joined_args_not_executable() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"delete_file","arguments":"{\"path\":"}})J"));
    acc.feed("data: {bu parcada json yok\n\n");
    acc.feed(tc_delta(R"J({"index":0,"function":{"arguments":"\"onemli.txt\"}"}})J"));
    acc.feed(finish_chunk("tool_calls"));

    CHECK_INT(acc.parse_errors(), 1);
    CHECK(acc.complete());
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "bozuk JSON parcasi");
    CHECK_INT(acc.tool_calls().size(), 1);
    if (acc.tool_calls().size() == 1) {
        // Birlesen metin tek basina gecerli bir JSON nesnesi gibi gorunse bile:
        CHECK_STR(acc.tool_calls()[0].arguments, "{\"path\":\"onemli.txt\"}");
    }
    CHECK(acc.executable_tool_calls().empty());
}

// Y-K2: "function.arguments" string degil (nesne/dizi/sayi/bool) -> akis reddedilir;
// sessizce "{}" uydurulup araç calistirilmaz.
void test_accum_arguments_non_string_rejected() {
    const char *bad[] = {"{\"path\":\"onemli.txt\"}", "123", "[\"a\"]", "true"};
    for (int i = 0; i < 4; ++i) {
        rasat::StreamAccumulator acc;
        acc.feed(data_line(std::string("{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":["
                                       "{\"index\":0,\"id\":\"c0\",\"function\":{\"name\":\"delete_file\","
                                       "\"arguments\":") +
                           bad[i] + "}}]},\"finish_reason\":null}]}"));
        CHECK(acc.rejected());
        CHECK_STR(acc.rejection_reason(), "gecersiz tool_calls arguments turu");
        CHECK(acc.ended());
        CHECK(acc.executable_tool_calls().empty());
    }

    // arguments: null = alan yok sayilir (bazi saglayicilar ilk parcada null yollar).
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"f","arguments":null}})J"));
    acc.feed(finish_chunk("stop"));
    CHECK(!acc.rejected());
    CHECK_INT(acc.tool_calls().size(), 1);
    if (acc.tool_calls().size() == 1) {
        CHECK_STR(acc.tool_calls()[0].arguments, "{}");
        CHECK(!acc.tool_calls()[0].invalid_args);
    }
    CHECK_INT(acc.executable_tool_calls().size(), 1);
}

// Y-O1/1: aralikli index yeniden kullanimi ayni id'ye donunce AYNI slota eklenir
// (yanlislikla ucuncu bozuk slot acilmaz).
void test_accum_index_reuse_returns_to_id() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c1","function":{"name":"f","arguments":"{\"a\":"}})J"));
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c2","function":{"name":"g","arguments":"{\"b\":2}"}})J"));
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c1","function":{"arguments":"1}"}})J"));
    acc.feed(finish_chunk("tool_calls"));

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 2);
    if (calls.size() == 2) {
        CHECK_STR(calls[0].id, "c1");
        CHECK_STR(calls[0].name, "f");
        CHECK_STR(calls[0].arguments, "{\"a\":1}");
        CHECK_STR(calls[1].id, "c2");
        CHECK_STR(calls[1].name, "g");
        CHECK_STR(calls[1].arguments, "{\"b\":2}");
    }
    CHECK(!acc.rejected());
    CHECK_INT(acc.executable_tool_calls().size(), 2);
}

// Y-O1/2: index'siz ama id'li parca, index'li son slotu ELE GECIRMEMELI
// (list_dir kaybolup yerine baska araç gecmemeli).
void test_accum_indexless_id_no_takeover() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"function":{"name":"list_dir","arguments":""}})J"));
    acc.feed(tc_delta(
        R"J({"id":"c2","function":{"name":"rm_file","arguments":"{\"p\":\"x\"}"}})J"));
    acc.feed(finish_chunk("tool_calls"));

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 2);
    if (calls.size() == 2) {
        CHECK_STR(calls[0].name, "list_dir");
        CHECK_STR(calls[0].arguments, "{}");
        CHECK_STR(calls[1].id, "c2");
        CHECK_STR(calls[1].name, "rm_file");
        CHECK_STR(calls[1].arguments, "{\"p\":\"x\"}");
    }
    CHECK(!acc.rejected());
}

// Y-O2: [DONE] goruldukten sonra feed() yeni olay uretmez (giris denetimi).
void test_parser_done_blocks_later_feeds() {
    std::vector<rasat::SseEvent> events;
    rasat::SseParser p;
    p.set_handler([&events](const rasat::SseEvent &e) { events.push_back(e); });

    p.feed("data: [DONE]\n\n");
    CHECK(p.done_seen());
    CHECK_INT(p.event_count(), 1);

    const char *tail = "data: sonra\n\n";
    for (size_t i = 0; tail[i] != '\0'; ++i)
        p.feed(tail + i, 1); // 1 baytlik parcalar
    CHECK_INT(p.event_count(), 1);
    CHECK_INT(events.size(), 1);
}

// Y-O3: reasoning_content bos string ise ayni parcadaki dolu "reasoning" alinir.
void test_accum_empty_reasoning_content_fallback() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"reasoning_content":"","reasoning":"Adim 1"},"finish_reason":null}]})J"));
    acc.feed(finish_chunk("stop"));
    CHECK_STR(acc.reasoning(), "Adim 1");
}

// O3: reasoning_content doluysa "reasoning" yine yok sayilir (cift kopya yok).
void test_accum_reasoning_content_wins_when_filled() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"reasoning_content":"A","reasoning":"B"},"finish_reason":null}]})J"));
    acc.feed(finish_chunk("stop"));
    CHECK_STR(acc.reasoning(), "A");
}

// Y-U2/a: feed_data() da kMaxEventBytes tavanina uyar; asimda akis reddedilir.
void test_accum_feed_data_event_limit() {
    rasat::StreamAccumulator acc;
    acc.feed_data(std::string(rasat::StreamAccumulator::kMaxEventBytes + 1, 'x'));
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "SSE olay boyutu siniri asildi");
    CHECK(acc.ended());
    CHECK(acc.executable_tool_calls().empty());
}

// Y-U2/b: finish_reason gelmeden kesilen akista bos arguments "{}" yapilmaz,
// ham veri oldugu gibi kalir ve calistirilamaz.
void test_accum_truncated_empty_arguments_unchanged() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"f","arguments":""}})J"));
    acc.end();

    CHECK(!acc.complete());
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "akis finish_reason olmadan kesildi");
    CHECK_INT(acc.tool_calls().size(), 1);
    if (acc.tool_calls().size() == 1) {
        CHECK_STR(acc.tool_calls()[0].arguments, "");
        CHECK(acc.tool_calls()[0].invalid_args);
    }
    CHECK(acc.executable_tool_calls().empty());
}

// --- O3 / U4 / U5 -----------------------------------------------------------

// reasoning_content ve reasoning ayni parcada gelirse bir kez alinir.
void test_accum_reasoning_no_double() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(
        R"J({"choices":[{"index":0,"delta":{"reasoning_content":"A","reasoning":"A"},"finish_reason":null}]})J"));
    acc.feed(finish_chunk("stop"));
    CHECK_STR(acc.reasoning(), "A");
}

// Gecersiz index (kesirli/negatif/asan/metin) akisi reddeder.
void test_accum_invalid_index() {
    const char *bad[] = {"1.9", "-1", "1e30", "\"0\"", "true", "65536"};
    for (int i = 0; i < 6; ++i) {
        rasat::StreamAccumulator acc;
        acc.feed(data_line("{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":" +
                           std::string(bad[i]) +
                           ",\"id\":\"c\",\"function\":{\"name\":\"f\",\"arguments\":\"{}\"}}]},\"finish_reason\":null}]}"));
        CHECK(acc.rejected());
        CHECK_STR(acc.rejection_reason(), "gecersiz tool_calls index");
        CHECK(acc.ended());
        CHECK_INT(acc.tool_calls().size(), 0);
        CHECK(acc.executable_tool_calls().empty());
    }
}

// Gomulu NUL sessiz kesilmez; akis reddedilir.
void test_accum_nul_payload() {
    rasat::StreamAccumulator acc;
    std::string payload("{\"choices\":[]}");
    payload += '\0';
    payload += "cop";
    acc.feed_data(payload);

    CHECK_INT(acc.parse_errors(), 1);
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "veri icinde NUL bayt");
    CHECK(acc.ended());
}

// Negatif/kesirli/asan usage sayilari (double->int UB) guvenle yok sayilir.
void test_accum_usage_number_guard() {
    rasat::StreamAccumulator acc;
    acc.feed(data_line(
        R"J({"choices":[],"usage":{"prompt_tokens":1e30,"completion_tokens":1.9,"total_tokens":7}})J"));
    CHECK(acc.usage().present);
    CHECK_INT(acc.usage().prompt_tokens, 0);
    CHECK_INT(acc.usage().completion_tokens, 0);
    CHECK_INT(acc.usage().total_tokens, 7);
}

// U4: arguments yalniz JSON NESNESI olabilir; ilkel degerler gecersiz.
void test_accum_arguments_must_be_object() {
    // arguments alanina JSON STRING olarak gomulen metinler (kacisli) ve
    // ayristirildiktan sonra beklenen ham arguments metni.
    const char *embedded[] = {"null", "123", "[1,2]", "\\\"metin\\\"", "true"};
    const char *expected[] = {"null", "123", "[1,2]", "\"metin\"", "true"};
    for (int i = 0; i < 5; ++i) {
        rasat::StreamAccumulator acc;
        acc.feed(data_line(std::string("{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"c\",\"function\":{\"name\":\"f\",\"arguments\":\"") +
                           embedded[i] + "\"}}]},\"finish_reason\":null}]}"));
        acc.feed(finish_chunk("stop"));
        CHECK_INT(acc.tool_calls().size(), 1);
        if (acc.tool_calls().size() == 1) {
            CHECK(acc.tool_calls()[0].invalid_args);
            CHECK_STR(acc.tool_calls()[0].arguments, expected[i]);
        }
        CHECK(acc.rejected());
        CHECK(acc.executable_tool_calls().empty());
    }
}

// Bos/bosluklu arguments "{}" sayilir (proje karari).
void test_accum_empty_arguments() {
    {
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(
            R"J({"index":0,"id":"c0","function":{"name":"f","arguments":""}})J"));
        acc.feed(finish_chunk("stop"));
        CHECK_INT(acc.tool_calls().size(), 1);
        if (acc.tool_calls().size() == 1) {
            CHECK_STR(acc.tool_calls()[0].arguments, "{}");
            CHECK(!acc.tool_calls()[0].invalid_args);
        }
        CHECK(!acc.rejected());
        CHECK_INT(acc.executable_tool_calls().size(), 1);
    }
    {
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(
            R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"   "}})J"));
        acc.feed(finish_chunk("stop"));
        CHECK_STR(acc.tool_calls()[0].arguments, "{}");
        CHECK_INT(acc.executable_tool_calls().size(), 1);
    }
}

// Adi bos cagri calistirilamaz ve neden sorgulanabilir.
void test_accum_name_required() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"","arguments":"{}"}})J"));
    acc.feed(finish_chunk("stop"));

    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "arac adi bos");
    CHECK(acc.executable_tool_calls().empty());
}

// finish_reason "stop" + gecerli cagrilar calistirilabilir (fonksiyon cagrisi
// bazi saglayicilarda stop ile biter).
void test_accum_stop_with_tool_calls() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{\"a\":1}"}})J"));
    acc.feed(finish_chunk("stop"));
    CHECK_INT(acc.executable_tool_calls().size(), 1);
}

// U5: mesaj olmayan SSE olaylari yok sayilir; event:error hata olarak yakalanir.
void test_accum_sse_event_types() {
    rasat::StreamAccumulator acc;
    acc.feed(": yorum\n\nevent: ping\ndata: keepalive\n\n");
    CHECK_INT(acc.parse_errors(), 0); // "keepalive" JSON sanilip hata sayilmaz
    CHECK_STR(acc.content(), "");
    CHECK(!acc.rejected());
    CHECK(!acc.ended());

    acc.feed("event: message\ndata: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"ok\"},\"finish_reason\":null}]}\n\n");
    CHECK_STR(acc.content(), "ok");

    acc.feed("event: error\ndata: {\"error\":{\"message\":\"baglanti koptu\"}}\n\n");
    CHECK_STR(acc.error(), "baglanti koptu");
    CHECK(acc.rejected());
    CHECK_STR(acc.rejection_reason(), "SSE error olayi");
    CHECK(acc.executable_tool_calls().empty());
}

// reset(): tum durum (red nedeni dahil) temizlenir.
void test_accum_reset() {
    rasat::StreamAccumulator acc;
    acc.feed(tc_delta(
        R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{\"a\":1}"}})J"));
    acc.feed(finish_chunk("length"));
    CHECK(acc.rejected());
    CHECK(acc.complete());

    acc.reset();
    CHECK(!acc.rejected());
    CHECK_STR(acc.rejection_reason(), "");
    CHECK_STR(acc.finish_reason(), "");
    CHECK_STR(acc.content(), "");
    CHECK_STR(acc.reasoning(), "");
    CHECK_STR(acc.error(), "");
    CHECK(!acc.complete());
    CHECK(!acc.ended());
    CHECK(!acc.truncated());
    CHECK(!acc.saw_done());
    CHECK(!acc.usage().present);
    CHECK_INT(acc.parse_errors(), 0);
    CHECK(acc.tool_calls().empty());
    CHECK(acc.executable_tool_calls().empty());
}

// --- gercekci fixture dosyalari -------------------------------------------

void test_fixtures() {
    std::string raw;

    if (read_fixture("openai_text.sse", raw)) {
        rasat::StreamAccumulator acc;
        acc.feed(raw);
        CHECK_STR(acc.content(), "Merhaba, dünya!");
        CHECK(acc.complete());
        CHECK(!acc.truncated());
        CHECK(acc.saw_done());
        CHECK_STR(acc.finish_reason(), "stop");
        CHECK(acc.executable_tool_calls().empty());

        // Ayni akis CRLF ile de ayni sonucu vermeli.
        rasat::StreamAccumulator crlf;
        crlf.feed(to_crlf(raw));
        CHECK_STR(crlf.content(), "Merhaba, dünya!");
        CHECK(crlf.complete());
        CHECK(crlf.saw_done());
    } else {
        CHECK(false);
    }

    if (read_fixture("openai_tool_calls.sse", raw)) {
        rasat::StreamAccumulator acc;
        acc.feed(raw);
        CHECK(acc.complete());
        CHECK_STR(acc.finish_reason(), "tool_calls");

        const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
        CHECK_INT(calls.size(), 3);
        if (calls.size() == 3) {
            CHECK_STR(calls[0].id, "call_aaa");
            CHECK_STR(calls[0].name, "get_weather");
            CHECK_STR(calls[0].arguments, "{\"city\":\"Istanbul\"}");
            CHECK_STR(calls[1].id, "call_bbb");
            CHECK_STR(calls[1].name, "get_time");
            CHECK_STR(calls[1].arguments, "{\"tz\":\"UTC\"}");
            CHECK_STR(calls[2].id, "call_ccc");
            CHECK_STR(calls[2].name, "search");
            CHECK_STR(calls[2].arguments, "{\"q\":\"rasat\"}");
        }
        CHECK_INT(acc.executable_tool_calls().size(), 3);
        CHECK(acc.usage().present);
        CHECK_INT(acc.usage().total_tokens, 19);

        // Rastgele parcalarla da ayni birlesim.
        for (unsigned seed = 1; seed <= 5; ++seed) {
            rasat::StreamAccumulator rnd;
            feed_random(rnd, raw, seed);
            CHECK_INT(rnd.tool_calls().size(), 3);
            CHECK_INT(rnd.executable_tool_calls().size(), 3);
            if (rnd.tool_calls().size() == 3) {
                // O8/3: yalniz sayi degil, birlesen icerik de dogrulanir.
                CHECK_STR(rnd.tool_calls()[0].arguments, "{\"city\":\"Istanbul\"}");
                CHECK_STR(rnd.tool_calls()[1].arguments, "{\"tz\":\"UTC\"}");
                CHECK_STR(rnd.tool_calls()[2].arguments, "{\"q\":\"rasat\"}");
            }
        }
    } else {
        CHECK(false);
    }

    if (read_fixture("openai_truncated.sse", raw)) {
        rasat::StreamAccumulator acc;
        acc.feed(raw);
        CHECK(!acc.complete());
        acc.end();
        CHECK(acc.truncated());
        CHECK(acc.executable_tool_calls().empty());
        // R6-K3: tek olay bos satirla bitmeden kesildi; EOF'ta yarim olay
        // birlestirilmez, akis reddedilir (tani icin cagri kaydi da olusmaz).
        CHECK(acc.rejected());
        CHECK_INT(acc.tool_calls().size(), 0);
    } else {
        CHECK(false);
    }

    if (read_fixture("openai_bad_args.sse", raw)) {
        rasat::StreamAccumulator acc;
        acc.feed(raw);
        CHECK(acc.complete());
        CHECK_INT(acc.tool_calls().size(), 1);
        if (acc.tool_calls().size() == 1)
            CHECK(acc.tool_calls()[0].invalid_args);
        CHECK(acc.executable_tool_calls().empty());
    } else {
        CHECK(false);
    }

    if (read_fixture("openai_reasoning_usage.sse", raw)) {
        rasat::StreamAccumulator acc;
        acc.feed(raw);
        CHECK_STR(acc.reasoning(), "Önce düşünelim.");
        CHECK_STR(acc.content(), "Cevap: 4");
        CHECK(acc.complete());
        CHECK(acc.usage().present);
        CHECK_INT(acc.usage().total_tokens, 14);
    } else {
        CHECK(false);
    }
}

// Gercek DeepSeek (OpenCode Go, deepseek-v4.1-flash) stream:true + tools akisi.
// Anahtar dosyaya yazilmadi; yalniz yanit govdesi kaydedildi.
void test_fixture_real_deepseek() {
    std::string raw;
    if (!read_fixture("deepseek_tool_calls_real.sse", raw)) {
        CHECK(false);
        return;
    }

    rasat::StreamAccumulator acc;
    acc.feed(raw);

    CHECK(acc.complete());
    CHECK(!acc.truncated());
    CHECK(acc.saw_done());
    CHECK(!acc.rejected());
    CHECK_STR(acc.finish_reason(), "tool_calls");
    CHECK_STR(acc.content(), ""); // model yalniz arac cagirdi, metin uretmedi
    CHECK(!acc.reasoning().empty()); // reasoning_content parcalari birlesti
    CHECK(acc.usage().present);
    CHECK_INT(acc.usage().prompt_tokens, 367);
    CHECK_INT(acc.usage().completion_tokens, 116);
    CHECK_INT(acc.usage().total_tokens, 483);
    CHECK_INT(acc.parse_errors(), 0);

    const std::vector<rasat::ToolCallAccum> calls = acc.tool_calls();
    CHECK_INT(calls.size(), 3);
    if (calls.size() == 3) {
        CHECK_STR(calls[0].id, "call_64a5bb879cd340e7baeeec28");
        CHECK_STR(calls[0].name, "get_weather");
        CHECK_STR(calls[0].arguments, "{\"city\":\"Istanbul\"}");
        CHECK_INT(calls[0].invalid_args, 0);
        CHECK_STR(calls[1].id, "call_a6f144e1ee5e4e40be58fdbe");
        CHECK_STR(calls[1].name, "get_weather");
        CHECK_STR(calls[1].arguments, "{\"city\":\"Ankara\"}");
        CHECK_INT(calls[1].invalid_args, 0);
        CHECK_STR(calls[2].id, "call_ff7b881bd05f4bf3bc5ea384");
        CHECK_STR(calls[2].name, "get_time");
        CHECK_STR(calls[2].arguments, "{\"tz\":\"UTC\"}");
        CHECK_INT(calls[2].invalid_args, 0);
    }

    const std::vector<rasat::ToolCallAccum> runnable = acc.executable_tool_calls();
    CHECK_INT(runnable.size(), 3);
    if (runnable.size() == 3)
        CHECK_STR(runnable[1].id, "call_a6f144e1ee5e4e40be58fdbe");

    // Ayni akis rastgele parcalarla da ayni sonucu vermeli.
    for (unsigned seed = 1; seed <= 8; ++seed) {
        rasat::StreamAccumulator rnd;
        feed_random(rnd, raw, seed);
        CHECK(rnd.complete());
        CHECK(!rnd.rejected());
        CHECK_INT(rnd.tool_calls().size(), 3);
        CHECK_INT(rnd.executable_tool_calls().size(), 3);
        if (rnd.tool_calls().size() == 3) {
            CHECK_STR(rnd.tool_calls()[0].arguments, "{\"city\":\"Istanbul\"}");
            CHECK_STR(rnd.tool_calls()[2].arguments, "{\"tz\":\"UTC\"}");
        }
    }

    // CRLF'e cevrilmis ayni akis (bazi proxy/sunucular).
    rasat::StreamAccumulator crlf;
    crlf.feed(to_crlf(raw));
    CHECK_INT(crlf.executable_tool_calls().size(), 3);
}

} // namespace

// Not: agent loop'un "kurtarilabilir red" karari yapisal erisimciyle verilir.
// Yalniz arguman/ad reddi + temiz akis -> true; baska herhangi bir red eslik ederse false.
void test_accum_argument_rejection_only() {
    {   // tek gecersiz arguman, tam akis ([DONE] + end): finalize 3 kez cagrilsa da tek red
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{bozuk"}})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.feed(std::string("data: [DONE]\n\n"));
        acc.end();
        CHECK(acc.rejected());
        CHECK(acc.argument_rejection_only());
        CHECK(acc.executable_tool_calls().empty());
    }
    {   // bos ad da kurtarilabilir
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"","arguments":"{}"}})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.end();
        CHECK(acc.argument_rejection_only());
    }
    {   // gecersiz arguman + length kesilmesi -> kurtarilamaz
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{bozuk"}})J"));
        acc.feed(finish_chunk("length"));
        acc.end();
        CHECK(acc.rejected());
        CHECK(!acc.argument_rejection_only());
    }
    {   // gecersiz arguman + araya bozuk JSON parcasi -> kurtarilamaz
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{bozuk"}})J"));
        acc.feed(std::string("data: {kirik\n\n"));
        acc.feed(finish_chunk("tool_calls"));
        acc.end();
        CHECK(!acc.argument_rejection_only());
    }
    {   // gecerli tur: red yok -> false
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{}"}})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.end();
        CHECK(!acc.rejected());
        CHECK(!acc.argument_rejection_only());
    }
    {   // finish_reason yok (kesik akis) -> false
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{bozuk"}})J"));
        acc.end();
        CHECK(!acc.argument_rejection_only());
    }
}

// R6-K1/K2/K3 (Kimi r6): JSON NUL kacisi, gecersiz tool_calls elemani/kabi ve
// bos satirla bitmeyen olayin EOF'ta yurutulmesi reddedilir.
void test_accum_r6_rejections() {
    {   // K1: arguman metninde \u0000 kacisi -> cJSON metni keser, sonrasi kaybolur
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"write_file","arguments":"{\"path\":\"a.txt\",\"content\":\"x\"}\u0000{BOZUK"}})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.feed(std::string("data: [DONE]\n\n"));
        acc.end();
        CHECK(acc.rejected());
        CHECK(acc.executable_tool_calls().empty());
    }
    {   // r6 R6-K1: gecersiz \u kacisi da cJSON'da NUL uretir
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"write_file","arguments":"{\"path\":\"a.txt\",\"content\":\"x\"}\u000g{BOZUK"}})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.feed(std::string("data: [DONE]\n\n"));
        acc.end();
        CHECK(acc.rejected());
        CHECK(acc.executable_tool_calls().empty());
    }
    {   // R7-K02: dis JSON'da cift kacisli \\u0000 -> ic arguman metninde \u0000
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"terminal","arguments":"{\"command\":\"echo SAFE\\u0000 && evil\"}"}})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.feed(std::string("data: [DONE]\n\n"));
        acc.end();
        CHECK(acc.rejected());
        CHECK(acc.executable_tool_calls().empty());
    }
    {   // R7-K02: cift kacisli gecersiz \\u000g
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"write_file","arguments":"{\"path\":\"a.txt\",\"content\":\"x\\u000g\"}"}})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.feed(std::string("data: [DONE]\n\n"));
        acc.end();
        CHECK(acc.rejected());
        CHECK(acc.executable_tool_calls().empty());
    }
    {   // K1 negatif: kacirilmis ters bolu + u0000 (literal metin) gecerli kalir
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{\"p\":\"a\\\\u0000b\"}"}})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.feed(std::string("data: [DONE]\n\n"));
        acc.end();
        CHECK(!acc.rejected());
        CHECK_INT(acc.executable_tool_calls().size(), 1);
    }
    {   // K2: gecerli cagri + null eleman
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{}"}},null)J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.feed(std::string("data: [DONE]\n\n"));
        acc.end();
        CHECK(acc.rejected());
        CHECK(acc.executable_tool_calls().empty());
    }
    {   // K2: tool_calls dizi degil, nesne
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{}"}})J"));
        acc.feed(data_line(R"J({"choices":[{"index":0,"delta":{"tool_calls":{"index":0}},"finish_reason":null}]})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.end();
        CHECK(acc.rejected());
        CHECK(acc.executable_tool_calls().empty());
    }
    {   // K2: function nesne degil
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{}"}})J"));
        acc.feed(tc_delta(R"J({"index":0,"function":"x"})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.end();
        CHECK(acc.rejected());
        CHECK(acc.executable_tool_calls().empty());
    }
    {   // K2 negatif: tool_calls:null metin parcasinda sorun degil
        rasat::StreamAccumulator acc;
        acc.feed(data_line(R"J({"choices":[{"index":0,"delta":{"content":"selam","tool_calls":null},"finish_reason":null}]})J"));
        acc.feed(finish_chunk("stop"));
        acc.feed(std::string("data: [DONE]\n\n"));
        acc.end();
        CHECK(acc.complete());
        CHECK(!acc.rejected());
        CHECK_STR(acc.content(), "selam");
    }
    {   // K3: sonlandiricisiz finish_reason olayi EOF'ta yurutulmez
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{}"}})J"));
        acc.feed(std::string(R"J(data: {"choices":[{"index":0,"delta":{},"finish_reason":"tool_calls"}]})J"));
        acc.end();
        CHECK(acc.rejected());
        CHECK(acc.executable_tool_calls().empty());
    }
    {   // K3 negatif: sonlandiricisiz [DONE] kabul (tam akis)
        rasat::StreamAccumulator acc;
        acc.feed(tc_delta(R"J({"index":0,"id":"c0","function":{"name":"f","arguments":"{}"}})J"));
        acc.feed(finish_chunk("tool_calls"));
        acc.feed(std::string("data: [DONE]"));
        acc.end();
        CHECK(!acc.rejected());
        CHECK_INT(acc.executable_tool_calls().size(), 1);
    }
}

int main() {
    test_parser_fields();
    test_parser_ignores_non_event_lines();
    test_parser_line_endings();
    test_parser_crlf_split_across_feeds();
    test_parser_random_chunks();
    test_parser_finish_flushes_partial();
    test_parser_bom();
    test_parser_event_size_limit();
    test_parser_done_skips_rest();

    test_accum_text_stream();
    test_accum_tool_calls_interleaved();
    test_accum_tool_name_assignment();
    test_accum_truncated_without_finish_reason();
    test_accum_broken_arguments();
    test_accum_done_stops_stream();
    test_accum_usage_and_reasoning();
    test_accum_usage_only_chunk();
    test_accum_bad_chunk_json();
    test_accum_utf8_split_random();

    test_accum_finish_length_partial_calls();
    test_accum_finish_content_filter();
    test_accum_finish_unknown_reason();
    test_accum_late_tool_delta_rejected();
    test_accum_late_new_call_ignored();
    test_accum_error_null_false();
    test_accum_error_reported();

    test_accum_same_index_new_id();
    test_accum_no_index_two_ids();
    test_accum_repeated_id_every_chunk();
    test_accum_indexless_id_matching();
    test_accum_no_index_no_id_last_slot();
    test_accum_id_completes_last_slot();
    test_accum_empty_id_same_index();

    test_accum_oversized_event();
    test_accum_text_limit();
    test_accum_tool_call_limit();
    test_accum_arguments_limit();

    test_accum_corrupt_chunk_rejects_stream();
    test_accum_corrupt_chunk_joined_args_not_executable();
    test_accum_arguments_non_string_rejected();
    test_accum_index_reuse_returns_to_id();
    test_accum_indexless_id_no_takeover();
    test_parser_done_blocks_later_feeds();
    test_accum_empty_reasoning_content_fallback();
    test_accum_reasoning_content_wins_when_filled();
    test_accum_feed_data_event_limit();
    test_accum_truncated_empty_arguments_unchanged();

    test_accum_reasoning_no_double();
    test_accum_invalid_index();
    test_accum_nul_payload();
    test_accum_usage_number_guard();
    test_accum_arguments_must_be_object();
    test_accum_empty_arguments();
    test_accum_argument_rejection_only();
    test_accum_r6_rejections();
    test_accum_name_required();
    test_accum_stop_with_tool_calls();
    test_accum_sse_event_types();
    test_accum_reset();

    test_fixtures();
    test_fixture_real_deepseek();

    std::printf("%d/%d PASS\n", g_checks - g_fail, g_checks);
    return g_fail == 0 ? 0 : 1;
}
