// Rasat Agent — model listesi (v0.1) birim testleri.
// Gercek ag cagrisi YOK: fetcher sahtedir. Onbellek gecici klasorde tutulur.
// Cikis: N/N PASS; basarisizlikta exit 1.
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../src/core/config.h"
#include "../src/core/model_list.h"
#include "../src/core/provider.h"

static int g_pass = 0;
static int g_fail = 0;

static void check_impl(const char *file, int line, const char *expr, bool ok) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
    }
}

#define CHECK(cond) check_impl(__FILE__, __LINE__, #cond, (cond))

static bool has(const std::vector<std::string> &v, const std::string &x) {
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == x)
            return true;
    return false;
}

static std::string join_ids(const std::vector<std::string> &v) {
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) {
        s += v[i];
        s += ",";
    }
    return s;
}

static rasat::ProviderInfo make_provider(bool live, const char *id) {
    rasat::ProviderInfo p;
    p.id = id;
    p.display = id;
    p.base_url = "https://example.test/v1";
    p.key_env = "TEST_KEY";
    p.default_wire = rasat::WireApi::ChatCompletions;
    p.auth = rasat::AuthStyle::Bearer;
    p.default_model = "static-one";
    p.models.push_back("static-one");
    p.models.push_back("static-two");
    p.live_models = live;
    return p;
}

static void test_model_id_safe() {
    CHECK(rasat::model_id_safe("deepseek-v4.1-flash"));
    CHECK(rasat::model_id_safe("meta/muse-spark-1.2"));
    CHECK(rasat::model_id_safe("claude-haiku-4-5_20251001:beta"));
    CHECK(rasat::model_id_safe("openrouter/pareto-code#x"));
    CHECK(!rasat::model_id_safe(""));
    CHECK(!rasat::model_id_safe("bosluk var"));
    CHECK(!rasat::model_id_safe("tirnak\"x"));
    CHECK(!rasat::model_id_safe("satir\nsonu"));
    CHECK(!rasat::model_id_safe("back\\slash"));
    std::string uzun(129, 'a');
    CHECK(!rasat::model_id_safe(uzun));
    uzun.resize(128);
    CHECK(rasat::model_id_safe(uzun));
}

static void test_parse() {
    std::vector<std::string> out;
    std::string err;
    CHECK(rasat::parse_models_payload(
        "{\"data\":[{\"id\":\"a-model\"},{\"id\":\"b-model\"}],\"object\":\"list\"}", out, err));
    CHECK(out.size() == 2 && has(out, "a-model") && has(out, "b-model"));

    // models + name toleransi, guvensiz kimlik atlanir, yinelenen tekillestirilir.
    CHECK(rasat::parse_models_payload(
        "{\"models\":[{\"name\":\"x/y\"},{\"id\":\"x/y\"},{\"id\":\"bad id\"},"
        "{\"id\":\"\"},42,\"z-model\"]}",
        out, err));
    CHECK(join_ids(out) == std::string("x/y,z-model,"));

    // Bozuk JSON / beklenmeyen bicim / bos liste -> false.
    CHECK(!rasat::parse_models_payload("{bozuk", out, err));
    CHECK(!err.empty());
    CHECK(!rasat::parse_models_payload("{\"foo\":[]}", out, err));
    CHECK(!rasat::parse_models_payload("{\"data\":[]}", out, err));
    CHECK(!rasat::parse_models_payload("{\"data\":[{\"id\":\"kötü\"}]}", out, err));
}

static void test_endpoint_path() {
    rasat::BaseUrl base;
    base.path_prefix = "/v1";
    CHECK(rasat::models_endpoint_path(base, false) == std::string("/v1/models"));
    CHECK(rasat::models_endpoint_path(base, true) == std::string("/v1/models"));
    base.path_prefix = "";
    CHECK(rasat::models_endpoint_path(base, false) == std::string("/models"));
    CHECK(rasat::models_endpoint_path(base, true) == std::string("/v1/models"));
    base.path_prefix = "/anthropic";
    CHECK(rasat::models_endpoint_path(base, true) == std::string("/anthropic/v1/models"));
    base.path_prefix = "/v1/";
    CHECK(rasat::models_endpoint_path(base, false) == std::string("/v1/models"));
}

static std::string temp_home() {
    const std::string rel =
        "build/verify/models_" + std::to_string((unsigned long long)GetCurrentProcessId());
    wchar_t buf[2048];
    std::wstring w;
    const int n = MultiByteToWideChar(CP_UTF8, 0, rel.c_str(), (int)rel.size(), buf, 2048);
    if (n > 0)
        w.assign(buf, (size_t)n);
    wchar_t full[2048];
    const DWORD got = GetFullPathNameW(w.c_str(), 2048, full, NULL);
    if (got == 0 || got >= 2048)
        return std::string();
    char out[2048];
    const int m = WideCharToMultiByte(CP_UTF8, 0, full, (int)got, out, 2048, NULL, NULL);
    if (m <= 0)
        return std::string();
    CreateDirectoryW(full, NULL);
    return std::string(out, (size_t)m);
}

