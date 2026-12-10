// rasat::supported_efforts / rasat::normalize_effort / rasat::reasoning_request_fields
// testleri (t_reason). Kaynak gercek: Hermes Agent v0.23.6 agent/reasoning_effort.py
// ve plugins/model-providers/* (dosya:satir kaynaklari src/core/reasoning.cpp'de).
// Gercek ag cagrisi yok; yalniz saf fonksiyonlar.
#include <cstdio>
#include <string>
#include <vector>

#include "cJSON.h"
#include "core/provider.h"
#include "core/reasoning.h"

namespace rasat {
// Tanimi src/core/reasoning.cpp'de (agent_loop.cpp build_request ayni ilani kullanir).
void reasoning_request_fields(const std::string &model, const std::string &effort, cJSON *root);
} // namespace rasat

namespace {

int g_checks = 0;
int g_fail = 0;

void check_impl(bool ok, const std::string &what, int line) {
    ++g_checks;
    if (!ok) {
        ++g_fail;
        std::fprintf(stderr, "FAIL satir %d: %s\n", line, what.c_str());
    }
}

void check_str(const std::string &got, const std::string &want, const char *what, int line) {
    ++g_checks;
    if (got != want) {
        ++g_fail;
        std::fprintf(stderr, "FAIL satir %d: %s\n  beklenen: %s\n  gelen  : %s\n", line, what,
                     want.c_str(), got.c_str());
    }
}

#define CHECK(x) check_impl((x), #x, __LINE__)
#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)

const rasat::ProviderInfo &prov(const char *id) {
    const rasat::ProviderInfo *p = rasat::find_provider(id);
    static rasat::ProviderInfo empty;
    if (p == 0) {
        std::fprintf(stderr, "FAIL: saglayici bulunamadi: %s\n", id);
        ++g_fail;
        return empty;
    }
    return *p;
}

std::string join(const std::vector<std::string> &v) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i != 0)
            out += ",";
        out += v[i];
    }
    return out;
}

std::string levels(const char *provider, const char *model) {
    return join(rasat::supported_efforts(prov(provider), model));
}

const char *const kCompat = "none,minimal,low,medium,high,xhigh,max";

// ---------------------------------------------------------------- kademeler

void test_ladders_opencode_go() {
    // Hermes opencode-zen/__init__.py:102-127 (OpenCodeGoProfile).
    CHECK_STR(levels("opencode-go", "deepseek-v4.1-flash"), "none,low,medium,high,max");
    CHECK_STR(levels("opencode-go", "deepseek-v4-pro"), "none,low,medium,high,max");
    CHECK_STR(levels("opencode-go", "deepseek-flash"), "none,low,medium,high,max");
    CHECK_STR(levels("opencode-go", "glm-5.2"), "high,max");
    CHECK_STR(levels("opencode-go", "kimi-k2.6"), "low,medium,high");
    // Go aktariminda bu modeller HICBIR reasoning alani almaz.
    CHECK_STR(levels("opencode-go", "kimi-k3"), "");
    CHECK_STR(levels("opencode-go", "glm-5.3"), "");
    CHECK_STR(levels("opencode-go", "mimo-v2.5-pro"), "");
    // Anthropic Messages / Responses kablosu v0.1 kapsam disi.
    CHECK_STR(levels("opencode-go", "qwen3.8-max"), "");
    CHECK_STR(levels("opencode-go", "claude-opus-5"), "");
    CHECK_STR(levels("opencode-go", "gpt-5.6-luna"), "");
    // "opencode-go/" oneki model adindan atilir (Hermes _flat_model_name).
    CHECK_STR(levels("opencode-go", "opencode-go/deepseek-v4.1-flash"), "none,low,medium,high,max");
}

