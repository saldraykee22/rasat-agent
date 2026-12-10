// Rasat Agent — hassas dosya adi tespiti (tek kaynak).
// PLATFORMDAN BAGIMSIZ. GUI dosya ekleme uyarisi (attach_model.h) ve ajan okuma
// kapisi (agent_loop.cpp, R27-O3) ayni listeyi kullanir.
#ifndef RASAT_CORE_SENSITIVE_NAME_H
#define RASAT_CORE_SENSITIVE_NAME_H

#include <string>

namespace rasat {

inline std::string name_extension_lower(const std::string &name) {
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot + 1 >= name.size())
        return std::string();
    std::string ext = name.substr(dot + 1);
    for (size_t i = 0; i < ext.size(); ++i) {
        if (ext[i] >= 'A' && ext[i] <= 'Z')
            ext[i] = static_cast<char>(ext[i] - 'A' + 'a');
    }
    return ext;
}

inline bool file_name_sensitive(const std::string &name) {
    if (name.empty())
        return false;
    if (name[0] == '.')
        return true; // .env, .gitignore, .ssh...
    const std::string ext = name_extension_lower(name);
    if (ext == "pem" || ext == "key" || ext == "pfx" || ext == "p12" || ext == "kdbx" ||
        ext == "env")
        return true;
    std::string low = name;
    for (size_t i = 0; i < low.size(); ++i)
        if (low[i] >= 'A' && low[i] <= 'Z')
            low[i] = static_cast<char>(low[i] - 'A' + 'a');
    if (low == "id_rsa" || low == "id_dsa" || low == "id_ecdsa" || low == "id_ed25519" ||
        low == "ntuser.dat")
        return true;
    // v1x-ux (R27-U7): uzanti oncesi govde deseni — credentials.json, secrets.txt,
    // noktasiz env / env.local. Govde ilk noktaya kadar; onek eslesmesi buyuk/kucuk
    // harf duyarsiz (low zaten kucultuldu). "environment", "secretary" gibi adlar
    // govde tam esitligi / onek siniri yuzunden yanlis pozitif uretmez.
    const size_t dot = low.find('.');
    const std::string stem = (dot == std::string::npos) ? low : low.substr(0, dot);
    if (stem == "env")
        return true;
    if (stem.compare(0, 11, "credentials") == 0)
        return true;
    if (stem.compare(0, 7, "secrets") == 0)
        return true;
    return false;
}

} // namespace rasat

#endif
