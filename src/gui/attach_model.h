// Rasat Agent — composer dosya ekleme modeli (v0.1).
// PLATFORMDAN BAĞIMSIZ: <windows.h> içermez. Dosya okuma çağırana aittir
// (platform/fs_win32.h::fs_read_file_checked + fs_decode_text).
#ifndef RASAT_GUI_ATTACH_MODEL_H
#define RASAT_GUI_ATTACH_MODEL_H

#include <cstddef>
#include <string>
#include <vector>

#include "core/sensitive_name.h"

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
    return name_extension_lower(name);
}

inline bool attach_is_image_name(const std::string &name) {
    const std::string ext = attach_extension_lower(name);
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "gif" || ext == "bmp" ||
           ext == "webp" || ext == "ico" || ext == "tif" || ext == "tiff";
}

inline bool attach_name_sensitive(const std::string &name) { return file_name_sensitive(name); }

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
    // "</dosya" dizisi kucuk/buyuk harften bagimsiz kacirilir (R27-U7): icerik
    // blok sinirini kapatamaz. Kacis sonrasi harfler ozgun bicimiyle korunur.
    std::string body;
    body.reserve(utf8_text.size() + 8);
    const char kClose[] = "</dosya";
    const size_t kCloseLen = 7;
    for (size_t i = 0; i < utf8_text.size();) {
        bool is_close = (i + kCloseLen <= utf8_text.size());
        if (is_close) {
            for (size_t k = 0; k < kCloseLen; ++k) {
                char c = utf8_text[i + k];
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
                if (c != kClose[k]) {
                    is_close = false;
                    break;
                }
            }
        }
        if (is_close) {
            body += "&lt;/";
            body.append(utf8_text, i + 2, kCloseLen - 2);
            i += kCloseLen;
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