void test_ladders_zen_and_native() {
    // Hermes opencode-zen/__init__.py:121-127: yalniz Ox Alpha.
    CHECK_STR(levels("opencode-zen", "x-preview-f-free"), "low,high,max");
    CHECK_STR(levels("opencode-zen", "kimi-k2.6"), "");
    CHECK_STR(levels("opencode-zen", "gemini-3.8-flash"), "");
    // Hermes deepseek/__init__.py:28-51: V4+ ve deepseek-flash; V3 disarida.
    CHECK_STR(levels("deepseek", "deepseek-v4-pro"), "none,low,medium,high,max");
    CHECK_STR(levels("deepseek", "deepseek-flash"), "none,low,medium,high,max");
    CHECK_STR(levels("deepseek", "deepseek-v3-0324"), "");
    // Hermes kimi-coding/__init__.py:54-65 + reasoning_effort.py:58-60/153-161.
    CHECK_STR(levels("kimi-coding", "kimi-k3"), "low,high,max");
    CHECK_STR(levels("kimi-coding", "k3-256k"), "low,high,max");
    CHECK_STR(levels("kimi-coding", "kimi-k2.6"), "low,medium,high");
    CHECK_STR(levels("kimi-coding", "kimi-for-coding"), "low,medium,high");
    // Hermes zai/__init__.py:31-70.
    CHECK_STR(levels("zai", "glm-5.3"), "low,medium,high,max");
    CHECK_STR(levels("zai", "glm-5.3-flash"), "low,medium,high,max");
    CHECK_STR(levels("zai", "glm-5.2"), "high,max");
    CHECK_STR(levels("zai", "glm-5.1"), "");
}

void test_ladders_compat_routes() {
    // Hermes openrouter:152-204 (giris klempi OPENAI_COMPAT_WIRE_EFFORTS).
    CHECK_STR(levels("openrouter", "anthropic/claude-opus-5"), kCompat);
    CHECK_STR(levels("openrouter", "openai/gpt-6.2-sol"), kCompat);
    // Hermes custom:33-84, fireworks:14-26, deepinfra:15-30 (ust duzey reasoning_effort).
    CHECK_STR(levels("custom", "herhangi-bir-model"), kCompat);
    CHECK_STR(levels("fireworks", "accounts/fireworks/models/glm-5p2"), kCompat);
    CHECK_STR(levels("deepinfra", "deepseek-ai/DeepSeek-V3.2"), kCompat);
    CHECK_STR(levels("ollama", "llama3.2"), kCompat);
    // Hermes ollama-cloud/__init__.py:18-35.
    CHECK_STR(levels("ollama-cloud", "gpt-oss:120b"), "none,low,medium,high,max");
    // Hermes gemini_model_family.py:110-114 + reasoning_effort.py:95-97.
    CHECK_STR(levels("google", "gemini-4-neon"), "low,medium,high,xhigh");
    CHECK_STR(levels("google", "gemini-4-hydrogen"), "low,medium,high,xhigh");
    CHECK_STR(levels("google", "gemini-4-argon"), "low,medium,high");
    CHECK_STR(levels("google", "gemini-2.5-pro"), "");
    // Reasoning alani gondermeyen / v0.1 kapsami disi kablolar.
    CHECK_STR(levels("anthropic", "claude-opus-5"), "");
    CHECK_STR(levels("minimax", "MiniMax-M3"), "");
    CHECK_STR(levels("openai", "gpt-6.2-sol"), "");
    CHECK_STR(levels("xai", "grok-4.6"), "");
    CHECK_STR(levels("mistral", "mistral-large-2411"), "");
    CHECK_STR(levels("groq", "llama-3.3-70b"), "");
    CHECK_STR(levels("nvidia", "nvidia/nemotron-3-ultra-550b-a55b"), "");
    CHECK_STR(levels("huggingface", "moonshotai/Kimi-K2.5"), "");
    // LM Studio secenekleri canli sondadan gelir (v0.1: sonda yok).
    CHECK_STR(levels("lmstudio", "qwen3-8b"), "");
}

// ---------------------------------------------------------------- normalize

void test_normalize_synonyms() {
    const rasat::ProviderInfo &go = prov("opencode-go");
    std::string out;
    std::string err;

    // Bos girdi: varsayilan ("") gecerlidir, hata yok.
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "", out, err));
    CHECK_STR(out, "");
    CHECK(err.empty());

    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "HIGH", out, err));
    CHECK_STR(out, "high");
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "  Yüksek  ", out, err));
    CHECK_STR(out, "high");
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "yüksek", out, err));
    CHECK_STR(out, "high");
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "orta", out, err));
    CHECK_STR(out, "medium");
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "düşük", out, err));
    CHECK_STR(out, "low");
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "en yüksek", out, err));
    CHECK_STR(out, "max");
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "maks", out, err));
    CHECK_STR(out, "max");
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "yok", out, err));
    CHECK_STR(out, "none");
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "kapalı", out, err));
    CHECK_STR(out, "none");

    // Hermes satir ici eslemeleri (reasoning_effort.py:58-60/83-84).
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "xhigh", out, err));
    CHECK_STR(out, "max");
    // ultra hicbir kabloda yok; merdivenin tepesine duser (reasoning_effort.py:22-25).
    CHECK(rasat::normalize_effort(go, "deepseek-v4.1-flash", "ultra", out, err));
    CHECK_STR(out, "max");
    CHECK(rasat::normalize_effort(prov("kimi-coding"), "kimi-k3", "medium", out, err));
    CHECK_STR(out, "high");
    CHECK(rasat::normalize_effort(prov("opencode-zen"), "x-preview-f-free", "xhigh", out, err));
    CHECK_STR(out, "max");
}

