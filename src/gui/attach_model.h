// Rasat Agent — composer dosya ekleme modeli (v0.1).
// PLATFORMDAN BAĞIMSIZ: <windows.h> içermez. Dosya okuma çağırana aittir
// (platform/fs_win32.h::fs_read_file_checked + fs_decode_text).
#ifndef RASAT_GUI_ATTACH_MODEL_H
#define RASAT_GUI_ATTACH_MODEL_H

#include <cstddef>
#include <string>
#include <vector>

namespace rasat {

const size_t kAttachFileMaxBytes = 256 * 1024;   // dosya başına 256 KB
const size_t kAttachTotalMaxBytes = 1024 * 1024; // toplam 1 MB
const size_t kAttachMaxFiles = 16;               // UI şeridi sınırı

struct AttachContent {
    std::string name; // görünen ad (yol değil)
    std::string text; // UTF-8 metin
};

inline std::string attach_name_from_path(const std::string &path) {
    size_t cut = std::string::npos;
    for (size_t i = 0; i < path.size(); ++i) {
        if (path[i] == '\\' || path[i] == '/')
            cut = i;
    }
    return (cut == std::string::npos) ? path : path.substr(cut + 1);
}

inline std::string attach_extension_lower(const std::string &name) {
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

inline bool attach_is_image_name(const std::string &name) {
    const std::string ext = attach_extension_lower(name);
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "gif" || ext == "bmp" ||
           ext == "webp" || ext == "ico" || ext == "tif" || ext == "tiff";
}

inline bool attach_name_sensitive(const std::string &name) {
    if (name.empty())
        return false;
    if (name[0] == '.')
        return true; // .env, .gitignore, .ssh...
    const std::string ext = attach_extension_lower(name);
    if (ext == "pem" || ext == "key" || ext == "pfx" || ext == "p12" || ext == "kdbx" ||
        ext == "env")
        return true;
    std::string low = name;
    for (size_t i = 0; i < low.size(); ++i)
        if (low[i] >= 'A' && low[i] <= 'Z')
            low[i] = static_cast<char>(low[i] - 'A' + 'a');
    return low == "id_rsa" || low == "id_dsa" || low == "id_ecdsa" || low == "id_ed25519" ||
           low == "credentials" || low == "secrets" || low == "ntuser.dat";
}

inline bool attach_total_within_limit(size_t current_bytes, size_t add_bytes) {
    if (add_bytes > kAttachTotalMaxBytes)
        return false;
    return current_bytes <= kAttachTotalMaxBytes - add_bytes;
}

inline std::string attach_human_size(size_t bytes) {
    if (bytes >= 1024) {
        const size_t whole = bytes / 1024;
        const size_t rem = (((bytes % 1024) * 10) + 512) / 1024; // en yakın ondalık
        if (rem >= 10)
            return std::to_string(static_cast<unsigned long long>(whole + 1)) + ".0 KB";
        return std::to_string(static_cast<unsigned long long>(whole)) + "." +
               std::to_string(static_cast<unsigned long long>(rem)) + " KB";
    }
    return std::to_string(static_cast<unsigned long long>(bytes)) + " B";
}

inline std::string attach_xml_escape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '&')
            out += "&amp;";
        else if (c == '<')
            out += "&lt;";
        else if (c == '>')
            out += "&gt;";
        else if (c == '"')
            out += "&quot;";
        else if (u < 0x20 && c != '\n' && c != '\r' && c != '\t')
            out += ' ';
        else
            out.push_back(c);
    }
    return out;
}

inline std::string attach_format_block(const std::string &name, const std::string &utf8_text) {
    // "</dosya" dizisi kaçırılır: içerik blok sınırını kapatamaz.
    std::string body;
    body.reserve(utf8_text.size() + 8);
    for (size_t i = 0; i < utf8_text.size();) {
        if (utf8_text.compare(i, 7, "</dosya") == 0) {
            body += "&lt;/dosya";
            i += 7;
        } else {
            body.push_back(utf8_text[i]);
            ++i;
        }
    }
    return "<dosya ad=\"" + attach_xml_escape(name) + "\">\n" + body + "\n</dosya>";
}

inline std::string attach_build_message(const std::string &user_text,
                                        const std::vector<AttachContent> &items) {
    std::string out = user_text;
    for (size_t i = 0; i < items.size(); ++i) {
        if (!out.empty())
            out += "\n\n";
        out += attach_format_block(items[i].name, items[i].text);
    }
    return out;
}

} // namespace rasat

#endif
