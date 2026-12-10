// Rasat Agent — model listesi (v0.1) uygulamasi.
// Kaynak gercek: Hermes Agent v0.23.6 hermes_cli/models.py `probe_api_models`
// (OpenAI bicimi {"data":[{"id":...}]}) ve `_anthropic_models_url` (/v1/models).
#include "model_list.h"

#include <string>
#include <vector>

#include "cJSON.h"
#include "config.h"
#include "provider.h"
#include "platform/fs_win32.h"
#include "platform/winenv.h"
#include "text.h"

namespace rasat {

namespace {

const size_t kModelsCacheMaxBytes = 1024 * 1024;
const size_t kProviderIdMaxBytes = 64;

bool lower_key_ok(const std::string &id) {
    if (id.empty() || id.size() > kProviderIdMaxBytes)
        return false;
    for (size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (!ok)
            return false;
    }
    return true;
}

std::string cache_file_path(const std::string &home) {
    if (home.empty())
        return std::string();
    std::string p = home;
    if (p[p.size() - 1] != '\\' && p[p.size() - 1] != '/')
        p += '\\';
    p += "models_cache.json";
    return p;
}

bool add_model(std::vector<std::string> &out, const std::string &raw) {
    const std::string id = trim(raw);
    if (!model_id_safe(id))
        return false;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == id)
            return false; // yinelenen
    }
    if (out.size() >= 512)
        return false;
    out.push_back(id);
    return true;
}

} // namespace

