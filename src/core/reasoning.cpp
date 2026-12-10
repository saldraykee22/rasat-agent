// Rasat Agent — dusunme seviyesi (reasoning effort) uygulamasi (v0.1).
//
// Kaynak gercek (salt-okuma): Hermes Agent v0.23.6 (MIT, Nous Research)
//   (yerel hermes-agent kaynak agaci; https://github.com/NousResearch/hermes-agent)
//   agent/reasoning_effort.py
//     :25    EFFORT_LADDER = none,minimal,low,medium,high,xhigh,max,ultra
//     :28    OPENAI_COMPAT_WIRE_EFFORTS (none..max, 7 seviye)
//     :32-36 CODEX_GPT56/LEGACY/ASTRA kademeleri (Responses kablosu; v0.1 kapsam disi)
//     :49-50 XAI_GROK46/LEGACY kademeleri (Responses kablosu; v0.1 kapsam disi)
//     :53    ACTUAL_RELAY_EFFORTS
//     :58-60 KIMI_K3/KIMI_K2 kademeleri + KIMI_K3_OVERRIDES (medium->high, xhigh->max)
//     :64-65 OX_ALPHA_EFFORTS + OX_ALPHA_OVERRIDES (xhigh->max)
//     :74-80 GLM52_EFFORTS (high,max) ve GLM53_EFFORTS (low..max) + xhigh->max
//     :83-84 DEEPSEEK_V4_EFFORTS (low..max) + DEEPSEEK_V4_OVERRIDES (xhigh->max)
//     :87-88 OLLAMA_CLOUD_EFFORTS + OLLAMA_CLOUD_OVERRIDES (xhigh->max)
//     :95-97 GEMINI4_THINKING_LEVELS + GEMINI4_XHIGH_MODELS (hydrogen/neon)
//     :141-150 codex_supported_efforts, :153-161 kimi_supported_efforts
//     :164-194 clamp_effort (once overrides; sonra en yakin DAHA ZAYIF seviye)
//     :285-300 thinking_toggle_extras (thinking + ust duzey reasoning_effort)
//   plugins/model-providers/opencode-zen/__init__.py:102-127 (Go/Zen aile secimi)
//   plugins/model-providers/deepseek/__init__.py:28-51       (thinking + reasoning_effort)
//   plugins/model-providers/kimi-coding/__init__.py:54-65     (thinking XOR reasoning_effort)
//   plugins/model-providers/zai/__init__.py:31-70             (GLM-5.2/5.3 reasoning_effort)
//   plugins/model-providers/custom/__init__.py:33-84          (ust duzey reasoning_effort)
//   plugins/model-providers/fireworks/__init__.py:14-26       (ust duzey reasoning_effort)
//   plugins/model-providers/deepinfra/__init__.py:15-30       (ust duzey reasoning_effort)
//   plugins/model-providers/ollama-cloud/__init__.py:18-35    (ust duzey reasoning_effort)
//   plugins/model-providers/openrouter/__init__.py:152-204    (extra_body.reasoning)
//   agent/gemini_model_family.py:101-150                      (Gemini thinkingConfig)
//   hermes_constants.py:1327-1347 + config_defaults.py "agent" blogu
//     -> config.yaml anahtari: agent.reasoning_effort
//
// KAPSAM (v0.1, proje sozlesmesi): yalniz chat.completions kablosu. Anthropic
// Messages kablosunda seviye UYGULANMAZ (gerekcesi wire_anthropic.cpp'de ve
// raporda: thinking acilinca imzali thinking blogunun gecmiste geri
// gonderilmesi sart, stream_accum imzayi saklamiyor -> ilk arac cagrisindan
// sonra 400). OpenAI Responses kablosu bu iscinin dosya listesinde degil;
// eslemesi raporda SEFE ONERI olarak tam tarif edildi.
#include "reasoning.h"
#include "core/i18n.h"

#include <string>
#include <utility>
#include <vector>

#include "cJSON.h"
#include "text.h"
#include "wire.h"

