// Rasat Agent — beceri metadata'si: SKILL.md on yuzu ayristirma ve dizin metni.
// Platformdan bagimsiz: disk erisimi, <windows.h>, ag yok (test: tests/test_skills.cpp).
#include "core/skills.h"

#include <algorithm>
#include <cstdio>

#include "core/text.h"

namespace rasat {
namespace {

const char kFence[] = "---";

// Sondaki '\r' ve bosluklari atar ("---\r\n" -> "---").
std::string rstrip(const std::string &s) {
    size_t e = s.size();
    while (e > 0 && (s[e - 1] == '\r' || s[e - 1] == ' ' || s[e - 1] == '\t'))
        --e;
    return s.substr(0, e);
}

// Govdenin ilk basliksiz, bos olmayan satiri (Hermes: aciklama yedegi).
std::string first_body_line(const std::string &text) {
    size_t i = 0;
    while (i <= text.size()) {
        const size_t end = text.find('\n', i);
        const std::string line =
            (end == std::string::npos) ? text.substr(i) : text.substr(i, end - i);
        const std::string t = trim(line);
        if (!t.empty() && t[0] != '#')
            return t;
        if (end == std::string::npos)
            break;
        i = end + 1;
    }
    return std::string();
}

// Degeri tirnaktan cikarir. Tirnak acilmis ama kapanmamis -> bad (bozuk on yuz).
// Desteklenen kacislar (cift tirnak): \" \\ \n \t. Tek tirnakta '' -> '.
std::string unquote(const std::string &raw, bool &bad) {
    bad = false;
    if (raw.empty())
        return std::string();
    const char q = raw[0];
    if (q != '"' && q != '\'')
        return raw;
    if (raw.size() < 2 || raw[raw.size() - 1] != q) {
        bad = true;
        return std::string();
    }
    const std::string inner = raw.substr(1, raw.size() - 2);
    std::string out;
    out.reserve(inner.size());
    if (q == '\'') {
        for (size_t i = 0; i < inner.size(); ++i) {
            if (inner[i] == '\'' && i + 1 < inner.size() && inner[i + 1] == '\'') {
                out.push_back('\'');
                ++i;
            } else {
                out.push_back(inner[i]);
            }
        }
        return out;
    }
    for (size_t i = 0; i < inner.size(); ++i) {
        const char c = inner[i];
        if (c == '\\' && i + 1 < inner.size()) {
            const char n = inner[i + 1];
            if (n == '"' || n == '\\') {
                out.push_back(n);
                ++i;
                continue;
            }
            if (n == 'n') {
                out.push_back('\n');
                ++i;
                continue;
            }
            if (n == 't') {
                out.push_back('\t');
                ++i;
                continue;
            }
        }
        out.push_back(c);
    }
    return out;
}

struct Row {
    std::string category;
    std::string name;
    std::string description;
};

bool row_less(const Row &a, const Row &b) {
    if (a.category != b.category)
        return a.category < b.category;
    return a.name < b.name;
}

std::string dec_text(unsigned long n) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%lu", n);
    return std::string(buf);
}

// --- <available_skills> enjeksiyon korumasi (denetim R10-O02) ------------------
// Tek kod noktasi cozer; gecersiz UTF-8 dizisinde false (cagiran bayt bayt ilerler).
bool decode_cp(const std::string &s, size_t i, size_t &len, unsigned long &cp) {
    const unsigned char b0 = (unsigned char)s[i];
    if (b0 < 0x80) {
        len = 1;
        cp = b0;
        return true;
    }
    size_t need = 0;
    unsigned long min_cp = 0;
    if (b0 >= 0xC2 && b0 <= 0xDF) {
        need = 1;
        cp = b0 & 0x1Fu;
        min_cp = 0x80;
    } else if (b0 >= 0xE0 && b0 <= 0xEF) {
        need = 2;
        cp = b0 & 0x0Fu;
        min_cp = 0x800;
    } else if (b0 >= 0xF0 && b0 <= 0xF4) {
        need = 3;
        cp = b0 & 0x07u;
        min_cp = 0x10000;
    } else {
        return false;
    }
    if (i + need >= s.size())
        return false;
    for (size_t k = 1; k <= need; ++k) {
        const unsigned char b = (unsigned char)s[i + k];
        if ((b & 0xC0) != 0x80)
            return false;
        cp = (cp << 6) | (b & 0x3Fu);
    }
    if (cp < min_cp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        return false;
    len = need + 1;
    return true;
}

// Sistem isteminde gorunmez kalan / metni yonlendiren kod noktalari:
// soft hyphen, combining grapheme joiner, Arapca harf isareti, Mongolian vowel
// separator, sifir genislik + bidi kontrol/isaretleri, satir/paragraf ayirici,
// BOM, interlinear annotation ve TAG blogu (U+E0000..U+E007F).
bool invisible_cp(unsigned long cp) {
    return cp == 0x00AD || cp == 0x034F || cp == 0x061C || cp == 0x180E ||
           (cp >= 0x200B && cp <= 0x200F) || cp == 0x2028 || cp == 0x2029 ||
           (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x206F) ||
           cp == 0xFEFF || (cp >= 0xFFF9 && cp <= 0xFFFB) || (cp >= 0xE0000 && cp <= 0xE007F);
}

// Dizine giren metadata tek satira indirilir: \r \n \t (ve diger bosluk
// kontrol karakterleri) tek bosluga doner, diger C0/C1 kontrol karakterleri ve
// gorunmez/bidi Unicode atilir, '<' / '>' kaldirilir; boylece SKILL.md on yuzu
// <available_skills> blogunu kapatip sahte bolum enjekte edemez. Gecersiz UTF-8
// baytlari U+FFFD ile degistirilir (R11-U02): sistem istemine ham bozuk bayt
// girmez ve cikti her zaman gecerli UTF-8 olur.
std::string single_line_safe(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    bool prev_invalid = false;
    for (size_t i = 0; i < in.size();) {
        size_t len = 0;
        unsigned long cp = 0;
        if (!decode_cp(in, i, len, cp)) {
            // Art arda bozuk baytlar tek degistirme isareti uretir.
            if (!prev_invalid)
                out += "\xEF\xBF\xBD"; // U+FFFD
            prev_invalid = true;
            ++i;
            continue;
        }
        prev_invalid = false;
        const size_t start = i;
        i += len;
        if (cp == '<' || cp == '>')
            continue;
        const bool space = cp == 0x09 || cp == 0x0A || cp == 0x0B || cp == 0x0C || cp == 0x0D ||
                           cp == 0x20 || cp == 0x85;
        if (!space) {
            if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || invisible_cp(cp))
                continue;
            out.append(in, start, len);
        } else if (!out.empty() && out[out.size() - 1] != ' ') {
            out.push_back(' ');
        }
    }
    while (!out.empty() && out[out.size() - 1] == ' ')
        out.erase(out.size() - 1);
    return out;
}

std::string render_rows(const std::vector<Row> &rows, size_t n) {
    std::string out("<available_skills>\n");
    std::string cur;
    for (size_t i = 0; i < n; ++i) {
        if (rows[i].category != cur) {
            cur = rows[i].category;
            out += "  ";
            out += cur;
            out += ":\n";
        }
        out += "    - ";
        out += rows[i].name;
        if (!rows[i].description.empty()) {
            out += ": ";
            out += rows[i].description;
        }
        out += "\n";
    }
    if (n < rows.size()) {
        out += "  (+";
        out += dec_text((unsigned long)(rows.size() - n));
        out += " more skills not listed)\n";
    }
    out += "</available_skills>";
    return out;
}

} // namespace

