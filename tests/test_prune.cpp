// rasat::prune_tool_results birim testleri (v0.0.4).
// Harici test kutuphanesi yok; kucuk CHECK makrolari. Son satir:
// "SONUC: N PASS, M FAIL".
#include <cstdio>
#include <string>
#include <vector>

#include "cJSON.h"

#include "../src/core/prune.h"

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

cJSON *msg(const char *role, const std::string &content) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", role);
    cJSON_AddStringToObject(m, "content", content.c_str());
    return m;
}

cJSON *tool_msg(const std::string &call_id, const std::string &content) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "tool");
    cJSON_AddStringToObject(m, "tool_call_id", call_id.c_str());
    cJSON_AddStringToObject(m, "content", content.c_str());
    return m;
}

// content: null (gercek akista arac cagrisinda metin olmayabilir) + tool_calls.
cJSON *assistant_call(const std::string &id, const std::string &name) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "role", "assistant");
    cJSON_AddNullToObject(m, "content");
    cJSON *calls = cJSON_AddArrayToObject(m, "tool_calls");
    cJSON *tc = cJSON_CreateObject();
    cJSON_AddStringToObject(tc, "id", id.c_str());
    cJSON_AddStringToObject(tc, "type", "function");
    cJSON *fn = cJSON_AddObjectToObject(tc, "function");
    cJSON_AddStringToObject(fn, "name", name.c_str());
    cJSON_AddStringToObject(fn, "arguments", "{}");
    cJSON_AddItemToArray(calls, tc);
    return m;
}

std::string print_array(cJSON *arr) {
    char *p = cJSON_PrintUnformatted(arr);
    std::string out = p == 0 ? std::string() : std::string(p);
    if (p != 0)
        cJSON_free(p);
    cJSON_Delete(arr);
    return out;
}