namespace rasat {

namespace {

// Hermes agent/reasoning_effort.py:25 — kanonik merdiven (dusukten yuksege).
const char *const kLadder[] = {"none", "minimal", "low", "medium", "high", "xhigh", "max", "ultra"};
const size_t kLadderLen = sizeof kLadder / sizeof kLadder[0];

int ladder_index(const std::string &level) {
    for (size_t i = 0; i < kLadderLen; ++i) {
        if (level == kLadder[i])
            return (int)i;
    }
    return -1;
}

bool is_ascii_alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

std::string flat_model(const std::string &model) {
    const std::string m = lower_ascii(trim(model));
    const size_t slash = m.find_last_of('/');
    return (slash == std::string::npos) ? m : m.substr(slash + 1);
}

bool has_token(const std::string &m, std::initializer_list<const char *> tokens) {
    for (const char *t : tokens) {
        if (m.find(t) != std::string::npos)
            return true;
    }
    return false;
}

// Hermes reasoning_effort.py:20/157-161 `_KIMI_K3_SLUG_RE`: "k3" ayirici ile
// eslesir ("k3", "k3-256k", "kimi-k3"); K2 cagindaki adlar ("kimi-k2.6") eslesmez.
bool kimi_k3_slug(const std::string &m) {
    for (size_t i = 0; i + 1 < m.size(); ++i) {
        if (m[i] != 'k' || m[i + 1] != '3')
            continue;
        const bool left_ok = (i == 0) || !is_ascii_alnum(m[i - 1]);
        const bool right_ok = (i + 2 == m.size()) || !is_ascii_alnum(m[i + 2]);
        if (left_ok && right_ok)
            return true;
    }
    return false;
}

// DeepSeek V4+ ve surum etiketsiz "deepseek-flash" (Hermes deepseek/__init__.py:22-38,
// opencode-zen/__init__.py:30-38). V3 ailesi bilincli olarak disarida.
bool deepseek_thinking_model(const std::string &m) {
    if (starts_with(m, "deepseek-v"))
        return !starts_with(m, "deepseek-v3");
    return m == "deepseek-flash";
}

// GLM-5.2 / GLM-5.3 ad varyantlari (Hermes zai/__init__.py:16-17).
bool glm52_model(const std::string &m) { return has_token(m, {"glm-5.2", "glm-5-2", "glm-5p2"}); }
bool glm53_model(const std::string &m) { return has_token(m, {"glm-5.3", "glm-5-3", "glm-5p3"}); }

// Hermes EFFORT_LADDER sirasini koruyan bir seviye kumesi + bildirilmis
// satir ici eslemeler (overrides).
struct EffortSet {
    std::vector<std::string> levels;
    std::vector<std::pair<std::string, std::string> > overrides;
};

EffortSet make_set(std::initializer_list<const char *> levels) {
    EffortSet s;
    for (const char *lv : levels)
        s.levels.push_back(lv);
    return s;
}

EffortSet with_override(EffortSet s, const char *from, const char *to) {
    s.overrides.push_back(std::make_pair(std::string(from), std::string(to)));
    return s;
}

bool has_level(const EffortSet &s, const std::string &level) {
    for (size_t i = 0; i < s.levels.size(); ++i) {
        if (s.levels[i] == level)
            return true;
    }
    return false;
}

// Hermes clamp_effort (reasoning_effort.py:164-194): once overrides, seviye zaten
// destekliyorsa aynen, degilse EN YAKIN DAHA ZAYIF seviye (maliyet asla yukari
// kaymaz). "none" bir dusurme hedefi degildir. Bos sonuc: seviye kullanilamaz.
std::string clamp_level(const EffortSet &s, const std::string &level) {
    if (s.levels.empty() || level.empty())
        return std::string();
    if (has_level(s, level))
        return level;
    for (size_t i = 0; i < s.overrides.size(); ++i) {
        if (s.overrides[i].first == level && has_level(s, s.overrides[i].second))
            return s.overrides[i].second;
    }
    const int want = ladder_index(level);
    if (want < 0)
        return std::string();
    int best = -1;
    int weakest = -1;
    for (size_t i = 0; i < s.levels.size(); ++i) {
        if (s.levels[i] == "none")
            continue; // "none" dusurme hedefi olmaz (reasoning_effort.py:187-191)
        const int idx = ladder_index(s.levels[i]);
        if (idx < 0)
            continue;
        if (weakest < 0 || idx < weakest)
            weakest = idx;
        if (idx < want && (best < 0 || idx > best))
            best = idx;
    }
    if (best >= 0)
        return std::string(kLadder[best]);
    if (weakest >= 0)
        return std::string(kLadder[weakest]);
    return std::string();
}

std::string join_levels(const std::vector<std::string> &levels) {
    std::string out;
    for (size_t i = 0; i < levels.size(); ++i) {
        if (i != 0)
            out += ", ";
        out += levels[i];
    }
    return out;
}

// ---------------------------------------------------------------- aile secimi

// Saglayici + model -> Hermes'in bildirdigi kademe. Bos kume: seviye yok
// (GUI listeyi devre disi birakir; istekte alan yazilmaz).
EffortSet effort_set_for(const ProviderInfo &p, const std::string &model) {
    const std::string pid = lower_ascii(trim(p.id));

    // v0.1: yalniz chat.completions. Anthropic Messages + Responses kablolari
    // bu dalgada kapsam disi (rapor: gerekce + SEFE ONERI).
    if (resolve_wire(p, model) != WireApi::ChatCompletions)
        return EffortSet();

    const std::string m = flat_model(model);

    if (pid == "opencode-go") {
        // Hermes opencode-zen/__init__.py:102-127 `OpenCodeGoProfile`: Go aktariminda
        // yalniz bu aileler reasoning alani alir; digerleri (kimi-k3, glm-5.3, qwen,
        // minimax, ...) HICBIR alan almaz.
        if (glm52_model(m))
            return with_override(make_set({"high", "max"}), "xhigh", "max");
        if (starts_with(m, "kimi-k2"))
            return make_set({"low", "medium", "high"});
        if (deepseek_thinking_model(m))
            return with_override(make_set({"none", "low", "medium", "high", "max"}), "xhigh", "max");
        return EffortSet();
    }
    if (pid == "opencode-zen") {
        // Hermes opencode-zen/__init__.py:121-127: yalniz Ox Alpha (x-preview-f-free).
        if (m == "x-preview-f-free")
            return with_override(make_set({"low", "high", "max"}), "xhigh", "max");
        return EffortSet();
    }
    if (pid == "deepseek") {
        // Hermes deepseek/__init__.py:28-51 (V4+ ve deepseek-flash).
        if (deepseek_thinking_model(m))
            return with_override(make_set({"none", "low", "medium", "high", "max"}), "xhigh", "max");
        return EffortSet();
    }
    if (pid == "kimi-coding") {
        // Hermes kimi-coding/__init__.py:54-65 + reasoning_effort.py:58-60/153-161.
        if (kimi_k3_slug(m))
            return with_override(with_override(make_set({"low", "high", "max"}), "medium", "high"),
                                 "xhigh", "max");
        return make_set({"low", "medium", "high"});
    }
    if (pid == "zai") {
        // Hermes zai/__init__.py:31-70: GLM-5.3 yelpaze, GLM-5.2 yalniz high/max;
        // diger GLM'ler yalniz thinking acar (seviye alani yok).
        if (glm53_model(m))
            return with_override(make_set({"low", "medium", "high", "max"}), "xhigh", "max");
        if (glm52_model(m))
            return with_override(make_set({"high", "max"}), "xhigh", "max");
        return EffortSet();
    }
    if (pid == "openrouter") {
        // Hermes openrouter/__init__.py:152-204: seviye extra_body.reasoning ile gider;
        // giris klempi OPENAI_COMPAT_WIRE_EFFORTS'tur (catalog ayanai ince ayar yapar).
        return make_set({"none", "minimal", "low", "medium", "high", "xhigh", "max"});
    }
    if (pid == "fireworks" || pid == "deepinfra" || pid == "custom" || pid == "ollama") {
        // Hermes fireworks:14-26, deepinfra:15-30, custom:33-84: ust duzey
        // reasoning_effort, OPENAI_COMPAT_WIRE_EFFORTS'a klemplenir. Yerel Ollama
        // Hermes'te "custom" profiline duser; "none" -> reasoning_effort:none.
        return make_set({"none", "minimal", "low", "medium", "high", "xhigh", "max"});
    }
    if (pid == "ollama-cloud") {
        // Hermes ollama-cloud/__init__.py:18-35.
        return with_override(make_set({"none", "low", "medium", "high", "max"}), "xhigh", "max");
    }
    if (pid == "google") {
        // Hermes gemini_model_family.py:110-114: yalniz Gemini 4 thinkingLevel tasir
        // (Hydrogen/denetim ek olarak xhigh). Gemini 2.5/3 seviye degil thinkingBudget.
        if (starts_with(m, "gemini-4")) {
            if (m == "gemini-4-hydrogen" || m == "gemini-4-neon")
                return make_set({"low", "medium", "high", "xhigh"});
            return make_set({"low", "medium", "high"});
        }
        return EffortSet();
    }
    // lmstudio: secenekler canli /api/v0/models sondasindan gelir (v0.1'de sonda yok).
    // anthropic/minimax: Anthropic Messages kablosu (yukaridaki kapi eler).
    // openai/xai: Responses kablosu (ayni kapi eler).
    // mistral/groq/togetherai/novita/nvidia/huggingface: Hermes profilinde reasoning
    // alani yok (genel yol yalniz Kimi/TokenHub/Gemini ozel durumlarini tanir) -> bos.
    return EffortSet();
}

// ---------------------------------------------------------------- sozluk

// Kullanici girdisi -> kanonik seviye. Turkce esanlamlilar (proje sozlesmesi) ve
// Hermes'in "kapatma" yazimlari (parse_reasoning_effort: false/disabled -> kapali).
std::string canonical_input(const std::string &raw) {
    const std::string in = lower_ascii(trim(raw));
    if (in.empty())
        return std::string();
    if (in == "none" || in == "yok" || in == "off" || in == "false" || in == "disabled" ||
        in == "kapali" || in == "kapal\u0131" || in == "kapat" || in == "hayir" ||
        in == "hay\u0131r")
        return "none";
    if (in == "minimal" || in == "asgari" || in == "en az")
        return "minimal";
    if (in == "low" || in == "dusuk" || in == "d\u00fc\u015f\u00fck" || in == "az")
        return "low";
    if (in == "medium" || in == "orta")
        return "medium";
    if (in == "high" || in == "yuksek" || in == "y\u00fcksek")
        return "high";
    if (in == "xhigh" || in == "x-high" || in == "cok yuksek" || in == "cok y\u00fcksek" ||
        in == "\u00e7ok y\u00fcksek")
        return "xhigh";
    if (in == "max" || in == "maximum" || in == "maks" || in == "maksimum" || in == "en yuksek" ||
        in == "en y\u00fcksek")
        return "max";
    if (in == "ultra")
        return "ultra";
    return std::string();
}

// OpenRouter / toplayici (aggregator) satir ici kimlikleri: "vendor/model".
// Hermes bu ayrimi CANLI katalog yetenegiyle yapar (openrouter/__init__.py:152-204
// `supports_reasoning` -> extra_body.reasoning); reasoning_params.py:15-18 yalniz
// soguk-onbellek yedegidir (9 onek). v0.1'de canli katalog yok ve AgentConfig
// saglayici kimligi tasimiyor -> TAHMIN: vendor onekli kimlik OpenRouter bicimi
// sayilir. Saglayici kimligi AgentConfig'e eklenirse bu sezgi kalkar (SEFE ONERI).
const char *const kVendorPrefixes[] = {
    "anthropic/", "openai/",  "google/",    "deepseek/",  "x-ai/",     "qwen/",
    "moonshotai/","minimax/", "z-ai/",      "xiaomi/",    "tencent/",  "meta/",
    "nvidia/",    "stepfun/", "upstage/",   "sakana/",    "stealth/",  "openrouter/"};

bool vendor_prefixed_model(const std::string &model) {
    const std::string m = lower_ascii(trim(model));
    for (size_t i = 0; i < sizeof kVendorPrefixes / sizeof kVendorPrefixes[0]; ++i) {
        if (starts_with(m, kVendorPrefixes[i]))
            return true;
    }
    return false;
}

// ---------------------------------------------------------------- istek alanlari

void add_level_field(cJSON *root, const char *name, const std::string &level) {
    if (root == 0)
        return;
    cJSON_AddStringToObject(root, name, level.c_str());
}

void add_thinking(cJSON *root, const char *type) {
    cJSON *t = cJSON_AddObjectToObject(root, "thinking");
    if (t != 0)
        cJSON_AddStringToObject(t, "type", type);
}

// Gemini 4 thinkingLevel eslemesi (Hermes gemini_model_family.py:110-114 +
// reasoning_effort.py:100-108 `gemini_top_thinking_level`).
void add_gemini_thinking(cJSON *root, const std::string &model, const std::string &level) {
    const std::string m = flat_model(model);
    const bool xhigh_model = (m == "gemini-4-hydrogen" || m == "gemini-4-neon");
    const bool off = (level == "none");
    std::string wire_level;
    if (off)
        wire_level = "low"; // Gemini 4 kapatilamaz: taban seviye + dusunme gizli
    else if (xhigh_model && ladder_index(level) >= ladder_index("xhigh"))
        wire_level = "xhigh";
    else {
        EffortSet s = make_set({"low", "medium", "high"});
        wire_level = clamp_level(s, level);
        if (wire_level.empty())
            wire_level = "medium";
    }
    cJSON *extra = cJSON_AddObjectToObject(root, "extra_body");
    if (extra == 0)
        return;
    cJSON *google = cJSON_AddObjectToObject(extra, "google");
    if (google == 0)
        return;
    cJSON *tc = cJSON_AddObjectToObject(google, "thinking_config");
    if (tc == 0)
        return;
    cJSON_AddBoolToObject(tc, "include_thoughts", off ? 0 : 1);
    cJSON_AddStringToObject(tc, "thinking_level", wire_level.c_str());
}

} // namespace

// ---------------------------------------------------------------- genel API

std::vector<std::string> supported_efforts(const ProviderInfo &p, const std::string &model) {
    const EffortSet s = effort_set_for(p, model);
    return s.levels;
}

bool normalize_effort(const ProviderInfo &p, const std::string &model, const std::string &input,
                      std::string &out, std::string &error) {
    out.clear();
    error.clear();
    if (trim(input).empty())
        return true; // varsayilan: saglayici kendi kararini verir
    const std::string canon = canonical_input(input);
    const EffortSet s = effort_set_for(p, model);
    if (s.levels.empty()) {
        error = L("this model does not support a reasoning level (provider: ", "bu model düşünme seviyesi desteklemiyor (sağlayıcı: ") +
                sanitize_output(trim(p.id)) + ", model: " + sanitize_output(trim(model)) + ")";
        return false;
    }
    if (canon.empty()) {
        error = L("invalid reasoning level: '", "geçersiz düşünme seviyesi: '") + sanitize_output(trim(input)) +
                L("' (supported: ", "' (desteklenen: ") + join_levels(s.levels) + ")";
        return false;
    }
    // 1) Dogrudan destekli seviye. 2) Hermes'in bildirdigi satir ici esleme
    //    (xhigh->max, medium->high). 3) Merdiven tepesinin ustu: en yuksek
    //    desteklenen seviyeye iner (Hermes clamp_effort, maliyet asla yukari
    //    kaymaz -> "ultra"/"xhigh" her kabloda max'a duser). 4) Tabanin altinda
    //    kalan istek sessizce YUKARI cekilmez: acik Turkce hata.
    std::string mapped;
    if (has_level(s, canon)) {
        mapped = canon;
    } else {
        for (size_t i = 0; i < s.overrides.size(); ++i) {
            if (s.overrides[i].first == canon && has_level(s, s.overrides[i].second)) {
                mapped = s.overrides[i].second;
                break;
            }
        }
    }
    if (mapped.empty()) {
        int highest = -1;
        for (size_t i = 0; i < s.levels.size(); ++i) {
            const int idx = ladder_index(s.levels[i]);
            if (idx > highest)
                highest = idx;
        }
        const int want = ladder_index(canon);
        if (want >= 0 && highest >= 0 && want > highest)
            mapped = std::string(kLadder[highest]);
    }
    if (mapped.empty()) {
        error = L("unsupported reasoning level: '", "desteklenmeyen düşünme seviyesi: '") + sanitize_output(trim(input)) +
                L("' (for this model: ", "' (bu model için: ") + join_levels(s.levels) + ")";
        return false;
    }
    out = mapped;
    return true;
}

// agent_loop.cpp build_request icin (reasoning.h sozlesmesi degismeden; ilan
// agent_loop.cpp'de yapilir). Model adindan aile secilir cunku AgentConfig
// saglayici kimligini tasimaz; kademe dogrulamasi config/GUI katmaninda
// saglayici+model ile yapilir (normalize_effort), buradaki klemp yalniz guvenlik
// agidir. Bos seviye: HICBIR alan yazilmaz (bugunku davranis birebir korunur).
void reasoning_request_fields(const std::string &model, const std::string &effort, cJSON *root) {
    if (root == 0)
        return;
    if (trim(effort).empty())
        return;
    std::string level = canonical_input(effort);
    if (level.empty())
        level = lower_ascii(trim(effort));
    const std::string m = flat_model(model);

    // 1) OpenRouter bicimi: ust duzey `reasoning` nesnesi (Hermes openrouter:188-195).
    if (vendor_prefixed_model(model)) {
        const EffortSet s = make_set({"none", "minimal", "low", "medium", "high", "xhigh", "max"});
        if (level == "none") {
            cJSON *r = cJSON_AddObjectToObject(root, "reasoning");
            if (r != 0)
                cJSON_AddBoolToObject(r, "enabled", 0);
            return;
        }
        std::string clamped = clamp_level(s, level);
        if (clamped.empty() || clamped == "none")
            return;
        cJSON *r = cJSON_AddObjectToObject(root, "reasoning");
        if (r == 0)
            return;
        cJSON_AddBoolToObject(r, "enabled", 1);
        cJSON_AddStringToObject(r, "effort", clamped.c_str());
        return;
    }

    // 2) DeepSeek: thinking + ust duzey reasoning_effort (reasoning_effort.py:285-300,
    //    deepseek/__init__.py:41-51). "none": yalniz thinking kapali.
    if (deepseek_thinking_model(m)) {
        if (level == "none") {
            add_thinking(root, "disabled");
            return;
        }
        EffortSet s = with_override(make_set({"low", "medium", "high", "max"}), "xhigh", "max");
        const std::string clamped = clamp_level(s, level);
        if (!clamped.empty())
            add_level_field(root, "reasoning_effort", clamped);
        return;
    }

    // 3) Kimi / Moonshot: thinking ile reasoning_effort AYNI ANDA gonderilemez
    //    (kimi-coding/__init__.py:54-65). Seviye varsa yalniz effort; "none" -> toggle.
    if (kimi_k3_slug(m) || starts_with(m, "kimi-k2")) {
        if (level == "none") {
            add_thinking(root, "disabled");
            return;
        }
        EffortSet s = kimi_k3_slug(m)
                          ? with_override(with_override(make_set({"low", "high", "max"}), "medium", "high"),
                                          "xhigh", "max")
                          : make_set({"low", "medium", "high"});
        const std::string clamped = clamp_level(s, level);
        if (!clamped.empty())
            add_level_field(root, "reasoning_effort", clamped);
        return;
    }

    // 4) GLM-5.2/5.3 ve Ox Alpha: yalniz ust duzey effort (thinking sunucu
    //    varsayilaniyla acik; zai/__init__.py:31-70, opencode-zen:62-65).
    if (glm53_model(m) || glm52_model(m) || m == "x-preview-f-free") {
        EffortSet s;
        if (glm53_model(m))
            s = with_override(make_set({"low", "medium", "high", "max"}), "xhigh", "max");
        else if (glm52_model(m))
            s = with_override(make_set({"high", "max"}), "xhigh", "max");
        else
            s = with_override(make_set({"low", "high", "max"}), "xhigh", "max");
        const std::string clamped = clamp_level(s, level);
        if (!clamped.empty())
            add_level_field(root, "reasoning_effort", clamped);
        return;
    }

    // 5) Gemini 4: extra_body.google.thinking_config (gemini_model_family.py:101-150).
    if (starts_with(m, "gemini-4")) {
        add_gemini_thinking(root, model, level);
        return;
    }

    // 6) Genel OpenAI uyumlu uc: ust duzey reasoning_effort (Hermes custom:71-84,
    //    fireworks:14-26, deepinfra:15-30, ollama-cloud:18-35).
    const EffortSet generic =
        make_set({"none", "minimal", "low", "medium", "high", "xhigh", "max"});
    const std::string clamped = clamp_level(generic, level);
    if (!clamped.empty())
        add_level_field(root, "reasoning_effort", clamped);
}

} // namespace rasat
