// Rasat Agent — saglayici kaydi + kablo yonlendirme birim testleri (v0.1).
// Gercek ag cagrisi YOK. Kaynak gercek: Hermes Agent v0.23.6
// (hermes_cli/models.py `_OPENCODE_API_MODE_PREFIXES`, `normalize_opencode_base_url`,
// hermes_cli/providers.py, plugins/model-providers/*).
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../src/core/chat_transport.h"
#include "../src/core/config.h"
#include "../src/core/provider.h"
#include "../src/core/text.h"
#include "../src/core/wire.h"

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

static void check_str(const char *file, int line, const char *expr, const std::string &got,
                      const std::string &want) {
    if (got == want) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s:%d: %s\n  beklenen: \"%s\"\n  gelen  : \"%s\"\n", file, line,
                     expr, want.c_str(), got.c_str());
    }
}

#define CHECK_STR(got, want) check_str(__FILE__, __LINE__, #got, (got), (want))

namespace {

bool starts(const std::string &s, const char *p) { return s.compare(0, std::char_traits<char>::length(p), p) == 0; }

bool has_header(const rasat::WireRequest &wr, const std::string &name, std::string *value = 0) {
    for (size_t i = 0; i < wr.headers.size(); ++i) {
        if (wr.headers[i].first == name) {
            if (value != 0)
                *value = wr.headers[i].second;
            return true;
        }
    }
    return false;
}

// Hermes kuralinin testteki bagimsiz kopyasi (karsilastirma icin).
rasat::WireApi hermes_opencode_wire(const std::string &family, const std::string &model) {
    std::string m = model;
    for (size_t i = 0; i < m.size(); ++i)
        if (m[i] >= 'A' && m[i] <= 'Z')
            m[i] = (char)(m[i] - 'A' + 'a');
    const size_t slash = m.find('/');
    if (slash != std::string::npos && starts(m, "opencode-go/"))
        m = m.substr(slash + 1);
    if (family == "opencode-go") {
        const char *resp[] = {"gpt-", "grok-", "muse-spark"};
        const char *anth[] = {"claude-", "minimax-", "qwen", "union-alpha"};
        for (size_t i = 0; i < sizeof resp / sizeof resp[0]; ++i)
            if (starts(m, resp[i]))
                return rasat::WireApi::Responses;
        for (size_t i = 0; i < sizeof anth / sizeof anth[0]; ++i)
            if (starts(m, anth[i]))
                return rasat::WireApi::AnthropicMessages;
        return rasat::WireApi::ChatCompletions;
    }
    if (family == "opencode-zen") {
        const char *anth1[] = {"claude-", "union-alpha"};
        const char *resp[] = {"gpt-", "grok-", "muse-spark"};
        for (size_t i = 0; i < sizeof anth1 / sizeof anth1[0]; ++i)
            if (starts(m, anth1[i]))
                return rasat::WireApi::AnthropicMessages;
        for (size_t i = 0; i < sizeof resp / sizeof resp[0]; ++i)
            if (starts(m, resp[i]))
                return rasat::WireApi::Responses;
        if (starts(m, "qwen"))
            return rasat::WireApi::AnthropicMessages;
        return rasat::WireApi::ChatCompletions;
    }
    return rasat::WireApi::ChatCompletions;
}

void test_registry() {
    const std::vector<rasat::ProviderInfo> &list = rasat::all_providers();
    CHECK(!list.empty());
    CHECK_STR(list[0].id, std::string("opencode-go"));
    CHECK_STR(list[0].base_url, std::string("https://opencode.ai/zen/go/v1"));
    CHECK_STR(list[0].key_env, std::string("OPENCODE_GO_API_KEY"));
    CHECK(list[0].key_env_alt.size() == 1 &&
          list[0].key_env_alt[0] == "OPENCODE_API_KEY"); // geriye uyum
    CHECK(list[0].opencode_family);

    // Her saglayici: kimlik, gorunen ad, anahtar env (yerel/custom disinda),
    // takma ad yok ise bos kalabilir; model kimlikleri guvenli olmali.
    for (size_t i = 0; i < list.size(); ++i) {
        CHECK(!list[i].id.empty());
        CHECK(!list[i].display.empty());
        if (list[i].id != "custom")
            CHECK(!list[i].base_url.empty());
        if (list[i].auth != rasat::AuthStyle::None && list[i].id != "custom")
            CHECK(!list[i].key_env.empty());
        for (size_t k = 0; k < list[i].models.size(); ++k) {
            const std::string &m = list[i].models[k];
            CHECK(!m.empty() && m.size() <= 128);
            for (size_t c = 0; c < m.size(); ++c) {
                const char ch = m[c];
                CHECK((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                      (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == ':' ||
                      ch == '/' || ch == '#' || ch == '-');
            }
        }
    }

    // Taninma / takma ad.
    CHECK(rasat::find_provider("go") != 0 && rasat::find_provider("go")->id == "opencode-go");
    CHECK(rasat::find_provider("ZEN") != 0 && rasat::find_provider("ZEN")->id == "opencode-zen");
    CHECK(rasat::find_provider("claude") != 0 && rasat::find_provider("claude")->id == "anthropic");
    CHECK(rasat::find_provider("grok") != 0 && rasat::find_provider("grok")->id == "xai");
    CHECK(rasat::find_provider("lm-studio") != 0);
    CHECK(rasat::find_provider("olmayan-saglayici-xyz") == 0);
    CHECK(rasat::find_provider("") == 0);

    const rasat::ProviderInfo *anthropic = rasat::find_provider("anthropic");
    CHECK(anthropic != 0 && anthropic->auth == rasat::AuthStyle::XApiKey &&
          anthropic->default_wire == rasat::WireApi::AnthropicMessages);
    const rasat::ProviderInfo *lm = rasat::find_provider("lmstudio");
    CHECK(lm != 0 && lm->auth == rasat::AuthStyle::None);
    const rasat::ProviderInfo *mini = rasat::find_provider("minimax");
    CHECK(mini != 0 && mini->default_wire == rasat::WireApi::AnthropicMessages);
}

void test_wire_rules() {
    const rasat::ProviderInfo *go = rasat::find_provider("opencode-go");
    const rasat::ProviderInfo *zen = rasat::find_provider("opencode-zen");
    CHECK(go != 0 && zen != 0);
    if (go == 0 || zen == 0)
        return;

    for (size_t i = 0; i < go->models.size(); ++i) {
        CHECK(rasat::resolve_wire(*go, go->models[i]) ==
              hermes_opencode_wire("opencode-go", go->models[i]));
    }
    for (size_t i = 0; i < zen->models.size(); ++i) {
        CHECK(rasat::resolve_wire(*zen, zen->models[i]) ==
              hermes_opencode_wire("opencode-zen", zen->models[i]));
    }
    // Onekli model adi saglayici oneki atilarak cozulur.
    CHECK(rasat::resolve_wire(*go, "opencode-go/gpt-5.6-luna") == rasat::WireApi::Responses);
    CHECK(rasat::resolve_wire(*go, "opencode-go/claude-opus-5") ==
          rasat::WireApi::AnthropicMessages);
    CHECK(rasat::resolve_wire(*go, "deepseek-v4.1-flash") == rasat::WireApi::ChatCompletions);

    // Diger saglayicilar kayitli varsayilan kabloyu kullanir.
    const rasat::ProviderInfo *openai = rasat::find_provider("openai");
    const rasat::ProviderInfo *deepseek = rasat::find_provider("deepseek");
    const rasat::ProviderInfo *xai = rasat::find_provider("xai");
    CHECK(openai != 0 && openai->default_wire == rasat::WireApi::Responses);
    CHECK(rasat::resolve_wire(*openai, "gpt-6.2-sol") == rasat::WireApi::Responses);
    CHECK(deepseek != 0 && rasat::resolve_wire(*deepseek, "deepseek-v4-pro") ==
                               rasat::WireApi::ChatCompletions);
    CHECK(xai != 0 && rasat::resolve_wire(*xai, "grok-4.6") == rasat::WireApi::Responses);
}

void test_request_routing() {
    const rasat::ProviderInfo *go = rasat::find_provider("opencode-go");
    const rasat::ProviderInfo *zen = rasat::find_provider("opencode-zen");
    const rasat::ProviderInfo *anthropic = rasat::find_provider("anthropic");
    const rasat::ProviderInfo *openai = rasat::find_provider("openai");
    const rasat::ProviderInfo *lm = rasat::find_provider("lmstudio");
    const rasat::ProviderInfo *groq = rasat::find_provider("groq");
    if (go == 0 || zen == 0 || anthropic == 0 || openai == 0 || lm == 0 || groq == 0) {
        CHECK(false);
        return;
    }

    const std::string chat =
        "{\"model\":\"deepseek-v4.1-flash\",\"stream\":true,\"messages\":[{\"role\":\"user\","
        "\"content\":\"ping\"},{\"role\":\"assistant\",\"content\":\"x\","
        "\"reasoning_content\":\"gizli\"}]}";

    rasat::Config cfg;
    cfg.provider = "opencode-go";
    cfg.base_url = go->base_url;
    cfg.api_key = "sk-test-xyz";
    cfg.model = "deepseek-v4.1-flash";

    // 1) ChatCompletions: yol + Bearer + opencode oturum basligi; govde aynen.
    rasat::WireRequest wr;
    std::string err;
    CHECK(rasat::build_wire_request(cfg, *go, "deepseek-v4.1-flash", chat, "oturum123", wr, err));
    CHECK_STR(wr.path, std::string("/zen/go/v1/chat/completions"));
    std::string v;
    CHECK(has_header(wr, "Authorization", &v));
    CHECK_STR(v, std::string("Bearer sk-test-xyz"));
    CHECK(has_header(wr, "x-opencode-session", &v));
    CHECK_STR(v, std::string("oturum123"));
    CHECK_STR(wr.body, chat);
    CHECK(!wr.plain_http);

    // 2) AnthropicMessages (opencode-go): Hermes normalize kurali ile ayni URL.
    rasat::WireRequest wa;
    CHECK(!rasat::build_wire_request(cfg, *go, "claude-opus-4-8",
                                     "{\"model\":\"claude-opus-4-8\",\"stream\":true}", "s", wa,
                                     err));
    CHECK_STR(wa.path, std::string("/zen/go/v1/messages"));
    // Hermes _auth_style: ucuncu taraf Anthropic ucu (opencode.ai) -> x-api-key (canli 401 dersi).
    CHECK(has_header(wa, "x-api-key"));
    CHECK(has_header(wa, "anthropic-version"));
    CHECK(!has_header(wa, "Authorization"));
    CHECK(has_header(wa, "x-opencode-session"));
    CHECK(wa.body.empty()); // yer tutucu cevirici: govde yok, yonlendirme yine dogru

    // 2b) MiniMax dogrudan (/anthropic): Hermes _requires_bearer_auth -> Bearer, x-api-key yok.
    {
        const rasat::ProviderInfo *mm = rasat::find_provider("minimax");
        CHECK(mm != nullptr);
        if (mm != nullptr) {
            rasat::Config mc = cfg;
            mc.provider = "minimax";
            mc.base_url = mm->base_url;
            rasat::WireRequest wm;
            std::string merr;
            rasat::build_wire_request(mc, *mm, "MiniMax-M3", "{\"model\":\"MiniMax-M3\",\"stream\":true,\"messages\":[{\"role\":\"user\",\"content\":\"a\"}]}", "s", wm, merr);
            CHECK(has_header(wm, "Authorization"));
            CHECK(!has_header(wm, "x-api-key"));
        }
    }

    // 3) Responses (opencode-go, gpt-)
    rasat::WireRequest wrsp;
    CHECK(!rasat::build_wire_request(cfg, *go, "gpt-5.6-luna", "{\"model\":\"gpt-5.6-luna\"}", "s",
                                     wrsp, err));
    CHECK_STR(wrsp.path, std::string("/zen/go/v1/responses"));

    // 4) Zen ailesi yolu ve qwen -> AnthropicMessages.
    cfg.provider = "opencode-zen";
    cfg.base_url = zen->base_url;
    rasat::WireRequest wz;
    rasat::build_wire_request(cfg, *zen, "kimi-k3", chat, "s2", wz, err);
    CHECK_STR(wz.path, std::string("/zen/v1/chat/completions"));
    rasat::WireRequest wq;
    rasat::build_wire_request(cfg, *zen, "qwen3.6-plus", "{\"model\":\"qwen3.6-plus\"}", "s2", wq,
                              err);
    CHECK_STR(wq.path, std::string("/zen/v1/messages"));

    // 5) Anthropic dogrudan: x-api-key + anthropic-version, /v1/messages.
    cfg.provider = "anthropic";
    cfg.base_url = anthropic->base_url;
    rasat::WireRequest wan;
    rasat::build_wire_request(cfg, *anthropic, "claude-fable-5", "{\"model\":\"claude-fable-5\"}",
                              "s3", wan, err);
    CHECK_STR(wan.path, std::string("/v1/messages"));
    CHECK(has_header(wan, "x-api-key", &v));
    CHECK_STR(v, std::string("sk-test-xyz"));
    CHECK(has_header(wan, "anthropic-version", &v));
    CHECK_STR(v, std::string("2023-06-01"));
    CHECK(!has_header(wan, "Authorization"));
    CHECK(!has_header(wan, "x-opencode-session"));

    // 6) OpenAI Responses /v1/responses.
    cfg.provider = "openai";
    cfg.base_url = openai->base_url;
    rasat::WireRequest wo;
    rasat::build_wire_request(cfg, *openai, "gpt-6.2-sol", "{\"model\":\"gpt-6.2-sol\"}", "s4", wo,
                              err);
    CHECK_STR(wo.path, std::string("/v1/responses"));

    // 7) Yerel (lmstudio) loopback http kabul, plain bayragi; auth basligi yok.
    cfg.provider = "lmstudio";
    cfg.base_url = "http://127.0.0.1:1234/v1";
    cfg.api_key.clear();
    rasat::WireRequest wl;
    CHECK(rasat::build_wire_request(cfg, *lm, "local-model", "{\"model\":\"local-model\"}", "s5", wl,
                                    err));
    CHECK(wl.plain_http);
    CHECK_STR(wl.path, std::string("/v1/chat/completions"));
    CHECK(!has_header(wl, "Authorization"));

    // 8) Duz HTTP yalniz loopback: dis host reddedilir.
    cfg.base_url = "http://example.com/v1";
    rasat::WireRequest wx;
    CHECK(!rasat::build_wire_request(cfg, *lm, "m", "{}", "s", wx, err));

    // 9) Mistral/Groq gibi siki rotalarda reasoning alanlari govdeden atilir
    //    (Hermes agent/message_sanitization.py `_REASONING_CARRIER_ROUTES`).
    cfg.provider = "groq";
    cfg.base_url = groq->base_url;
    cfg.api_key = "gk";
    rasat::WireRequest wg;
    CHECK(rasat::build_wire_request(cfg, *groq, "llama-3.3-70b", chat, "s6", wg, err));
    CHECK(wg.body.find("reasoning_content") == std::string::npos);
    CHECK(wg.body.find("\"content\":\"x\"") != std::string::npos);
}

} // namespace

int main() {
    test_registry();
    test_wire_rules();
    test_request_routing();
    std::printf("%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
