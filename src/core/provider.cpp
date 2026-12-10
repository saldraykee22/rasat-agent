// Rasat Agent — saglayici kaydi (v0.1) uygulamasi.
//
// Veri kaynagi (salt-okuma): Hermes Agent v0.23.6 kaynak agaci
//   (yerel hermes-agent kaynak agaci; https://github.com/NousResearch/hermes-agent)
// Base URL / anahtar ortam degiskeni / model kimlikleri UYDURULMAZ; her satirin
// kaynagi rapor dosyasinda dosya:satir olarak listelenir. OAuth/SDK gerektiren
// saglayicilar (bedrock, vertex, azure, codex/codex OAuth, qwen-oauth, nous,
// minimax-oauth) v0.1 kapsami disidir.
//
// Kablo secimi: Hermes hermes_cli/models.py `_OPENCODE_API_MODE_PREFIXES`
// (opencode-go / opencode-zen icin model onekine gore Responses / Messages).
#include "provider.h"

#include <string>
#include <vector>

#include "cJSON.h"
#include "config.h"
#include "text.h"

namespace rasat {

namespace {

ProviderInfo make(const char *id, const char *display, const char *base_url, const char *key_env,
                  std::initializer_list<const char *> key_env_alt, const char *base_url_env,
                  WireApi wire, AuthStyle auth, bool opencode_family,
                  std::initializer_list<const char *> aliases,
                  std::initializer_list<const char *> models, const char *default_model) {
    ProviderInfo p;
    p.id = id;
    p.display = display;
    p.base_url = base_url;
    p.key_env = key_env;
    for (const char *v : key_env_alt)
        p.key_env_alt.push_back(v);
    p.base_url_env = base_url_env;
    p.default_wire = wire;
    p.auth = auth;
    for (const char *a : aliases)
        p.aliases.push_back(a);
    for (const char *m : models)
        p.models.push_back(m);
    p.default_model = (default_model != 0) ? default_model
                                           : (p.models.empty() ? std::string() : p.models[0]);
    p.live_models = !p.base_url.empty();
    p.opencode_family = opencode_family;
    return p;
}

// Kayit: ilk sirada opencode-go (varsayilan). Statik model listeleri Hermes
// hermes_cli/models_catalog_static.py `_PROVIDER_MODELS` ve plugin profillerinin
// `fallback_models` alanlarindan alinmistir. Listesi Hermes'te yalniz canli
// kesifle (models.dev) gelen saglayicilarda statik liste BOS birakildi.
//
// DIKKAT (XP/Win2000): fonksiyon ici onemsiz baslatmali static YASAK
// (__cxa_guard -> Vista+ kosul degiskeni importu). Bu yuzden kayit namespace
// duzeyinde tutulur ve duz bayrakla bir kez doldurulur.
std::vector<ProviderInfo> providers;
bool providers_loaded = false;

std::vector<ProviderInfo> &registry() {
    if (providers_loaded)
        return providers;

    providers.push_back(make(
        "opencode-go", "OpenCode Go", "https://opencode.ai/zen/go/v1", "OPENCODE_GO_API_KEY",
        {"OPENCODE_API_KEY"}, "OPENCODE_GO_BASE_URL", WireApi::ChatCompletions, AuthStyle::Bearer,
        true, {"go", "opencode-go-sub"},
        {
            // Hermes listesi (models_catalog_static.py:305) + mevcut Rasat varsayilani.
            "deepseek-v4.1-flash", "kimi-k3", "kimi-k2.7-code", "kimi-k2.6", "kimi-k2.5",
            "gpt-5.6-luna", "grok-4.5", "glm-5.3", "glm-5.3-flash", "glm-5.2", "glm-5.1", "glm-5",
            "mimo-v2.5-pro", "mimo-v2.5", "mimo-v2-pro", "mimo-v2-omni", "minimax-m3",
            "minimax-m2.7", "minimax-m2.5", "deepseek-v4-pro", "deepseek-v4-flash", "qwen3.8-max",
            "qwen3.7-max", "qwen3.7-plus", "qwen3.6-plus", "qwen3.5-plus", "hy3", "hy3-preview",
            "muse-spark-1.2-contributor", "muse-spark-1.3-contributor",
        },
        "deepseek-v4.1-flash"));

    providers.push_back(make(
        "opencode-zen", "OpenCode Zen", "https://opencode.ai/zen/v1", "OPENCODE_ZEN_API_KEY", {},
        "OPENCODE_ZEN_BASE_URL", WireApi::ChatCompletions, AuthStyle::Bearer, true,
        {"opencode", "zen"},
        {
            "x-preview-f-free", "kimi-k3", "kimi-k2.5", "kimi-k2.6", "gpt-5.6-sol", "gpt-5.6-terra",
            "gpt-5.6-luna", "gpt-5.5", "gpt-5.5-pro", "gpt-5.4-pro", "gpt-5.4", "gpt-5.4-mini",
            "gpt-5.4-nano", "gpt-5.3-codex", "gpt-5.3-codex-spark", "gpt-5.2", "gpt-5.2-codex",
            "gpt-5.1", "gpt-5.1-codex", "gpt-5.1-codex-max", "gpt-5.1-codex-mini", "gpt-5",
            "gpt-5-codex", "gpt-5-nano", "claude-fable-5", "claude-opus-5", "claude-sonnet-5",
            "claude-opus-4-8", "claude-opus-4-7", "claude-opus-4-6", "claude-opus-4-5",
            "claude-sonnet-4-6", "claude-sonnet-4-5", "claude-sonnet-4", "claude-haiku-4-5",
            "gemini-3.8-flash", "gemini-3.7-flash", "gemini-3.6-flash", "gemini-3.5-flash",
            "gemini-3.5-flash-lite", "gemini-3.1-pro", "gemini-3-flash", "grok-4.6", "grok-4.5",
            "grok-build-0.1", "muse-spark-1.2", "minimax-m3", "minimax-m2.7", "minimax-m2.5",
            "glm-5.3", "glm-5.3-flash", "glm-5.2", "glm-5.1", "glm-5", "kimi-k2.7-code",
            "deepseek-v4-pro", "deepseek-v4-flash", "qwen3.6-plus", "qwen3.5-plus", "big-pickle",
            "mimo-v2.5-free", "nemotron-3-ultra-free", "nemotron-3.5-lightning-free",
            "muse-spark-1.2-contributor-free", "muse-spark-1.3-contributor-free",
        },
        "x-preview-f-free"));

    providers.push_back(make(
        "openrouter", "OpenRouter", "https://openrouter.ai/api/v1", "OPENROUTER_API_KEY", {},
        "OPENROUTER_BASE_URL", WireApi::ChatCompletions, AuthStyle::Bearer, false, {"openrouter-ai"},
        {
            "anthropic/claude-fable-5.2", "anthropic/claude-fable-5.1", "anthropic/claude-fable-5",
            "anthropic/claude-opus-5.5", "anthropic/claude-opus-5", "anthropic/claude-opus-5-fast",
            "anthropic/claude-opus-4.8", "anthropic/claude-opus-4.8-fast",
            "anthropic/claude-sonnet-5.5", "anthropic/claude-sonnet-5", "anthropic/claude-haiku-5.5",
            "anthropic/claude-haiku-4.5", "openai/gpt-6.2-astra", "openai/gpt-6.2-astra-pro",
            "openai/gpt-6.2-sol", "openai/gpt-6.2-sol-pro", "openai/gpt-6-astra",
            "openai/gpt-6-astra-fast", "openai/gpt-6-astra-flex", "openai/gpt-6-astra-pro",
            "openai/gpt-6-astra-pro-fast", "openai/gpt-6-astra-pro-flex", "openai/gpt-6.1-sol",
            "openai/gpt-6.1-sol-pro", "openai/gpt-6.1-terra", "openai/gpt-6-sol",
            "openai/gpt-6-sol-pro", "openai/gpt-6-luna", "openai/gpt-6-luna-pro", "openai/gpt-5.5",
            "openai/gpt-5.5-pro", "openai/gpt-5.4-mini", "google/gemini-4-neon",
            "google/gemini-4-hydrogen", "google/gemini-4-carbon", "google/gemini-4-argon",
            "google/gemini-3.1-pro-preview", "google/gemini-3.8-flash", "google/gemini-3.7-flash",
            "x-ai/grok-4.7", "x-ai/grok-4.6", "deepseek/deepseek-v4-pro",
            "deepseek/deepseek-v4-pro-0813", "deepseek/deepseek-v4.1-flash",
            "deepseek/deepseek-v4.1-flash-1017", "deepseek/deepseek-v4-flash-0731",
            "qwen/qwen3.8-max-0902", "qwen/qwen3.8-flash", "moonshotai/kimi-k3",
            "minimax/minimax-m3", "z-ai/glm-5.3", "z-ai/glm-5.3-flash", "z-ai/glm-5.3-flashx",
            "z-ai/glm-5.2", "xiaomi/mimo-v2.6-pro", "xiaomi/mimo-v2.6-flash",
            "xiaomi/mimo-v2.6-pro-ultraspeed", "xiaomi/mimo-v2.5-pro", "tencent/hy4-preview",
            "tencent/hy3", "stepfun/step-3.7-flash", "nvidia/nemotron-3-super-120b-a12b",
            "meta/muse-spark-1.2", "meta/muse-spark-1.3", "sakana/fugu-ultra",
            "upstage/solar-pro4", "upstage/solar-mini4", "openrouter/pareto-code",
            "stealth/union-alpha", "stealth/space-bunny-alpha",
        },
        "anthropic/claude-fable-5.2"));

    providers.push_back(make(
        "deepseek", "DeepSeek", "https://api.deepseek.com/v1", "DEEPSEEK_API_KEY", {},
        "DEEPSEEK_BASE_URL", WireApi::ChatCompletions, AuthStyle::Bearer, false, {"deep-seek"},
        {"deepseek-flash", "deepseek-v4-pro"}, "deepseek-flash"));

    providers.push_back(make(
        "anthropic", "Anthropic", "https://api.anthropic.com", "ANTHROPIC_API_KEY",
        {"ANTHROPIC_TOKEN", "CLAUDE_CODE_OAUTH_TOKEN"}, "", WireApi::AnthropicMessages,
        AuthStyle::XApiKey, false, {"claude", "claude-code"},
        {
            "claude-fable-5-2", "claude-fable-5-1", "claude-fable-5", "claude-opus-5-5",
            "claude-opus-5", "claude-sonnet-5-5", "claude-sonnet-5", "claude-haiku-5-5",
            "claude-opus-4-8", "claude-opus-4-7", "claude-opus-4-6", "claude-sonnet-4-6",
            "claude-opus-4-5-20251101", "claude-sonnet-4-5-20250929", "claude-opus-4-20250514",
            "claude-sonnet-4-20250514", "claude-haiku-4-5-20251001",
        },
        "claude-fable-5-2"));

    providers.push_back(make(
        "openai", "OpenAI", "https://api.openai.com/v1", "OPENAI_API_KEY", {}, "OPENAI_BASE_URL",
        WireApi::Responses, AuthStyle::Bearer, false, {"openai-api"},
        {
            "gpt-6.2-sol", "gpt-6.2-astra", "gpt-6.1-sol", "gpt-6.1-sol-pro", "gpt-6-sol",
            "gpt-6-sol-pro", "gpt-6-luna", "gpt-6-luna-pro", "gpt-5.6-sol", "gpt-5.6-sol-pro",
            "gpt-5.6-terra", "gpt-5.6-terra-pro", "gpt-5.6-luna", "gpt-5.6-luna-pro", "gpt-5.5",
            "gpt-5.5-pro", "gpt-5.4", "gpt-5.4-mini", "gpt-5.4-nano", "gpt-5-mini",
            "gpt-5.3-codex", "gpt-4.1", "gpt-4o", "gpt-4o-mini",
        },
        "gpt-6.2-sol"));

    providers.push_back(make("xai", "xAI", "https://api.x.ai/v1", "XAI_API_KEY", {},
                             "XAI_BASE_URL", WireApi::Responses, AuthStyle::Bearer, false,
                             {"grok", "x-ai", "x.ai"},
                             {"grok-4.6", "grok-4.5", "grok-composer-2.5-fast", "grok-build-0.1",
                              "grok-4.3", "grok-4.20-0309-reasoning",
                              "grok-4.20-0309-non-reasoning", "grok-4.20-multi-agent-0309"},
                             "grok-4.6"));

    // Gemini: OpenAI uyumlu uc (Hermes evals/reasoning_replay/harness.py: gemini-openai).
    providers.push_back(make(
        "google", "Google Gemini", "https://generativelanguage.googleapis.com/v1beta/openai",
        "GOOGLE_API_KEY", {"GEMINI_API_KEY"}, "GEMINI_BASE_URL", WireApi::ChatCompletions,
        AuthStyle::Bearer, false, {"gemini"}, {}, ""));

    providers.push_back(make(
        "kimi-coding", "Kimi / Moonshot", "https://api.moonshot.ai/v1", "KIMI_API_KEY",
        {"KIMI_CODING_API_KEY"}, "KIMI_BASE_URL", WireApi::ChatCompletions, AuthStyle::Bearer,
        false, {"kimi", "moonshot", "kimi-for-coding"},
        {"kimi-k3", "kimi-k2.7-code", "kimi-k2.6", "kimi-k2.5", "kimi-for-coding",
         "kimi-for-coding-highspeed", "kimi-k2-thinking", "kimi-k2-thinking-turbo",
         "kimi-k2-turbo-preview", "kimi-k2-0905-preview"},
        "kimi-k3"));

    providers.push_back(make(
        "zai", "Z.AI / GLM", "https://api.z.ai/api/paas/v4", "GLM_API_KEY",
        {"ZAI_API_KEY", "Z_AI_API_KEY"}, "GLM_BASE_URL", WireApi::ChatCompletions,
        AuthStyle::Bearer, false, {"glm", "z-ai", "z.ai", "zhipu"},
        {"glm-5.3", "glm-5.3-flash", "glm-5.2", "glm-5.1", "glm-5", "glm-5v-turbo", "glm-5-turbo",
         "glm-4.7", "glm-4.5", "glm-4.5-flash"},
        "glm-5.3"));

    providers.push_back(make(
        "minimax", "MiniMax", "https://api.minimax.io/anthropic", "MINIMAX_API_KEY", {},
        "MINIMAX_BASE_URL", WireApi::AnthropicMessages, AuthStyle::Bearer, false, {"mini-max"},
        {"MiniMax-M3", "MiniMax-M2.7", "MiniMax-M2.5", "MiniMax-M2.1", "MiniMax-M2"}, "MiniMax-M3"));

    providers.push_back(make(
        "mistral", "Mistral AI", "https://api.mistral.ai/v1", "MISTRAL_API_KEY", {}, "",
        WireApi::ChatCompletions, AuthStyle::Bearer, false, {}, {}, ""));

    providers.push_back(make(
        "groq", "Groq", "https://api.groq.com/openai/v1", "GROQ_API_KEY", {}, "",
        WireApi::ChatCompletions, AuthStyle::Bearer, false, {}, {}, ""));

    providers.push_back(make(
        "togetherai", "Together AI", "https://api.together.xyz/v1", "TOGETHER_API_KEY", {}, "",
        WireApi::ChatCompletions, AuthStyle::Bearer, false, {"together"}, {}, ""));

    providers.push_back(make(
        "fireworks", "Fireworks AI", "https://api.fireworks.ai/inference/v1", "FIREWORKS_API_KEY",
        {}, "", WireApi::ChatCompletions, AuthStyle::Bearer, false, {"fireworks-ai", "fw"},
        {"accounts/fireworks/models/kimi-k2p6", "accounts/fireworks/models/glm-5p2",
         "accounts/fireworks/models/kimi-k2p7-code"},
        "accounts/fireworks/models/glm-5p2"));

    providers.push_back(make(
        "deepinfra", "DeepInfra", "https://api.deepinfra.com/v1/openai", "DEEPINFRA_API_KEY", {},
        "DEEPINFRA_BASE_URL", WireApi::ChatCompletions, AuthStyle::Bearer, false,
        {"deep-infra", "deepinfra-ai"}, {}, ""));

    providers.push_back(make(
        "novita", "NovitaAI", "https://api.novita.ai/openai/v1", "NOVITA_API_KEY", {},
        "NOVITA_BASE_URL", WireApi::ChatCompletions, AuthStyle::Bearer, false,
        {"novita-ai", "novitaai"},
        {"moonshotai/kimi-k2.5", "minimax/minimax-m2.7", "zai-org/glm-5",
         "deepseek/deepseek-v3-0324", "deepseek/deepseek-r1-0528", "qwen/qwen3-235b-a22b-fp8"},
        "moonshotai/kimi-k2.5"));

    providers.push_back(make(
        "nvidia", "NVIDIA NIM", "https://integrate.api.nvidia.com/v1", "NVIDIA_API_KEY", {},
        "NVIDIA_BASE_URL", WireApi::ChatCompletions, AuthStyle::Bearer, false,
        {"nim", "nvidia-nim", "build-nvidia", "nemotron"},
        {"nvidia/nemotron-3.5-super-vl-120b-a12b", "nvidia/nemotron-3-ultra-550b-a55b",
         "nvidia/nemotron-3-super-120b-a12b", "nvidia/nemotron-3.5-lightning-30b-a3b",
         "nvidia/nemotron-3-nano-omni-30b-a3b-reasoning", "z-ai/glm-5.3", "z-ai/glm-5.2",
         "moonshotai/kimi-k2.6", "minimaxai/minimax-m3"},
        "nvidia/nemotron-3.5-super-vl-120b-a12b"));

    providers.push_back(make(
        "huggingface", "Hugging Face", "https://router.huggingface.co/v1", "HF_TOKEN", {},
        "HF_BASE_URL", WireApi::ChatCompletions, AuthStyle::Bearer, false,
        {"hf", "hugging-face", "huggingface-hub"},
        {"moonshotai/Kimi-K2.5", "Qwen/Qwen3.5-397B-A17B", "Qwen/Qwen3.5-35B-A3B",
         "deepseek-ai/DeepSeek-V3.2", "MiniMaxAI/MiniMax-M2.5", "zai-org/GLM-5",
         "XiaomiMiMo/MiMo-V2-Flash", "moonshotai/Kimi-K2-Thinking", "moonshotai/Kimi-K2.6"},
        "moonshotai/Kimi-K2.5"));

    providers.push_back(make(
        "ollama-cloud", "Ollama Cloud", "https://ollama.com/v1", "OLLAMA_API_KEY", {},
        "OLLAMA_BASE_URL", WireApi::ChatCompletions, AuthStyle::Bearer, false, {"ollama_cloud"}, {},
        ""));

    providers.push_back(make("lmstudio", "LM Studio", "http://127.0.0.1:1234/v1", "LM_API_KEY",
                             {}, "LM_BASE_URL", WireApi::ChatCompletions, AuthStyle::None, false,
                             {"lm-studio", "lm_studio"}, {}, ""));

    providers.push_back(make("ollama", "Ollama (yerel)", "http://127.0.0.1:11434/v1", "", {}, "",
                             WireApi::ChatCompletions, AuthStyle::None, false, {"ollama-local"},
                             {}, ""));

    providers.push_back(make("custom", "Ozel uc (OpenAI uyumlu)", "", "RASAT_API_KEY", {}, "",
                             WireApi::ChatCompletions, AuthStyle::Bearer, false, {"local", "vllm"},
                             {}, ""));

    providers_loaded = true;
    return providers;
}

std::string lower_ascii_local(const std::string &s) {
    std::string out = s;
    for (size_t i = 0; i < out.size(); ++i) {
        char c = out[i];
        if (c >= 'A' && c <= 'Z')
            out[i] = (char)(c - 'A' + 'a');
    }
    return out;
}

std::string strip_provider_prefix(const std::string &model) {
    size_t slash = model.find('/');
    if (slash == std::string::npos || slash == 0)
        return model;
    const std::string head = lower_ascii_local(model.substr(0, slash));
    if (head == "opencode-go" || head == "opencode-zen" || head == "opencode")
        return model.substr(slash + 1);
    return model;
}

bool has_prefix(const std::string &s, const char *p) { return s.compare(0, std::char_traits<char>::length(p), p) == 0; }

bool any_prefix(const std::string &s, const char *const *prefixes, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (has_prefix(s, prefixes[i]))
            return true;
    }
    return false;
}

// opencode ailesi icin Hermes hermes_cli/models.py `_OPENCODE_API_MODE_PREFIXES`.
WireApi opencode_wire(const std::string &family, const std::string &model_lower) {
    static const char *const go_resp[] = {"gpt-", "grok-", "muse-spark"};
    static const char *const go_anth[] = {"claude-", "minimax-", "qwen", "union-alpha"};
    static const char *const zen_resp[] = {"gpt-", "grok-", "muse-spark"};
    static const char *const zen_anth_first[] = {"claude-", "union-alpha"};
    static const char *const zen_anth_last[] = {"qwen"};
    if (family == "opencode-go") {
        if (any_prefix(model_lower, go_resp, sizeof go_resp / sizeof go_resp[0]))
            return WireApi::Responses;
        if (any_prefix(model_lower, go_anth, sizeof go_anth / sizeof go_anth[0]))
            return WireApi::AnthropicMessages;
        return WireApi::ChatCompletions;
    }
    if (family == "opencode-zen") {
        if (any_prefix(model_lower, zen_anth_first, sizeof zen_anth_first / sizeof zen_anth_first[0]))
            return WireApi::AnthropicMessages;
        if (any_prefix(model_lower, zen_resp, sizeof zen_resp / sizeof zen_resp[0]))
            return WireApi::Responses;
        if (any_prefix(model_lower, zen_anth_last, sizeof zen_anth_last / sizeof zen_anth_last[0]))
            return WireApi::AnthropicMessages;
        return WireApi::ChatCompletions;
    }
    return WireApi::ChatCompletions;
}

bool strict_reasoning_route(const std::string &provider_id) {
    // Hermes agent/message_sanitization.py `_REASONING_CARRIER_ROUTES`: bu rotalar
    // reasoning_content/reasoning/reasoning_details alanlarini 400/422 ile reddeder.
    return provider_id == "mistral" || provider_id == "groq" || provider_id == "cerebras" ||
           provider_id == "sambanova";
}

void strip_reasoning_fields(cJSON *root) {
    cJSON *messages = cJSON_GetObjectItemCaseSensitive(root, "messages");
    if (messages == 0 || !cJSON_IsArray(messages))
        return;
    cJSON *msg = 0;
    cJSON_ArrayForEach(msg, messages) {
        if (!cJSON_IsObject(msg))
            continue;
        cJSON_DeleteItemFromObjectCaseSensitive(msg, "reasoning_content");
        cJSON_DeleteItemFromObjectCaseSensitive(msg, "reasoning");
        cJSON_DeleteItemFromObjectCaseSensitive(msg, "reasoning_details");
    }
}


bool opencode_official_host(const std::string &host) {
    const std::string h = lower_ascii_local(host);
    return h == "opencode.ai" || (h.size() > 11 && h.compare(h.size() - 11, 11, ".opencode.ai") == 0);
}

// Hermes hermes_cli/models.py `normalize_opencode_base_url`: opencode.ai uzerinde
// aile yolu (/zen veya /zen/go) duzeltilir; anthropic_messages icin sondaki /v1
// atilir (Anthropic SDK kendi /v1/messages ekini koyar).
std::string normalize_opencode_prefix(const ProviderInfo &p, const std::string &host,
                                      const std::string &prefix, bool anthropic) {
    std::string path = prefix;
    while (!path.empty() && path[path.size() - 1] == '/')
        path.erase(path.size() - 1);
    const bool official = opencode_official_host(host);
    const bool v1 = path.size() >= 3 && path.compare(path.size() - 3, 3, "/v1") == 0;
    std::string bare = v1 ? path.substr(0, path.size() - 3) : path;
    if (official && (bare == "/zen" || bare == "/zen/go") && p.opencode_family) {
        bare = (p.id == "opencode-zen") ? "/zen" : "/zen/go";
        path = bare + (v1 ? "/v1" : "");
    }
    if (anthropic && path.size() >= 3 && path.compare(path.size() - 3, 3, "/v1") == 0)
        path.erase(path.size() - 3);
    return path;
}

} // namespace

