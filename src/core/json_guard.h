// Rasat Agent — JSON metin korumaları (başlık-yalnız; bağımlılık yok).
#ifndef RASAT_CORE_JSON_GUARD_H
#define RASAT_CORE_JSON_GUARD_H

#include <string>

namespace rasat {

inline bool json_guard_is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Vendored cJSON iki yoldan NUL bayt üretir ve valuestring C dizesi orada biter
// (içerik/yol/argüman sessizce kırpılır):
//   1) "\u0000" kaçışı;
//   2) geçersiz \u kaçışı ("\u000g", "\uZZZZ"): parse_hex4 hata yerine 0 döner
//      (r6 R6-K1).
// Ham NUL bayttan sonrası da cJSON_Parse'a hiç ulaşmaz.
// Fail-closed: bunlardan biri varsa çağıran reddeder. Ters bölü yalnız dize
// içinde geçerli; "\\" çifti tek kaçış olarak atlanır (literal "\\u0000"
// NUL üretmez, reddedilmez).
inline bool json_has_nul_escape(const std::string &json) {
    const size_t n = json.size();
    if (json.find('\0') != std::string::npos)
        return true;
    for (size_t i = 0; i + 1 < n; ++i) {
        if (json[i] != '\\')
            continue;
        if (json[i + 1] == 'u') {
            if (i + 5 >= n)
                return true; // eksik \u kaçışı
            bool all_zero = true;
            for (size_t k = i + 2; k < i + 6; ++k) {
                if (!json_guard_is_hex(json[k]))
                    return true; // hex dışı -> cJSON 0 üretir
                if (json[k] != '0')
                    all_zero = false;
            }
            if (all_zero)
                return true;
            i += 5;
            continue;
        }
        ++i; // kaçışlı karakteri atla
    }
    return false;
}

} // namespace rasat

#endif