SkillMeta skills_parse_skill_md(const std::string &content) {
    SkillMeta m;

    std::string text;
    if (content.size() >= 3 && (unsigned char)content[0] == 0xEF &&
        (unsigned char)content[1] == 0xBB && (unsigned char)content[2] == 0xBF)
        text.assign(content, 3, std::string::npos); // Notepad BOM'u fence'i gizlemesin
    else
        text = content;

    const size_t first_nl = text.find('\n');
    const std::string first = (first_nl == std::string::npos) ? text : text.substr(0, first_nl);
    if (rstrip(first) != kFence) {
        // On yuz yok: hata degil; aciklama govdenin ilk anlamli satirindan.
        m.description = first_body_line(text);
        return m;
    }

    // Kapanis fence'ini ara; blok satirlarini topla.
    std::string block;
    size_t body_start = text.size();
    bool closed = false;
    size_t scan = (first_nl == std::string::npos) ? text.size() : first_nl + 1;
    while (scan <= text.size()) {
        const size_t end = text.find('\n', scan);
        const std::string line =
            (end == std::string::npos) ? text.substr(scan) : text.substr(scan, end - scan);
        if (rstrip(line) == kFence) {
            closed = true;
            body_start = (end == std::string::npos) ? text.size() : end + 1;
            break;
        }
        block += line;
        block += '\n';
        if (end == std::string::npos)
            break;
        scan = end + 1;
    }
    if (!closed) {
        m.broken = true;
        m.note = "frontmatter kapanmadi ('---' satiri yok)";
        return m;
    }
    m.frontmatter = true;

    bool bad = false;
    std::string bad_reason;
    size_t i = 0;
    int line_no = 0;
    while (i < block.size()) {
        const size_t end = block.find('\n', i);
        const std::string line =
            (end == std::string::npos) ? block.substr(i) : block.substr(i, end - i);
        i = (end == std::string::npos) ? block.size() : end + 1;
        ++line_no;

        const std::string stripped = trim(rstrip(line));
        if (stripped.empty() || stripped[0] == '#')
            continue;
        if (line[0] == ' ' || line[0] == '\t')
            continue; // ic ice blok (orn. "metadata:" alt anahtarlari): atlanir
        if (stripped.size() >= 2 && stripped[0] == '-' &&
            (stripped[1] == ' ' || stripped[1] == '\t')) {
            if (!bad) {
                bad = true;
                bad_reason = "ust duzey YAML listesi desteklenmiyor";
            }
            continue;
        }
        const size_t colon = stripped.find(':');
        if (colon == std::string::npos || colon == 0) {
            if (!bad) {
                bad = true;
                bad_reason = "anahtar:deger biciminde olmayan satir";
            }
            continue;
        }
        const std::string key = trim(stripped.substr(0, colon));
        const std::string value = trim(stripped.substr(colon + 1));
        bool quote_bad = false;
        const std::string unq = unquote(value, quote_bad);
        if (quote_bad) {
            if (!bad) {
                bad = true;
                bad_reason =
                    "tirnak kapanmamis (satir " + dec_text((unsigned long)(line_no + 1)) + ")";
            }
            continue;
        }
        if (key == "name")
            m.name = unq;
        else if (key == "description")
            m.description = unq;
    }

    if (bad) {
        m.broken = true;
        m.note = "frontmatter bozuk: " + bad_reason;
        m.description.clear(); // guvenilmez metin modele tasinmaz
        return m;
    }
    if (m.description.empty())
        m.description = first_body_line(text.substr(body_start));
    return m;
}