bool model_id_safe(const std::string &id) {
    if (id.empty() || id.size() > 128)
        return false;
    for (size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' ||
                        c == '/' || c == '#' || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

std::string models_endpoint_path(const BaseUrl &base, bool anthropic_messages) {
    std::string prefix = base.path_prefix;
    while (!prefix.empty() && prefix[prefix.size() - 1] == '/')
        prefix.erase(prefix.size() - 1);
    if (anthropic_messages) {
        const bool v1 = prefix.size() >= 3 && prefix.compare(prefix.size() - 3, 3, "/v1") == 0;
        return prefix + (v1 ? "/models" : "/v1/models");
    }
    return prefix + "/models";
}

bool parse_models_payload(const std::string &body, std::vector<std::string> &out,
                          std::string &err) {
    out.clear();
    err.clear();
    if (body.size() > kModelsCacheMaxBytes) {
        err = "model listesi yaniti boyut sinirini asiyor";
        return false;
    }
    cJSON *root = cJSON_Parse(body.c_str());
    if (root == 0) {
        err = "model listesi JSON'u bozuk";
        return false;
    }
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (arr == 0 || !cJSON_IsArray(arr))
        arr = cJSON_GetObjectItemCaseSensitive(root, "models");
    if (arr == 0 || !cJSON_IsArray(arr)) {
        cJSON_Delete(root);
        err = "model listesi bicimi taninmadi (data/models dizisi yok)";
        return false;
    }
    const cJSON *item = 0;
    cJSON_ArrayForEach(item, arr) {
        if (cJSON_IsString(item) && item->valuestring != 0) {
            add_model(out, item->valuestring);
            continue;
        }
        if (!cJSON_IsObject(item))
            continue;
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(item, "id");
        if (id == 0 || !cJSON_IsString(id)) {
            const cJSON *name = cJSON_GetObjectItemCaseSensitive(item, "name");
            if (name != 0 && cJSON_IsString(name) && name->valuestring != 0)
                add_model(out, name->valuestring);
            continue;
        }
        if (id->valuestring != 0)
            add_model(out, id->valuestring);
    }
    cJSON_Delete(root);
    if (out.empty()) {
        err = "model listesi bos";
        return false;
    }
    return true;
}

bool load_models_cache(const std::string &home, const std::string &provider_id, ModelsCache &out,
                       std::string &err) {
    out = ModelsCache();
    err.clear();
    if (!lower_key_ok(provider_id)) {
        err = "gecersiz saglayici kimligi";
        return false;
    }
    const std::string path = cache_file_path(home);
    if (path.empty()) {
        err = "model onbellegi yolu yok";
        return false;
    }
    const std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty()) {
        err = "model onbellegi yolu gecersiz";
        return false;
    }
    std::string data;
    std::string rerr;
    bool too_large = false;
    if (!fs_read_file_checked(wpath, kModelsCacheMaxBytes, data, rerr, &too_large)) {
        err = too_large ? std::string("model onbellegi 1 MiB sinirini asiyor") : rerr;
        return false;
    }
    cJSON *root = cJSON_Parse(data.c_str());
    if (root == 0) {
        err = "model onbellegi JSON'u bozuk";
        return false;
    }
    const cJSON *providers = cJSON_GetObjectItemCaseSensitive(root, "providers");
    const cJSON *entry =
        (providers != 0 && cJSON_IsObject(providers))
            ? cJSON_GetObjectItemCaseSensitive(providers, provider_id.c_str())
            : 0;
    if (entry == 0 || !cJSON_IsObject(entry)) {
        cJSON_Delete(root);
        err = "model onbelleginde saglayici yok";
        return false;
    }
    const cJSON *at = cJSON_GetObjectItemCaseSensitive(entry, "fetched_at");
    if (at == 0 || !cJSON_IsNumber(at)) {
        cJSON_Delete(root);
        err = "model onbellegi fetched_at eksik";
        return false;
    }
    out.fetched_at = (long long)at->valuedouble;
    const cJSON *models = cJSON_GetObjectItemCaseSensitive(entry, "models");
    if (models == 0 || !cJSON_IsArray(models)) {
        cJSON_Delete(root);
        err = "model onbellegi models dizisi yok";
        return false;
    }
    const cJSON *m = 0;
    cJSON_ArrayForEach(m, models) {
        if (cJSON_IsString(m) && m->valuestring != 0)
            add_model(out.models, m->valuestring);
    }
    cJSON_Delete(root);
    if (out.models.empty()) {
        err = "model onbellegi bos";
        return false;
    }
    return true;
}

bool save_models_cache(const std::string &home, const std::string &provider_id,
                       const std::vector<std::string> &models, long long now_secs,
                       std::string &err) {
    err.clear();
    if (!lower_key_ok(provider_id)) {
        err = "gecersiz saglayici kimligi";
        return false;
    }
    const std::string path = cache_file_path(home);
    if (path.empty()) {
        err = "model onbellegi yolu yok";
        return false;
    }
    if (models.empty()) {
        err = "bos model listesi yazilmaz";
        return false;
    }

    cJSON *root = 0;
    const std::wstring wpath = wide_from_utf8(path);
    std::string existing;
    std::string rerr;
    bool too_large = false;
    if (!wpath.empty() && fs_read_file_checked(wpath, kModelsCacheMaxBytes, existing, rerr,
                                               &too_large)) {
        root = cJSON_Parse(existing.c_str());
        if (root != 0 && (!cJSON_IsObject(root) ||
                          cJSON_GetObjectItemCaseSensitive(root, "providers") == 0))
            root = 0; // bicim taninmadi: sifirdan kur (bozuk belge buyumesin)
    }
    if (root == 0) {
        root = cJSON_CreateObject();
        if (root == 0) {
            err = "bellek yetersiz";
            return false;
        }
        cJSON_AddNumberToObject(root, "version", 1);
    }
    cJSON *providers = cJSON_GetObjectItemCaseSensitive(root, "providers");
    if (providers == 0 || !cJSON_IsObject(providers)) {
        cJSON_DeleteItemFromObjectCaseSensitive(root, "providers");
        providers = cJSON_AddObjectToObject(root, "providers");
    }
    if (providers == 0) {
        cJSON_Delete(root);
        err = "bellek yetersiz";
        return false;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(providers, provider_id.c_str());
    cJSON *entry = cJSON_AddObjectToObject(providers, provider_id.c_str());
    if (entry == 0) {
        cJSON_Delete(root);
        err = "bellek yetersiz";
        return false;
    }
    cJSON_AddNumberToObject(entry, "fetched_at", (double)now_secs);
    cJSON *arr = cJSON_AddArrayToObject(entry, "models");
    if (arr == 0) {
        cJSON_Delete(root);
        err = "bellek yetersiz";
        return false;
    }
    for (size_t i = 0; i < models.size() && i < 512; ++i) {
        if (!model_id_safe(models[i]))
            continue;
        cJSON_AddItemToArray(arr, cJSON_CreateString(models[i].c_str()));
    }
    char *printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (printed == 0) {
        err = "model onbellegi olusturulamadi";
        return false;
    }
    std::string content(printed);
    cJSON_free(printed);

    unsigned long long written = 0;
    if (!fs_write_file_atomic(wpath, content, written, err)) {
        if (err.empty())
            err = "model onbellegi yazilamadi";
        return false;
    }
    return true;
}

ModelListOutcome resolve_model_list(const std::string &home, const ProviderInfo &p, bool refresh,
                                    long long now_secs, const ModelsFetcher &fetcher) {
    ModelListOutcome result;

    ModelsCache cache;
    std::string cache_err;
    const bool cache_ok = load_models_cache(home, p.id, cache, cache_err);

    if (!refresh && cache_ok && cache.fetched_at <= now_secs &&
        now_secs - cache.fetched_at <= kModelsCacheTtlSeconds) {
        result.models = cache.models;
        result.source = "onbellek";
        return result;
    }

    if (p.live_models && fetcher) {
        std::vector<std::string> live;
        std::string ferr;
        if (fetcher(live, ferr) && !live.empty()) {
            result.models = live;
            result.source = "canli";
            std::string werr;
            save_models_cache(home, p.id, live, now_secs, werr); // en iyi caba
            return result;
        }
        result.error = ferr.empty() ? std::string("model listesi alinamadi") : ferr;
    }

    if (cache_ok) {
        result.models = cache.models;
        result.source = "onbellek";
        return result;
    }
    result.models = p.models;
    result.source = "statik";
    return result;
}

} // namespace rasat