const std::vector<ProviderInfo> &all_providers() { return registry(); }

const ProviderInfo *find_provider(const std::string &id_or_alias) {
    const std::string key = lower_ascii_local(trim(id_or_alias));
    if (key.empty())
        return 0;
    const std::vector<ProviderInfo> &list = registry();
    for (size_t i = 0; i < list.size(); ++i) {
        if (lower_ascii_local(list[i].id) == key)
            return &list[i];
    }
    for (size_t i = 0; i < list.size(); ++i) {
        for (size_t k = 0; k < list[i].aliases.size(); ++k) {
            if (lower_ascii_local(list[i].aliases[k]) == key)
                return &list[i];
        }
    }
    return 0;
}

WireApi resolve_wire(const ProviderInfo &p, const std::string &model) {
    const std::string bare = lower_ascii_local(strip_provider_prefix(trim(model)));
    if (p.opencode_family)
        return opencode_wire(p.id, bare);
    return p.default_wire;
}

bool build_wire_request(const Config &cfg, const ProviderInfo &p, const std::string &model,
                        const std::string &chat_request_json, const std::string &session_id,
                        WireRequest &out, std::string &err) {
    out = WireRequest();
    err.clear();

    if (!header_value_safe(cfg.base_url)) {
        err = "base URL'de bosluk/kontrol karakteri var";
        return false;
    }
    BaseUrl base;
    std::string base_err;
    const bool plain_ok = (p.id == "lmstudio" || p.id == "ollama");
    if (!parse_base_url_for_provider(cfg.base_url, plain_ok, base, base_err)) {
        err = "geçersiz base_url: " + base_err;
        return false;
    }
    out.plain_http = base.plain;

    const WireApi wire = resolve_wire(p, model);

    const std::string prefix = p.opencode_family
                                   ? normalize_opencode_prefix(p, base.host, base.path_prefix,
                                                               wire == WireApi::AnthropicMessages)
                                   : base.path_prefix;
    if (wire == WireApi::AnthropicMessages) {
        out.path = prefix + (prefix.size() >= 3 &&
                                     prefix.compare(prefix.size() - 3, 3, "/v1") == 0
                                 ? "/messages"
                                 : "/v1/messages");
    } else {
        out.path = prefix + wire_endpoint_path(wire);
    }

    out.headers.push_back(std::make_pair(std::string("Content-Type"), std::string("application/json")));
    out.headers.push_back(std::make_pair(std::string("Accept"), std::string("text/event-stream")));
    // Hermes agent/anthropic_adapter.py _auth_style + anthropic_endpoints.py: Anthropic
    // Messages kablosunda ucuncu taraf uclar (opencode.ai dahil) anahtari x-api-key ile
    // ister; yalniz MiniMax /anthropic, azure.com, palantirfoundry, commandcode Bearer ister.
    AuthStyle auth = p.auth;
    if (wire == WireApi::AnthropicMessages && auth == AuthStyle::Bearer) {
        std::string norm = cfg.base_url;
        for (size_t i = 0; i < norm.size(); ++i)
            if (norm[i] >= 'A' && norm[i] <= 'Z')
                norm[i] = static_cast<char>(norm[i] - 'A' + 'a');
        const bool needs_bearer =
            norm.compare(0, 32, "https://api.minimax.io/anthropic") == 0 ||
            norm.compare(0, 34, "https://api.minimaxi.com/anthropic") == 0 ||
            norm.find("azure.com") != std::string::npos ||
            base.host == "api.commandcode.ai" ||
            (base.host.size() >= 19 &&
             base.host.compare(base.host.size() - 19, 19, "palantirfoundry.com") == 0);
        if (!needs_bearer)
            auth = AuthStyle::XApiKey;
    }
    if (auth == AuthStyle::XApiKey) {
        std::string header_ok;
        if (!cfg.api_key.empty() && !header_value_safe(cfg.api_key)) {
            err = "API anahtarı geçersiz (boşluk/kontrol karakteri)";
            return false;
        }
        out.headers.push_back(std::make_pair(std::string("x-api-key"), cfg.api_key));
        out.headers.push_back(
            std::make_pair(std::string("anthropic-version"), std::string("2023-06-01")));
    } else if (auth == AuthStyle::Bearer) {
        if (!header_value_safe(cfg.api_key)) {
            err = "API anahtarı geçersiz (boşluk/kontrol karakteri)";
            return false;
        }
        out.headers.push_back(
            std::make_pair(std::string("Authorization"), "Bearer " + cfg.api_key));
    }
    if (p.opencode_family && !session_id.empty())
        out.headers.push_back(std::make_pair(std::string("x-opencode-session"), session_id));

    if (wire == WireApi::ChatCompletions) {
        out.body = chat_request_json;
        if (strict_reasoning_route(p.id) && !out.body.empty()) {
            cJSON *root = cJSON_Parse(out.body.c_str());
            if (root != 0) {
                strip_reasoning_fields(root);
                char *printed = cJSON_PrintUnformatted(root);
                if (printed != 0) {
                    out.body.assign(printed);
                    cJSON_free(printed);
                }
                cJSON_Delete(root);
            }
        }
        return true;
    }

    std::string terr;
    const bool translated = (wire == WireApi::AnthropicMessages)
                                ? translate_request_anthropic(chat_request_json, out.body, terr)
                                : translate_request_responses(chat_request_json, out.body, terr);
    if (!translated) {
        out.body.clear();
        err = terr.empty() ? std::string("istek çevrilemedi") : terr;
        return false;
    }
    return true;
}

} // namespace rasat