static void test_cache(const std::string &home) {
    std::vector<std::string> models;
    models.push_back("m1");
    models.push_back("m2");
    std::string err;
    CHECK(rasat::save_models_cache(home, "prov-a", models, 1000, err));
    models.clear();
    models.push_back("other");
    CHECK(rasat::save_models_cache(home, "prov-b", models, 2000, err));

    rasat::ModelsCache c;
    CHECK(rasat::load_models_cache(home, "prov-a", c, err));
    CHECK(c.fetched_at == 1000);
    CHECK(c.models.size() == 2 && c.models[0] == "m1" && c.models[1] == "m2");
    CHECK(rasat::load_models_cache(home, "prov-b", c, err) && c.fetched_at == 2000);
    CHECK(!rasat::load_models_cache(home, "prov-c", c, err)); // kayit yok
    CHECK(!rasat::load_models_cache(home, "", c, err));       // gecersiz kimlik
    CHECK(!rasat::save_models_cache(home, "prov-a", std::vector<std::string>(), 1, err));

    // Bozuk dosya yok sayilir.
    const std::string path = home + "\\models_cache.json";
    const std::wstring wpath(path.begin(), path.end());
    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(h != INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) {
        const char bad[] = "{bozuk";
        DWORD put = 0;
        WriteFile(h, bad, (DWORD)(sizeof bad - 1), &put, NULL);
        CloseHandle(h);
    }
    CHECK(!rasat::load_models_cache(home, "prov-a", c, err));
    CHECK(!err.empty());
}

static void test_resolve(const std::string &home) {
    const rasat::ProviderInfo p = make_provider(true, "prov-r");

    // 1) Bos onbellek + canli hata -> statik liste.
    int calls = 0;
    {
        const rasat::ModelsFetcher fail = [&calls](std::vector<std::string> &, std::string &e) {
            ++calls;
            e = "ag yok";
            return false;
        };
        const rasat::ModelListOutcome o = rasat::resolve_model_list(home, p, false, 5000, fail);
        CHECK(calls == 1);
        CHECK(o.source == "statik");
        CHECK(o.models.size() == 2 && o.models[0] == "static-one");
        CHECK(!o.error.empty());
    }

    // 2) refresh -> canli; onbellege yazilir.
    {
        const rasat::ModelsFetcher ok = [](std::vector<std::string> &m, std::string &) {
            m.push_back("live-a");
            m.push_back("live-b");
            return true;
        };
        const rasat::ModelListOutcome o = rasat::resolve_model_list(home, p, true, 6000, ok);
        CHECK(o.source == "canli");
        CHECK(o.models.size() == 2 && o.models[0] == "live-a");
        rasat::ModelsCache c;
        std::string err;
        CHECK(rasat::load_models_cache(home, p.id, c, err));
        CHECK(c.fetched_at == 6000 && c.models.size() == 2 && c.models[1] == "live-b");
    }

    // 3) 24 saat icindeki onbellek agi hic cagirmaz.
    {
        int called = 0;
        const rasat::ModelsFetcher should_not = [&called](std::vector<std::string> &, std::string &) {
            ++called;
            return true;
        };
        const rasat::ModelListOutcome o =
            rasat::resolve_model_list(home, p, false, 6000 + 3600, should_not);
        CHECK(called == 0);
        CHECK(o.source == "onbellek");
        CHECK(o.models.size() == 2 && o.models[0] == "live-a");
    }

    // 4) Suresi gecmis onbellek + canli hata -> bayat onbellek kullanilir.
    {
        const rasat::ModelsFetcher fail = [](std::vector<std::string> &, std::string &e) {
            e = "ag yok";
            return false;
        };
        const rasat::ModelListOutcome o =
            rasat::resolve_model_list(home, p, false, 6000 + 86400 * 2, fail);
        CHECK(o.source == "onbellek");
        CHECK(o.models.size() == 2 && o.models[0] == "live-a");
        CHECK(!o.error.empty());
    }

    // 5) Canli liste kapali saglayici (live_models=false) -> dogrudan statik.
    {
        const rasat::ProviderInfo np = make_provider(false, "prov-s");
        int called = 0;
        const rasat::ModelsFetcher should_not = [&called](std::vector<std::string> &, std::string &) {
            ++called;
            return true;
        };
        const rasat::ModelListOutcome o = rasat::resolve_model_list(home, np, true, 9000, should_not);
        CHECK(called == 0);
        CHECK(o.source == "statik");
    }
}

int main() {
    const std::string home = temp_home();
    if (home.empty()) {
        std::printf("FAIL: gecici klasor olusturulamadi\n");
        return 1;
    }

    test_model_id_safe();
    test_parse();
    test_endpoint_path();
    test_cache(home);
    test_resolve(home);

    const std::string cache = home + "\\models_cache.json";
    const std::wstring cache_w(cache.begin(), cache.end());
    DeleteFileW(cache_w.c_str());
    const std::wstring home_w(home.begin(), home.end());
    RemoveDirectoryW(home_w.c_str());

    std::printf("%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
