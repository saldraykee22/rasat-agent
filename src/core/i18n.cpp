// Rasat Agent — kullaniciya donuk metinlerin dili (bkz. i18n.h).
#include "core/i18n.h"

namespace rasat {

namespace {

// Fonksiyon ici static YASAK (CLAUDE.md); namespace duzeyi duz degisken.
Lang g_lang = Lang::Tr;

std::string trimmed_lower_ascii(const std::string &v) {
    size_t b = 0;
    size_t e = v.size();
    while (b < e && (v[b] == ' ' || v[b] == '\t' || v[b] == '\r' || v[b] == '\n'))
        ++b;
    while (e > b && (v[e - 1] == ' ' || v[e - 1] == '\t' || v[e - 1] == '\r' || v[e - 1] == '\n'))
        --e;
    std::string out = v.substr(b, e - b);
    for (size_t i = 0; i < out.size(); ++i)
        if (out[i] >= 'A' && out[i] <= 'Z')
            out[i] = static_cast<char>(out[i] - 'A' + 'a');
    return out;
}

} // namespace

void set_lang(Lang lang) { g_lang = (lang == Lang::En) ? Lang::En : Lang::Tr; }

Lang current_lang() { return g_lang; }

const char *L(const char *en, const char *tr) {
    return (g_lang == Lang::En) ? en : tr;
}

const char *lang_code(Lang lang) { return (lang == Lang::En) ? "en" : "tr"; }

bool parse_lang_value(const std::string &value, Lang &out) {
    const std::string v = trimmed_lower_ascii(value);
    if (v == "en" || v == "english") {
        out = Lang::En;
        return true;
    }
    // "türkçe" UTF-8 baytlariyla (C3 BC = ü, C3 A7 = ç) da kabul edilir.
    if (v == "tr" || v == "turkish" || v == "turkce" ||
        v == "t\xC3\xBC" "rk\xC3\xA7" "e") {
        out = Lang::Tr;
        return true;
    }
    return false;
}

Lang resolve_language_priority(const std::string &cli, const std::string &env_value,
                               const std::string &dotenv_value, const std::string &config_value,
                               Lang os_lang, std::string *invalid_source_out) {
    if (invalid_source_out != 0)
        invalid_source_out->clear();
    const std::string *sources[4] = {&cli, &env_value, &dotenv_value, &config_value};
    const char *labels[4] = {"--lang", "RASAT_LANG", ".env", "config.yaml"};
    for (int i = 0; i < 4; ++i) {
        if (trimmed_lower_ascii(*sources[i]).empty())
            continue;
        Lang parsed = os_lang;
        if (parse_lang_value(*sources[i], parsed))
            return parsed;
        if (invalid_source_out != 0 && invalid_source_out->empty())
            *invalid_source_out = labels[i];
    }
    return os_lang;
}

Lang lang_from_windows_lcid(unsigned long lcid) {
    const unsigned long primary = lcid & 0x3FFUL;
    const unsigned long kLangTurkish = 0x1FUL; // LANG_TURKISH
    return (primary == kLangTurkish) ? Lang::Tr : Lang::En;
}

} // namespace rasat