void test_normalize_rejects() {
    const rasat::ProviderInfo &go = prov("opencode-go");
    std::string out;
    std::string err;

    // Yazim hatasi: acik Turkce hata (dogru Turkce karakterler), desteklenenler listelenir.
    CHECK(!rasat::normalize_effort(go, "deepseek-v4.1-flash", "hgih", out, err));
    CHECK(err.find("ge\xC3\xA7" "ersiz d\xC3\xBC\xC5\x9F\xC3\xBCnme seviyesi") !=
          std::string::npos);
    CHECK(err.find("none, low, medium, high, max") != std::string::npos);
    CHECK_STR(out, "");

    // Kademede var ama bu modelde yok: acik hata (sessiz kirpma yok).
    CHECK(!rasat::normalize_effort(go, "glm-5.2", "low", out, err));
    CHECK(err.find("desteklenmeyen d\xC3\xBC\xC5\x9F\xC3\xBCnme seviyesi") != std::string::npos);
    CHECK(err.find("high, max") != std::string::npos);

    // Model hic seviye tasimiyor.
    CHECK(!rasat::normalize_effort(go, "kimi-k3", "high", out, err));
    CHECK(err.find("desteklemiyor") != std::string::npos);
    CHECK(err.find("sa\xC4\x9Flay\xC4\xB1" "c\xC4\xB1: opencode-go") != std::string::npos);
    CHECK(err.find("kimi-k3") != std::string::npos);
    // ASCII yazim geri gelmesin: kullaniciya gorunen metin tam Turkce olmali.
    CHECK(err.find("gecersiz") == std::string::npos);
    CHECK(err.find("saglayici") == std::string::npos);
    CHECK(err.find("dusunme") == std::string::npos);
}

// ---------------------------------------------------------------- istek alanlari

cJSON *request_fields(const char *model, const char *effort) {
    cJSON *root = cJSON_CreateObject();
    rasat::reasoning_request_fields(model, effort, root);
    return root;
}

std::string dump(cJSON *root) {
    char *s = cJSON_PrintUnformatted(root);
    std::string out = (s != 0) ? std::string(s) : std::string();
    if (s != 0)
        cJSON_free(s);
    return out;
}

void test_request_fields_deepseek() {
    cJSON *r = request_fields("deepseek-v4.1-flash", "high");
    CHECK_STR(dump(r), "{\"reasoning_effort\":\"high\"}");
    cJSON_Delete(r);

    // "none": yalniz thinking kapali (Hermes deepseek/__init__.py:44-50).
    r = request_fields("deepseek-v4.1-flash", "none");
    CHECK_STR(dump(r), "{\"thinking\":{\"type\":\"disabled\"}}");
    cJSON_Delete(r);

    // guvenlik agi: bu modelde olmayan "low" yukari kirpilmaz, high'a duser.
    r = request_fields("deepseek-v4.1-flash", "ultra");
    CHECK_STR(dump(r), "{\"reasoning_effort\":\"max\"}");
    cJSON_Delete(r);
}

void test_request_fields_empty_is_untouched() {
    // Bos seviye: HICBIR alan eklenmez (bugunku istek birebir korunur).
    cJSON *r = request_fields("deepseek-v4.1-flash", "");
    CHECK_STR(dump(r), "{}");
    cJSON_Delete(r);
    r = request_fields("glm-5.2", "   ");
    CHECK_STR(dump(r), "{}");
    cJSON_Delete(r);
    // Gemini 4 dali bos seviyede de varsayilan "medium" yazmamali.
    r = request_fields("gemini-4-neon", "");
    CHECK_STR(dump(r), "{}");
    cJSON_Delete(r);
    // OpenRouter / Kimi / genel dallar.
    r = request_fields("anthropic/claude-opus-5", "  ");
    CHECK_STR(dump(r), "{}");
    cJSON_Delete(r);
    r = request_fields("kimi-k3", "");
    CHECK_STR(dump(r), "{}");
    cJSON_Delete(r);
}