std::string skills_clip_text(const std::string &text, size_t max_bytes) {
    if (text.size() <= max_bytes)
        return text;
    if (max_bytes <= 3)
        return utf8_truncate(text, max_bytes);
    const std::string head = utf8_truncate(text, max_bytes - 3);
    const size_t sp = head.find_last_of(" \t\n");
    if (sp != std::string::npos && sp > 0) {
        std::string cut = head.substr(0, sp);
        // Sondaki noktalama/ayirici temizligi: "foo, ..." degil "foo...".
        while (!cut.empty()) {
            const char c = cut[cut.size() - 1];
            if (c == ' ' || c == '\t' || c == '.' || c == ',' || c == ';' || c == ':' ||
                c == '-' || c == '(' || c == '/')
                cut.erase(cut.size() - 1);
            else
                break;
        }
        if (!cut.empty())
            return cut + "...";
    }
    return head + "...";
}

std::string skills_index_text(const std::vector<SkillEntry> &entries, size_t max_bytes,
                              size_t max_desc_chars) {
    if (entries.empty() || max_bytes == 0)
        return std::string();

    std::vector<Row> rows;
    rows.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        Row r;
        // denetim R10-O02: metadata tek satira indirilir, kontrol/gorunmez Unicode
        // temizlenir, '<' / '>' kaldirilir; blok disina cikilamaz.
        r.category = single_line_safe(entries[i].category);
        if (r.category.empty())
            r.category = "general";
        r.name = single_line_safe(entries[i].name);
        if (r.name.empty())
            continue;
        r.description = skills_clip_text(single_line_safe(entries[i].description), max_desc_chars);
        rows.push_back(r);
    }
    std::sort(rows.begin(), rows.end(), row_less);
    if (rows.empty())
        return std::string();

    // Butceye sigan EN BUYUK satir sayisi (ikili arama; "listelenmedi" notu hesaba katilir).
    size_t lo = 0;
    size_t hi = rows.size();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo + 1) / 2;
        if (render_rows(rows, mid).size() <= max_bytes)
            lo = mid;
        else
            hi = mid - 1;
    }
    std::string out = render_rows(rows, lo);
    if (out.size() > max_bytes)
        return std::string();
    return out;
}

} // namespace rasat
