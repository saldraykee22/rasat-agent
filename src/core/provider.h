// Rasat Agent — saglayici kaydi sozlesmesi (v0.1). Sabit sozlesme.
// Kaynak gercek: Hermes Agent (MIT, Nous Research) hermes_cli/models_catalog_static.py,
// hermes_cli/models.py (_OPENCODE_API_MODE_PREFIXES) ve plugins/model-providers/<ad>/.
// Taban URL'ler ve anahtar ortam degiskeni adlari oradan alinir; uydurulmaz.
#ifndef RASAT_CORE_PROVIDER_H
#define RASAT_CORE_PROVIDER_H

#include <string>
#include <vector>

#include "wire.h"

namespace rasat {

enum class AuthStyle {
    Bearer,  // Authorization: Bearer <key>
    XApiKey, // x-api-key: <key> + anthropic-version: 2023-06-01 (Anthropic dogrudan)
    None     // yerel sunucu (lmstudio/ollama yerel): anahtar istenmez
};

struct ProviderInfo {
    std::string id;           // Hermes kimligi: "opencode-go", "openrouter", "deepseek", ...
    std::string display;      // "OpenCode Go"
    std::string base_url;     // varsayilan taban (sonda / yok), ornek "https://opencode.ai/zen/go/v1"
    std::string key_env;      // birincil anahtar degiskeni, ornek "OPENCODE_GO_API_KEY"
    std::vector<std::string> key_env_alt; // geriye uyum: ornek {"OPENCODE_API_KEY"}
    std::string base_url_env; // taban URL'yi ezen degisken (Hermes ile ayni ad), yoksa bos
    WireApi default_wire = WireApi::ChatCompletions;
    AuthStyle auth = AuthStyle::Bearer;
    std::string default_model;
    std::vector<std::string> models; // statik yedek liste (canli /models yoksa)
    bool live_models = true;          // GET {base}/models destekleniyor mu
    bool opencode_family = false;     // model adina gore kablo secimi (opencode-go/zen)
    std::vector<std::string> aliases; // "go", "opencode-go-sub", ...
};

// Kayitli tum saglayicilar (sirali; ilki varsayilan "opencode-go").
const std::vector<ProviderInfo> &all_providers();
// Kimlik ya da takma ad (buyuk/kucuk harf duyarsiz). Bulunamazsa nullptr.
const ProviderInfo *find_provider(const std::string &id_or_alias);
// Saglayici + model -> kablo. opencode_family icin Hermes onek kurallari:
//   opencode-go : gpt-/grok-/muse-spark -> Responses; claude-/minimax-/qwen/union-alpha -> AnthropicMessages
//   opencode-zen: claude-/union-alpha/qwen -> AnthropicMessages; gpt-/grok-/muse-spark -> Responses
//   digerleri ChatCompletions. "opencode-go/" gibi saglayici oneki model adindan atilir.
// Diger saglayicilar default_wire.
WireApi resolve_wire(const ProviderInfo &p, const std::string &model);

} // namespace rasat

#endif