void test_request_fields_kimi_glm_ox() {
    // Kimi: effort ile thinking AYNI ANDA gitmez (kimi-coding:54-65).
    cJSON *r = request_fields("kimi-k3", "high");
    CHECK_STR(dump(r), "{\"reasoning_effort\":\"high\"}");
    cJSON_Delete(r);
    r = request_fields("kimi-k2.6", "none");
    CHECK_STR(dump(r), "{\"thinking\":{\"type\":\"disabled\"}}");
    cJSON_Delete(r);
    // GLM-5.3 yelpazesi ve GLM-5.2 tabani.
    r = request_fields("glm-5.3", "low");
    CHECK_STR(dump(r), "{\"reasoning_effort\":\"low\"}");
    cJSON_Delete(r);
    r = request_fields("glm-5.2", "low");
    CHECK_STR(dump(r), "{\"reasoning_effort\":\"high\"}");
    cJSON_Delete(r);
    // Ox Alpha: thinking kapatilamaz; yalniz effort.
    r = request_fields("x-preview-f-free", "xhigh");
    CHECK_STR(dump(r), "{\"reasoning_effort\":\"max\"}");
    cJSON_Delete(r);
}

void test_request_fields_openrouter_shape() {
    // OpenRouter: ust duzey `reasoning` nesnesi (openrouter:188-195).
    cJSON *r = request_fields("anthropic/claude-opus-5", "high");
    CHECK_STR(dump(r), "{\"reasoning\":{\"enabled\":true,\"effort\":\"high\"}}");
    cJSON_Delete(r);
    r = request_fields("openai/gpt-6.2-sol", "none");
    CHECK_STR(dump(r), "{\"reasoning\":{\"enabled\":false}}");
    cJSON_Delete(r);
    // Saglayici oneki olmayan yol (Fireworks katalog kimligi) ust duzey alan kullanir.
    r = request_fields("accounts/fireworks/models/glm-5p2", "high");
    CHECK_STR(dump(r), "{\"reasoning_effort\":\"high\"}");
    cJSON_Delete(r);
}

void test_request_fields_gemini_and_generic() {
    // Gemini 4: extra_body.google.thinking_config (gemini_model_family.py:101-150).
    cJSON *r = request_fields("gemini-4-neon", "xhigh");
    CHECK_STR(dump(r),
              "{\"extra_body\":{\"google\":{\"thinking_config\":{\"include_thoughts\":true,"
              "\"thinking_level\":\"xhigh\"}}}}");
    cJSON_Delete(r);
    r = request_fields("gemini-4-argon", "max");
    CHECK_STR(dump(r),
              "{\"extra_body\":{\"google\":{\"thinking_config\":{\"include_thoughts\":true,"
              "\"thinking_level\":\"high\"}}}}");
    cJSON_Delete(r);
    r = request_fields("gemini-4-neon", "none");
    CHECK_STR(dump(r),
              "{\"extra_body\":{\"google\":{\"thinking_config\":{\"include_thoughts\":false,"
              "\"thinking_level\":\"low\"}}}}");
    cJSON_Delete(r);
    // Genel OpenAI uyumlu uc: Turkce girdi de kabul edilir, ust duzey alan.
    r = request_fields("bilinmeyen-model", "yüksek");
    CHECK_STR(dump(r), "{\"reasoning_effort\":\"high\"}");
    cJSON_Delete(r);
    r = request_fields("bilinmeyen-model", "yok");
    CHECK_STR(dump(r), "{\"reasoning_effort\":\"none\"}");
    cJSON_Delete(r);
}

} // namespace

int main() {
    test_ladders_opencode_go();
    test_ladders_zen_and_native();
    test_ladders_compat_routes();
    test_normalize_synonyms();
    test_normalize_rejects();
    test_request_fields_deepseek();
    test_request_fields_empty_is_untouched();
    test_request_fields_kimi_glm_ox();
    test_request_fields_openrouter_shape();
    test_request_fields_gemini_and_generic();

    std::printf("%d/%d PASS\n", g_checks - g_fail, g_checks);
    return g_fail == 0 ? 0 : 1;
}
