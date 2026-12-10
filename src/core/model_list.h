// Rasat Agent — model listesi (v0.1): canli GET {base}/models, RASAT_HOME
// onbellegi (saglayici basina 24 saat) ve kayitli statik yedek liste.
//
// Bu modul platformdan bagimsizdir: ag cagrisi cagiran taraftan enjekte edilir
// (ModelsFetcher), saat ve ev klasoru parametredir. Boylece cevrimdisi test
// edilebilir; gercek GET src/app katmanindadir.
#ifndef RASAT_CORE_MODEL_LIST_H
#define RASAT_CORE_MODEL_LIST_H

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "provider.h"

namespace rasat {

struct BaseUrl;

// Model kimligi siniri: 1..128 bayt, yalniz [A-Za-z0-9._:/#-]. URL/sorguya ve
// basliga girecek kimlikler bu filtreden gecer (enjeksiyon yok).
bool model_id_safe(const std::string &id);

// GET {base}/models yolu (OpenAI bicimi). Anthropic Messages ucunda model
// listesi /v1/models'tir (base zaten /v1 ile bitiyorsa tekrar eklenmez).
std::string models_endpoint_path(const BaseUrl &base, bool anthropic_messages);

// OpenAI bicimi {"data":[{"id":...}]} ya da {"models":[{"id"|"name":...}]}.
// En cok 512 model; guvensiz kimlikler atlanir. JSON bozuksa ya da model
// bulunamazsa false + Turkce hata.
bool parse_models_payload(const std::string &body, std::vector<std::string> &out, std::string &err);

struct ModelsCache {
    long long fetched_at = 0;
    std::vector<std::string> models;
};

// RASAT_HOME\models_cache.json (tek dosya, saglayici basina kayit). Supheli
// dosya (1 MiB ustu, reparse/sert bag, bozuk JSON) sessizce yok sayilir.
bool load_models_cache(const std::string &home, const std::string &provider_id, ModelsCache &out,
                       std::string &err);
bool save_models_cache(const std::string &home, const std::string &provider_id,
                       const std::vector<std::string> &models, long long now_secs, std::string &err);

const long long kModelsCacheTtlSeconds = 24 * 60 * 60;

// true: canli liste alindi (models dolu). false: hata (err dolu).
typedef std::function<bool(std::vector<std::string> &models, std::string &err)> ModelsFetcher;

struct ModelListOutcome {
    std::vector<std::string> models;
    std::string source;  // "canli" | "onbellek" | "statik"
    std::string error;   // canli deneme hatasi (varsa)
};

// Oncelik: refresh ise dogrudan canli; degilse 24 saat icindeki onbellek;
// canli deneme -> (hata/ag yoksa) onbellek (suresi gecmis olsa da) -> statik.
ModelListOutcome resolve_model_list(const std::string &home, const ProviderInfo &p, bool refresh,
                                    long long now_secs, const ModelsFetcher &fetcher);

} // namespace rasat

#endif