// Tek eski buyuk tool sonucu + korumali calisan tur.
std::string single_old_tool_case(const std::string &tool_content) {
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, msg("system", "S"));
    cJSON_AddItemToArray(arr, msg("user", "u1"));
    cJSON_AddItemToArray(arr, assistant_call("call_1", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_1", tool_content));
    cJSON_AddItemToArray(arr, msg("user", "u2"));
    cJSON_AddItemToArray(arr, assistant_call("call_2", "terminal"));
    cJSON_AddItemToArray(arr, tool_msg("call_2", "ok"));
    return print_array(arr);
}

struct Parsed {
    cJSON *root;
    explicit Parsed(const std::string &json) : root(cJSON_Parse(json.c_str())) {}
    ~Parsed() {
        if (root != 0)
            cJSON_Delete(root);
    }
    int size() const { return root == 0 ? -1 : cJSON_GetArraySize(root); }
    std::string content(int i) const {
        cJSON *m = cJSON_GetArrayItem(root, i);
        cJSON *c = cJSON_GetObjectItemCaseSensitive(m, "content");
        if (!cJSON_IsString(c) || c->valuestring == 0)
            return std::string();
        return std::string(c->valuestring);
    }
    std::string role(int i) const {
        cJSON *m = cJSON_GetArrayItem(root, i);
        cJSON *r = cJSON_GetObjectItemCaseSensitive(m, "role");
        return cJSON_IsString(r) && r->valuestring != 0 ? std::string(r->valuestring) : std::string();
    }
    std::string str(int i, const char *key) const {
        cJSON *m = cJSON_GetArrayItem(root, i);
        cJSON *v = cJSON_GetObjectItemCaseSensitive(m, key);
        return cJSON_IsString(v) && v->valuestring != 0 ? std::string(v->valuestring) : std::string();
    }
};

// Her assistant tool_calls id'sinin tam bir tool cevabi oldugunu dogrular.
bool tool_ids_intact(const std::string &json) {
    Parsed p(json);
    if (p.root == 0)
        return false;
    std::vector<std::string> wanted;
    std::vector<std::string> answered;
    for (int i = 0; i < p.size(); ++i) {
        cJSON *m = cJSON_GetArrayItem(p.root, i);
        cJSON *calls = cJSON_GetObjectItemCaseSensitive(m, "tool_calls");
        if (cJSON_IsArray(calls)) {
            for (int k = 0; k < cJSON_GetArraySize(calls); ++k) {
                cJSON *tc = cJSON_GetArrayItem(calls, k);
                cJSON *id = cJSON_GetObjectItemCaseSensitive(tc, "id");
                if (cJSON_IsString(id) && id->valuestring != 0)
                    wanted.push_back(id->valuestring);
            }
        }
        if (p.role(i) == "tool")
            answered.push_back(p.str(i, "tool_call_id"));
    }
    for (size_t w = 0; w < wanted.size(); ++w) {
        bool found = false;
        for (size_t a = 0; a < answered.size(); ++a) {
            if (wanted[w] == answered[a]) {
                found = true;
                break;
            }
        }
        if (!found)
            return false;
    }
    return true;
}

void test_integrity_running_turn_and_stubs() {
    const std::string big1(5000, 'a');
    const std::string big2(6000, 'b');
    const std::string big3(7000, 'c');
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, msg("system", "S"));
    cJSON_AddItemToArray(arr, msg("user", "u1"));
    cJSON_AddItemToArray(arr, assistant_call("call_1", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_1", big1));
    cJSON_AddItemToArray(arr, assistant_call("call_2", "terminal"));
    cJSON_AddItemToArray(arr, tool_msg("call_2", big2));
    cJSON_AddItemToArray(arr, msg("user", "u2"));
    cJSON_AddItemToArray(arr, assistant_call("call_3", "search_files"));
    cJSON_AddItemToArray(arr, tool_msg("call_3", big3));
    const std::string input = print_array(arr);

    rasat::PruneConfig cfg;
    cfg.protect_last_n = 3;
    cfg.large_tool_chars = 100;
    cfg.min_gain_chars = 0;
    const rasat::PruneResult r = rasat::prune_tool_results(input, cfg);

    CHECK(r.committed);
    CHECK(r.error.empty());
    CHECK_INT(r.replaced, 2);
    CHECK(tool_ids_intact(r.messages_json));

    Parsed p(r.messages_json);
    CHECK_INT(p.size(), 9);
    CHECK_STR(p.content(0), "S");
    CHECK_STR(p.content(1), "u1");
    CHECK_STR(p.role(2), "assistant");
    CHECK_STR(p.content(3), "[read_file] (5000 chars result, pruned)");
    CHECK_STR(p.content(5), "[terminal] (6000 chars result, pruned)");
    // Calisan tur (son user mesajindan sonra) hic kisaltilmaz.
    CHECK_STR(p.content(8), big3);
    CHECK_STR(p.content(6), "u2");
}

void test_threshold_noop_byte_identical() {
    const std::string input = single_old_tool_case(std::string(9000, 'x'));
    rasat::PruneConfig cfg;
    cfg.protect_last_n = 1;
    cfg.large_tool_chars = 100;
    const rasat::PruneResult r = rasat::prune_tool_results(input, cfg);
    CHECK(!r.committed);
    CHECK_INT(r.replaced, 0);
    CHECK_INT(r.saved_chars, 0);
    CHECK_STR(r.messages_json, input);
}

void test_threshold_boundary_commit_and_skip() {
    const std::string input = single_old_tool_case(std::string(1000, 'x'));
    rasat::PruneConfig cfg;
    cfg.protect_last_n = 2;
    cfg.large_tool_chars = 100;
    cfg.min_gain_chars = 100;
    rasat::PruneResult r = rasat::prune_tool_results(input, cfg);
    CHECK(r.committed);
    CHECK_INT(r.replaced, 1);

    cfg.min_gain_chars = 2000; // kazanc ~961 karakter: esik altinda no-op
    r = rasat::prune_tool_results(input, cfg);
    CHECK(!r.committed);
    CHECK_STR(r.messages_json, input);
}

void test_dedup_keeps_newest_before_turn() {
    const std::string dup(20000, 'd');
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, msg("system", "S"));
    cJSON_AddItemToArray(arr, msg("user", "u1"));
    cJSON_AddItemToArray(arr, assistant_call("call_1", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_1", dup));
    cJSON_AddItemToArray(arr, assistant_call("call_2", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_2", dup));
    cJSON_AddItemToArray(arr, msg("user", "u2"));
    cJSON_AddItemToArray(arr, assistant_call("call_3", "terminal"));
    cJSON_AddItemToArray(arr, tool_msg("call_3", "ok"));
    const std::string input = print_array(arr);

    rasat::PruneConfig cfg;
    cfg.protect_last_n = 3;
    cfg.large_tool_chars = 100000;
    cfg.min_gain_chars = 0;
    const rasat::PruneResult r = rasat::prune_tool_results(input, cfg);
    CHECK(r.committed);
    CHECK_INT(r.replaced, 1);
    CHECK(tool_ids_intact(r.messages_json));
    Parsed p(r.messages_json);
    CHECK_STR(p.content(3), "[Duplicate tool output - same content as a more recent call]");
    CHECK_STR(p.content(5), dup);
}

void test_dedup_reference_into_running_turn() {
    const std::string dup(20000, 'e');
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, msg("user", "u1"));
    cJSON_AddItemToArray(arr, assistant_call("call_1", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_1", dup));
    cJSON_AddItemToArray(arr, msg("user", "u2"));
    cJSON_AddItemToArray(arr, assistant_call("call_2", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_2", dup));
    const std::string input = print_array(arr);

    rasat::PruneConfig cfg;
    cfg.protect_last_n = 2;
    cfg.large_tool_chars = 100000;
    cfg.min_gain_chars = 0;
    const rasat::PruneResult r = rasat::prune_tool_results(input, cfg);
    CHECK(r.committed);
    Parsed p(r.messages_json);
    CHECK_STR(p.content(2), "[Duplicate tool output - same content as a more recent call]");
    CHECK_STR(p.content(5), dup); // calisan turdaki kopya korunur
}

void test_dedup_floor_small_content() {
    const std::string small(50, 'f');
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, msg("system", "S"));
    cJSON_AddItemToArray(arr, msg("user", "u1"));
    cJSON_AddItemToArray(arr, assistant_call("call_1", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_1", small));
    cJSON_AddItemToArray(arr, assistant_call("call_2", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_2", small));
    cJSON_AddItemToArray(arr, msg("user", "u2"));
    const std::string input = print_array(arr);
    rasat::PruneConfig cfg;
    cfg.protect_last_n = 1;
    cfg.large_tool_chars = 100000;
    cfg.min_gain_chars = 0;
    const rasat::PruneResult r = rasat::prune_tool_results(input, cfg);
    CHECK(!r.committed);
    CHECK_STR(r.messages_json, input);
}

void test_dedup_floor_counts_chars_not_bytes() {
    // R10-U03: 110 Turkce karakter 220 BAYT; dedup_min_chars=200 KARAKTER
    // oldugu icin dedup'a girmemeli (eski kod bayt sayip dedup ediyordu).
    std::string tr;
    for (int i = 0; i < 110; ++i)
        tr += "\xC3\xA7"; // U+00E7 'c' cedilla
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, msg("system", "S"));
    cJSON_AddItemToArray(arr, msg("user", "u1"));
    cJSON_AddItemToArray(arr, assistant_call("call_1", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_1", tr));
    cJSON_AddItemToArray(arr, assistant_call("call_2", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_2", tr));
    cJSON_AddItemToArray(arr, msg("user", "u2"));
    const std::string input = print_array(arr);
    rasat::PruneConfig cfg;
    cfg.protect_last_n = 1;
    cfg.large_tool_chars = 100000;
    cfg.min_gain_chars = 0;
    const rasat::PruneResult r = rasat::prune_tool_results(input, cfg);
    CHECK(!r.committed);
    CHECK_STR(r.messages_json, input);

    // 201 karakter (euro isareti, 603 bayt) dedup'a girer: esik karakter
    // sayisiyla asilinca dedup calisir.
    std::string long_tr;
    for (int i = 0; i < 201; ++i)
        long_tr += "\xE2\x82\xAC"; // U+20AC, 3 bayt
    cJSON *arr2 = cJSON_CreateArray();
    cJSON_AddItemToArray(arr2, msg("system", "S"));
    cJSON_AddItemToArray(arr2, msg("user", "u1"));
    cJSON_AddItemToArray(arr2, assistant_call("call_3", "read_file"));
    cJSON_AddItemToArray(arr2, tool_msg("call_3", long_tr));
    cJSON_AddItemToArray(arr2, assistant_call("call_4", "read_file"));
    cJSON_AddItemToArray(arr2, tool_msg("call_4", long_tr));
    cJSON_AddItemToArray(arr2, msg("user", "u2"));
    const std::string input2 = print_array(arr2);
    rasat::PruneConfig cfg2;
    cfg2.protect_last_n = 2;
    cfg2.large_tool_chars = 100000;
    cfg2.min_gain_chars = 0;
    const rasat::PruneResult r2 = rasat::prune_tool_results(input2, cfg2);
    CHECK(r2.committed);
    CHECK_INT(r2.replaced, 1);
}

void test_dedup_and_large_stub_do_not_collide() {
    // R10-U03: iki ozdes buyuk eski kopya. Dedup yeniyi referans alir; buyuk-sonuc
    // gecisi o referansi stub'larsa yer tutucu budanmis mesaji gosterirdi.
    const std::string dup(20000, 'g');
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, msg("system", "S"));
    cJSON_AddItemToArray(arr, msg("user", "u1"));
    cJSON_AddItemToArray(arr, assistant_call("call_1", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_1", dup));
    cJSON_AddItemToArray(arr, assistant_call("call_2", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_2", dup));
    cJSON_AddItemToArray(arr, msg("user", "u2"));
    cJSON_AddItemToArray(arr, assistant_call("call_3", "terminal"));
    cJSON_AddItemToArray(arr, tool_msg("call_3", "ok"));
    const std::string input = print_array(arr);

    rasat::PruneConfig cfg;
    cfg.protect_last_n = 3;
    cfg.large_tool_chars = 100; // buyuk-sonuc kurali devrede
    cfg.min_gain_chars = 0;
    const rasat::PruneResult r = rasat::prune_tool_results(input, cfg);
    CHECK(r.committed);
    CHECK_INT(r.replaced, 1);
    CHECK(tool_ids_intact(r.messages_json));
    Parsed p(r.messages_json);
    CHECK_STR(p.content(3), "[Duplicate tool output - same content as a more recent call]");
    // Dedup'in isaret ettigi yeni kopya tam kalir; "[read_file] (... pruned)"
    // yer tutucusuna donusmez.
    CHECK_STR(p.content(5), dup);
}

void test_utf8_char_count_multibyte() {
    // 101 karakter, 303 bayt: stub karakter sayisini yazmali, bayt degil.
    std::string euro;
    for (int i = 0; i < 101; ++i)
        euro += "\xE2\x82\xAC"; // U+20AC
    const std::string input = single_old_tool_case(euro);
    rasat::PruneConfig cfg;
    cfg.protect_last_n = 2;
    cfg.large_tool_chars = 100;
    cfg.min_gain_chars = 0;
    const rasat::PruneResult r = rasat::prune_tool_results(input, cfg);
    CHECK(r.committed);
    Parsed p(r.messages_json);
    CHECK_STR(p.content(3), "[read_file] (101 chars result, pruned)");

    // Yarim kalan son dizi tek karakter sayilir (sayim kaymaz).
    const std::string broken = std::string(101, 'x') + "\xC3";
    const std::string input2 = single_old_tool_case(broken);
    const rasat::PruneResult r2 = rasat::prune_tool_results(input2, cfg);
    CHECK(r2.committed);
    Parsed p2(r2.messages_json);
    CHECK_STR(p2.content(3), "[read_file] (102 chars result, pruned)");
}

void test_invalid_input_noop() {
    rasat::PruneConfig cfg;
    rasat::PruneResult r = rasat::prune_tool_results("bu json degil", cfg);
    CHECK(!r.committed);
    CHECK(!r.error.empty());
    CHECK_STR(r.messages_json, "bu json degil");

    r = rasat::prune_tool_results("{}", cfg);
    CHECK(!r.committed);
    CHECK(!r.error.empty());
    CHECK_STR(r.messages_json, "{}");

    r = rasat::prune_tool_results("", cfg);
    CHECK(!r.committed);
    CHECK(!r.error.empty());
}

void test_nul_escape_fail_closed() {
    // "\u0000" kacisi cJSON degeri icinde gercek NUL bayti birakir; cJSON
    // serilestirmesi dizeyi orada keser (veri kaybi). Budama bunu commit etmemeli.
    const std::string nul_esc = std::string("\\") + "u0000";
    cJSON *arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, msg("user", "u1"));
    cJSON_AddItemToArray(arr, assistant_call("call_1", "read_file"));
    cJSON_AddItemToArray(arr, tool_msg("call_1", std::string(20000, 'x')));
    cJSON_AddItemToArray(arr, msg("user", "u2"));
    std::string input = print_array(arr);

    const std::string needle = "\"u1\"";
    const size_t pos = input.find(needle);
    CHECK(pos != std::string::npos);
    if (pos == std::string::npos)
        return;
    std::string with_nul = input;
    with_nul.replace(pos, needle.size(), "\"a" + nul_esc + "b\"");

    rasat::PruneConfig cfg;
    cfg.protect_last_n = 1;
    cfg.large_tool_chars = 100;
    cfg.min_gain_chars = 0;
    const rasat::PruneResult r = rasat::prune_tool_results(with_nul, cfg);
    CHECK(!r.committed);
    CHECK(!r.error.empty());
    CHECK_STR(r.messages_json, with_nul);

    // Sifir olmayan kacis (\u00e9) mesru: kapi yalniz NUL ureten kacisi reddeder.
    std::string ok = input;
    ok.replace(pos, needle.size(), "\"caf" + std::string("\\") + "u00e9\"");
    const rasat::PruneResult r2 = rasat::prune_tool_results(ok, cfg);
    CHECK(r2.committed);
    CHECK(r2.error.empty());
}

void test_deterministic_repeat() {
    const std::string input = single_old_tool_case(std::string(9000, 'z'));
    rasat::PruneConfig cfg;
    cfg.protect_last_n = 1;
    cfg.large_tool_chars = 100;
    cfg.min_gain_chars = 0;
    const rasat::PruneResult a = rasat::prune_tool_results(input, cfg);
    const rasat::PruneResult b = rasat::prune_tool_results(input, cfg);
    CHECK(a.committed);
    CHECK_STR(a.messages_json, b.messages_json);
    CHECK_INT(a.saved_chars, b.saved_chars);
}

} // namespace

int main() {
    test_integrity_running_turn_and_stubs();
    test_threshold_noop_byte_identical();
    test_threshold_boundary_commit_and_skip();
    test_dedup_keeps_newest_before_turn();
    test_dedup_reference_into_running_turn();
    test_dedup_floor_small_content();
    test_dedup_floor_counts_chars_not_bytes();
    test_dedup_and_large_stub_do_not_collide();
    test_utf8_char_count_multibyte();
    test_invalid_input_noop();
    test_nul_escape_fail_closed();
    test_deterministic_repeat();

    std::printf("SONUC: %d PASS, %d FAIL\n", g_checks - g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}
