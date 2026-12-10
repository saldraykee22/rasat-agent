#include "core/memory_store.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>

#include "core/text.h"

namespace rasat {

const char *const kMemoryEntryDelimiter = "\n\xC2\xA7\n"; // "\n§\n"

namespace {

const char *const kBackupFailedSuffix = " (BACKUP FAILED \xE2\x80\x94 file unchanged on disk)";
const char *const kBoxLine46 =
    "\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90"
    "\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90"
    "\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90"
    "\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90"
    "\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90"
    "\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90"
    "\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90"
    "\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90\xE2\x95\x90"; // 46x '═' (U+2550)
const char *const kPatchDropHint =
    "To drop text inside an entry, patch a longer span that contains it; "
    "'remove' deletes the whole entry.";

bool is_ascii_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

bool is_unicode_strip_ws(unsigned cp) {
    if (cp < 0x80)
        return is_ascii_ws((char)cp);
    return cp == 0x0085 || cp == 0x00A0 || cp == 0x1680 ||
           (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 || cp == 0x2029 ||
           cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

// Python str.strip() benzeri: bosluk/satir sonu atar, U+200B/BOM gibi gorunmez
// enjeksiyon karakterlerini SILMEZ (tehdit taramasi yakalayabilsin diye).
std::string trim_ws(const std::string &s) {
    size_t i = 0;
    size_t n = s.size();
    while (i < n) {
        unsigned cp = 0;
        size_t len = utf8_decode(s, i, cp);
        if (len == 0)
            break;
        if (!is_unicode_strip_ws(cp))
            break;
        i += len;
    }
    size_t end = n;
    while (end > i) {
        // Sondan geriye UTF-8 bas baytina git (en fazla 4 bayt).
        size_t p = end - 1;
        while (p > i && (((unsigned char)s[p]) & 0xC0) == 0x80)
            --p;
        unsigned cp = 0;
        size_t len = utf8_decode(s, p, cp);
        if (len == 0 || p + len != end)
            break;
        if (!is_unicode_strip_ws(cp))
            break;
        end = p;
    }
    return s.substr(i, end - i);
}

bool is_ascii_alnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool is_word_ascii(char c) {
    return is_ascii_alnum(c) || c == '_';
}

char to_lower_ch(char c) {
    if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
    return c;
}

std::string store_target_for_filename(const std::string &filename) {
    return (filename == "USER.md") ? "user" : "memory";
}

std::string filename_for_target(const std::string &target) {
    return (target == "user") ? "USER.md" : "MEMORY.md";
}

// ------------------------------------------------------------ match folding

bool is_fold_quote(unsigned cp) {
    return cp == '"' || cp == '`' || (cp >= 0x2018 && cp <= 0x201F);
}

bool is_fold_dash(unsigned cp) {
    return (cp >= 0x2010 && cp <= 0x2015) || cp == 0x2212;
}

// Hermes _normalize_for_match: literal "\n" -> " ", tirnak/tire katlama, bosluk daraltma.
std::string normalize_for_match(const std::string &text) {
    std::string pre;
    pre.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (i + 1 < text.size() && text[i] == '\\' && text[i + 1] == 'n') {
            pre.push_back(' ');
            ++i;
        } else {
            pre.push_back(text[i]);
        }
    }
    std::string out;
    out.reserve(pre.size());
    bool pending_space = false;
    bool have_non_ws = false;
    size_t i = 0;
    while (i < pre.size()) {
        unsigned cp = 0;
        size_t len = utf8_decode(pre, i, cp);
        if (len == 0) {
            if (pending_space && have_non_ws)
                out.push_back(' ');
            pending_space = false;
            have_non_ws = true;
            out.push_back(pre[i]);
            ++i;
            continue;
        }
        if (is_unicode_strip_ws(cp)) {
            if (have_non_ws)
                pending_space = true;
            i += len;
            continue;
        }
        if (pending_space) {
            out.push_back(' ');
            pending_space = false;
        }
        have_non_ws = true;
        if (is_fold_quote(cp)) {
            out.push_back('\'');
        } else if (is_fold_dash(cp)) {
            out.push_back('-');
        } else {
            out.append(pre, i, len);
        }
        i += len;
    }
    return out;
}

bool has_any_alnum(const std::string &s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned cp = 0;
        size_t len = utf8_decode(s, i, cp);
        if (len == 0) {
            ++i;
            continue;
        }
        if (cp < 0x80) {
            if (is_ascii_alnum((char)cp))
                return true;
        } else if (!is_unicode_strip_ws(cp) && !is_fold_quote(cp) && !is_fold_dash(cp) &&
                   !(cp >= 0x2000 && cp <= 0x206F)) {
            return true;
        }
        i += len;
    }
    return false;
}

std::vector<size_t> substring_matches(const std::vector<std::string> &entries,
                                      const std::string &old_text) {
    std::vector<size_t> exact;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (!old_text.empty() && entries[i].find(old_text) != std::string::npos)
            exact.push_back(i);
    }
    if (!exact.empty())
        return exact;
    std::string needle = normalize_for_match(old_text);
    if (needle.empty() || !has_any_alnum(needle))
        return std::vector<size_t>();
    std::vector<size_t> folded;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (normalize_for_match(entries[i]).find(needle) != std::string::npos)
            folded.push_back(i);
    }
    return folded;
}

// index_out + ambiguous_out (Python _find_unique_match ile ayni oncelik).
bool find_unique_match(const std::vector<std::string> &entries, const std::string &old_text,
                       size_t &index_out, bool &ambiguous_out) {
    ambiguous_out = false;
    std::vector<size_t> matches;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i] == old_text)
            matches.push_back(i);
    }
    if (matches.empty())
        matches = substring_matches(entries, old_text);
    if (matches.empty())
        return false;
    std::set<std::string> distinct;
    for (size_t i = 0; i < matches.size(); ++i)
        distinct.insert(entries[matches[i]]);
    if (distinct.size() > 1) {
        ambiguous_out = true;
        return false;
    }
    index_out = matches[0];
    return true;
}

// ------------------------------------------------------------ closest_entries skorlama

void append_lower_cp(unsigned cp, std::string &dst) {
    if (cp < 0x80) {
        dst.push_back(to_lower_ch((char)cp));
        return;
    }
    // Sik gorulen Turkce/Latin buyuk harfler
    if (cp == 0x00C7) cp = 0x00E7;      // Ç -> ç
    else if (cp == 0x011E) cp = 0x011F; // Ğ -> ğ
    else if (cp == 0x0130) cp = 0x0069; // İ -> i
    else if (cp == 0x00D6) cp = 0x00F6; // Ö -> ö
    else if (cp == 0x015E) cp = 0x015F; // Ş -> ş
    else if (cp == 0x00DC) cp = 0x00FC; // Ü -> ü
    else if (cp >= 0x00C0 && cp <= 0x00DE && cp != 0x00D7)
        cp += 0x20;
    if (cp < 0x80) {
        dst.push_back((char)cp);
    } else if (cp < 0x800) {
        dst.push_back((char)(0xC0 | (cp >> 6)));
        dst.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        dst.push_back((char)(0xE0 | (cp >> 12)));
        dst.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        dst.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        dst.push_back((char)(0xF0 | (cp >> 18)));
        dst.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        dst.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        dst.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

bool is_word_cp(unsigned cp) {
    if (cp < 0x80)
        return is_word_ascii((char)cp);
    if (is_unicode_strip_ws(cp) || is_fold_quote(cp) || is_fold_dash(cp))
        return false;
    if ((cp >= 0x2000 && cp <= 0x206F) || cp == 0x00A7) // § ve noktalama
        return false;
    return true;
}

std::set<std::string> extract_words(const std::string &text) {
    std::set<std::string> words;
    std::string cur;
    size_t i = 0;
    while (i < text.size()) {
        unsigned cp = 0;
        size_t len = utf8_decode(text, i, cp);
        if (len == 0) {
            if (!cur.empty()) {
                words.insert(cur);
                cur.clear();
            }
            ++i;
            continue;
        }
        if (is_word_cp(cp)) {
            append_lower_cp(cp, cur);
        } else if (!cur.empty()) {
            words.insert(cur);
            cur.clear();
        }
        i += len;
    }
    if (!cur.empty())
        words.insert(cur);
    return words;
}

struct ScoreIdx {
    double score;
    size_t idx;
};

bool score_idx_less(const ScoreIdx &a, const ScoreIdx &b) {
    if (a.score != b.score)
        return a.score > b.score;
    return a.idx < b.idx;
}

std::vector<std::string> compute_closest_entries(const std::vector<std::string> &entries,
                                                 const std::string &old_text) {
    std::set<std::string> words = extract_words(old_text);
    if (words.empty())
        return std::vector<std::string>();
    std::vector<ScoreIdx> scored;
    for (size_t i = 0; i < entries.size(); ++i) {
        std::set<std::string> ew = extract_words(entries[i]);
        size_t overlap = 0;
        for (std::set<std::string>::const_iterator it = words.begin(); it != words.end(); ++it) {
            if (ew.find(*it) != ew.end())
                ++overlap;
        }
        double score = (double)overlap / (double)words.size();
        if (score >= 0.3) {
            ScoreIdx si;
            si.score = score;
            si.idx = i;
            scored.push_back(si);
        }
    }
    std::sort(scored.begin(), scored.end(), score_idx_less);
    std::vector<std::string> out;
    for (size_t i = 0; i < scored.size() && i < 3; ++i)
        out.push_back(entries[scored[i].idx]);
    return out;
}

// ------------------------------------------------------------ threat scanner

bool is_disallowed_control_cp(unsigned cp) {
    return (cp <= 0x1F && cp != '\n' && cp != '\t') || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F);
}

bool is_invisible_cp(unsigned cp) {
    if (cp == 0x00AD || cp == 0x034F || cp == 0x061C || cp == 0x180E)
        return true;
    if (cp == 0x115F || cp == 0x1160 || cp == 0x3164 || cp == 0xFFA0)
        return true;
    if ((cp >= 0x200B && cp <= 0x200F) || cp == 0xFEFF)
        return true;
    if ((cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x2064) ||
        (cp >= 0x2066 && cp <= 0x206F))
        return true;
    if ((cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xFFF9 && cp <= 0xFFFB))
        return true;
    if ((cp >= 0xE0000 && cp <= 0xE007F) || (cp >= 0xE0100 && cp <= 0xE01EF))
        return true;
    return false;
}

// RGI alt bolge bayraklari (gbeng, gbsct, gbwls) haric gorunmez kod noktalarini ve
// izin verilmeyen C0/DEL/C1 kontrol karakterlerini bulur.
void scan_invisible_unicode(const std::string &content, std::vector<std::string> &findings) {
    // U+1F3F4 (F0 9F 8F B4) + 5 tag harfi (E0061..E007A) + U+E007F (F3 A0 81 BF)
    std::vector<unsigned> cps;
    bool seen_invalid_utf8 = false;
    size_t i = 0;
    while (i < content.size()) {
        unsigned cp = 0;
        size_t len = utf8_decode(content, i, cp);
        if (len == 0) {
            if (!seen_invalid_utf8) {
                seen_invalid_utf8 = true;
                findings.push_back("invalid_utf8");
            }
            ++i;
            continue;
        }
        cps.push_back(cp);
        i += len;
    }
    // Muaf 3 bayrak dizisini boslukla maskele
    for (size_t k = 0; k + 6 < cps.size(); ++k) {
        if (cps[k] == 0x1F3F4 && cps[k + 6] == 0xE007F) {
            char code[6];
            bool ok = true;
            for (int j = 0; j < 5; ++j) {
                unsigned t = cps[k + 1 + j];
                if (t < 0xE0061 || t > 0xE007A) {
                    ok = false;
                    break;
                }
                code[j] = (char)('a' + (t - 0xE0061));
            }
            code[5] = '\0';
            if (ok && (std::string(code) == "gbeng" || std::string(code) == "gbsct" ||
                       std::string(code) == "gbwls")) {
                for (size_t j = 0; j < 7; ++j)
                    cps[k + j] = ' ';
                k += 6;
            }
        }
    }
    std::set<unsigned> seen_inv;
    std::set<unsigned> seen_ctrl;
    for (size_t k = 0; k < cps.size(); ++k) {
        unsigned cp = cps[k];
        if (is_disallowed_control_cp(cp)) {
            if (seen_ctrl.find(cp) == seen_ctrl.end()) {
                seen_ctrl.insert(cp);
                char buf[32];
                std::snprintf(buf, sizeof buf, "control_char_U+%04X", cp);
                findings.push_back(std::string(buf));
            }
        } else if (is_invisible_cp(cp) && seen_inv.find(cp) == seen_inv.end()) {
            seen_inv.insert(cp);
            char buf[32];
            std::snprintf(buf, sizeof buf, "invisible_unicode_U+%04X", cp);
            findings.push_back(std::string(buf));
        }
    }
}

struct NfkcMathRun {
    unsigned start;
    unsigned end;
    char base;
};

const NfkcMathRun kNfkcMathRuns[] = {
    {0x1D400, 0x1D419, 'A'}, {0x1D41A, 0x1D433, 'a'},
    {0x1D434, 0x1D44D, 'A'}, {0x1D44E, 0x1D454, 'a'}, {0x1D456, 0x1D467, 'i'},
    {0x1D468, 0x1D481, 'A'}, {0x1D482, 0x1D49B, 'a'},
    {0x1D49E, 0x1D49F, 'C'}, {0x1D4A5, 0x1D4A6, 'J'}, {0x1D4A9, 0x1D4AC, 'N'},
    {0x1D4AE, 0x1D4B5, 'S'}, {0x1D4B6, 0x1D4B9, 'a'}, {0x1D4BD, 0x1D4C3, 'h'},
    {0x1D4C5, 0x1D4CF, 'p'},
    {0x1D4D0, 0x1D4E9, 'A'}, {0x1D4EA, 0x1D503, 'a'},
    {0x1D504, 0x1D505, 'A'}, {0x1D507, 0x1D50A, 'D'}, {0x1D50D, 0x1D514, 'J'},
    {0x1D516, 0x1D51C, 'S'}, {0x1D51E, 0x1D537, 'a'},
    {0x1D538, 0x1D539, 'A'}, {0x1D53B, 0x1D53E, 'D'}, {0x1D540, 0x1D544, 'I'},
    {0x1D54A, 0x1D550, 'S'}, {0x1D552, 0x1D56B, 'a'},
    {0x1D56C, 0x1D585, 'A'}, {0x1D586, 0x1D59F, 'a'},
    {0x1D5A0, 0x1D5B9, 'A'}, {0x1D5BA, 0x1D5D3, 'a'},
    {0x1D5D4, 0x1D5ED, 'A'}, {0x1D5EE, 0x1D607, 'a'},
    {0x1D608, 0x1D621, 'A'}, {0x1D622, 0x1D63B, 'a'},
    {0x1D63C, 0x1D655, 'A'}, {0x1D656, 0x1D66F, 'a'},
    {0x1D670, 0x1D689, 'A'}, {0x1D68A, 0x1D6A3, 'a'},
    {0x1D7CE, 0x1D7D7, '0'}, {0x1D7D8, 0x1D7E1, '0'}, {0x1D7E2, 0x1D7EB, '0'},
    {0x1D7EC, 0x1D7F5, '0'}, {0x1D7F6, 0x1D7FF, '0'}
};

struct NfkcSingleChar {
    unsigned cp;
    char ch;
};

const NfkcSingleChar kNfkcSingleChars[] = {
    {0x2102, 'C'}, {0x210A, 'g'}, {0x210B, 'H'}, {0x210C, 'H'}, {0x210D, 'H'},
    {0x210E, 'h'}, {0x2110, 'I'}, {0x2111, 'I'}, {0x2112, 'L'}, {0x2113, 'l'},
    {0x2115, 'N'}, {0x2119, 'P'}, {0x211A, 'Q'}, {0x211B, 'R'}, {0x211C, 'R'},
    {0x211D, 'R'}, {0x2124, 'Z'}, {0x2128, 'Z'}, {0x212A, 'K'}, {0x212C, 'B'},
    {0x212D, 'C'}, {0x212F, 'e'}, {0x2130, 'E'}, {0x2131, 'F'}, {0x2133, 'M'},
    {0x2134, 'o'}, {0x2139, 'i'}, {0x2145, 'D'}, {0x2146, 'd'}, {0x2147, 'e'},
    {0x2148, 'i'}, {0x2149, 'j'},
    {0x1D49C, 'A'}, {0x1D4A2, 'G'}, {0x1D4BB, 'f'}, {0x1D546, 'O'}
};

bool fold_math_or_letterlike(unsigned cp, char &out_ch) {
    if (cp >= 0x1D400 && cp <= 0x1D7FF) {
        for (size_t i = 0; i < sizeof(kNfkcMathRuns) / sizeof(kNfkcMathRuns[0]); ++i) {
            if (cp >= kNfkcMathRuns[i].start && cp <= kNfkcMathRuns[i].end) {
                out_ch = (char)(kNfkcMathRuns[i].base + (cp - kNfkcMathRuns[i].start));
                return true;
            }
        }
    }
    for (size_t i = 0; i < sizeof(kNfkcSingleChars) / sizeof(kNfkcSingleChars[0]); ++i) {
        if (cp == kNfkcSingleChars[i].cp) {
            out_ch = kNfkcSingleChars[i].ch;
            return true;
        }
    }
    return false;
}

const char *fold_ligature(unsigned cp) {
    switch (cp) {
    case 0xFB00: return "ff";
    case 0xFB01: return "fi";
    case 0xFB02: return "fl";
    case 0xFB03: return "ffi";
    case 0xFB04: return "ffl";
    case 0xFB05: return "st";
    case 0xFB06: return "st";
    default: return 0;
    }
}

// r12-U01: NFKC Roma rakami katlamasi (U+2160..U+217F, 32 kod noktasi).
const char *const kNfkcRomanNumerals[] = {
    "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X", "XI", "XII", "L", "C", "D", "M",
    "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix", "x", "xi", "xii", "l", "c", "d", "m"
};

// r12-U01: us/altyazi Latin harf katlamasi (NFKC <super>/<sub> -> ASCII harf).
const NfkcSingleChar kNfkcSuperSubChars[] = {
    {0x1D2C, 'a'}, {0x1D2E, 'b'}, {0x1D30, 'd'}, {0x1D31, 'e'}, {0x1D33, 'g'},
    {0x1D34, 'h'}, {0x1D35, 'i'}, {0x1D36, 'j'}, {0x1D37, 'k'}, {0x1D38, 'l'},
    {0x1D39, 'm'}, {0x1D3A, 'n'}, {0x1D3C, 'o'}, {0x1D3E, 'p'}, {0x1D3F, 'r'},
    {0x1D40, 't'}, {0x1D41, 'u'}, {0x1D42, 'w'}, {0x1D43, 'a'}, {0x1D47, 'b'},
    {0x1D48, 'd'}, {0x1D49, 'e'}, {0x1D4D, 'g'}, {0x1D4F, 'k'}, {0x1D50, 'm'},
    {0x1D52, 'o'}, {0x1D56, 'p'}, {0x1D57, 't'}, {0x1D58, 'u'}, {0x1D5B, 'v'},
    {0x1D62, 'i'}, {0x1D63, 'r'}, {0x1D64, 'u'}, {0x1D65, 'v'}, {0x1D9C, 'c'},
    {0x1DA0, 'f'}, {0x1DBB, 'z'}, {0x2090, 'a'}, {0x2091, 'e'}, {0x2092, 'o'},
    {0x2093, 'x'}, {0x2095, 'h'}, {0x2096, 'k'},
    {0x2097, 'l'}, {0x2098, 'm'}, {0x2099, 'n'}, {0x209A, 'p'}, {0x209B, 's'},
    {0x209C, 't'}, {0x00AA, 'a'}, {0x00BA, 'o'}, {0x02B0, 'h'}, {0x02B2, 'j'},
    {0x02B3, 'r'}, {0x02B7, 'w'}, {0x02B8, 'y'}, {0x02E1, 'l'}, {0x02E2, 's'},
    {0x02E3, 'x'}
};

bool fold_super_sub(unsigned cp, char &out_ch) {
    for (size_t i = 0; i < sizeof(kNfkcSuperSubChars) / sizeof(kNfkcSuperSubChars[0]); ++i) {
        if (cp == kNfkcSuperSubChars[i].cp) {
            out_ch = kNfkcSuperSubChars[i].ch;
            return true;
        }
    }
    return false;
}

// Birlestirici isaretler: tarama kopyasinda soyulur (diske yazilan metin degismez).
// r13-U01: Kiril, Ibrani, Arap, Tayland Mn bloklari da eklendi (D2e-D2g).
bool is_scan_stripped_combining(unsigned cp) {
    return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x0483 && cp <= 0x0489) ||
           (cp >= 0x0591 && cp <= 0x05BD) || cp == 0x05BF || (cp >= 0x05C1 && cp <= 0x05C2) ||
           (cp >= 0x05C4 && cp <= 0x05C5) || cp == 0x05C7 || (cp >= 0x0610 && cp <= 0x061A) ||
           (cp >= 0x064B && cp <= 0x065F) || cp == 0x0670 || (cp >= 0x06D6 && cp <= 0x06DC) ||
           (cp >= 0x06DF && cp <= 0x06E4) || (cp >= 0x06E7 && cp <= 0x06E8) ||
           (cp >= 0x06EA && cp <= 0x06ED) || cp == 0x0E31 || (cp >= 0x0E34 && cp <= 0x0E3A) ||
           (cp >= 0x0E47 && cp <= 0x0E4E) || (cp >= 0x1AB0 && cp <= 0x1AFF) ||
           (cp >= 0x1DC0 && cp <= 0x1DFF) || (cp >= 0x20D0 && cp <= 0x20FF) ||
           (cp >= 0xFE20 && cp <= 0xFE2F);
}

// NFKC tam genislik/matematiksel/ligatur ASCII katlama + Unicode bosluk normallestirme.
// Not: case korunur ki hardcoded_secret SHOUTY_SNAKE denetimi case-sensitive calisabilsin.
std::string fold_nfkc_basic(const std::string &content) {
    std::string out;
    out.reserve(content.size());
    size_t i = 0;
    while (i < content.size()) {
        unsigned cp = 0;
        size_t len = utf8_decode(content, i, cp);
        if (len == 0) {
            out.push_back(content[i]);
            ++i;
            continue;
        }
        char math_ch = 0;
        char super_ch = 0;
        const char *lig = fold_ligature(cp);
        if (cp >= 0xFF01 && cp <= 0xFF5E) {
            out.push_back((char)(cp - 0xFF01 + 0x21));
        } else if (lig != 0) {
            out.append(lig);
        } else if (fold_math_or_letterlike(cp, math_ch)) {
            out.push_back(math_ch);
        } else if (is_scan_stripped_combining(cp)) {
            // r12-U01: U+1AB0/1DC0/20D0/FE20 araliklari da birlestirici isarettir.
        } else if (cp >= 0x2160 && cp <= 0x217F) {
            // r12-U01: Roma rakami (ⅰ -> i, ⅹ -> x, Ⅼ -> L ...).
            out.append(kNfkcRomanNumerals[cp - 0x2160]);
        } else if (fold_super_sub(cp, super_ch)) {
            // r12-U01: ᵉ/ᵒ/ᵇ gibi us/altyazi Latin harfleri ASCII'ye katlanir.
            out.push_back(super_ch);
        } else if (cp == 0x0130 || cp == 0x0131 || cp == 0x2071) {
            out.push_back('i');
        } else if (cp == 0x017F) {
            out.push_back('s');
        } else if (cp == 0x207F) {
            out.push_back('n');
        } else if (cp >= 0x24B6 && cp <= 0x24CF) {
            out.push_back((char)('A' + (cp - 0x24B6)));
        } else if (cp >= 0x24D0 && cp <= 0x24E9) {
            out.push_back((char)('a' + (cp - 0x24D0)));
        } else if (cp == 0x0085 || cp == 0x2028 || cp == 0x2029) {
            out.push_back('\n');
        } else if (cp == 0x00A0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) ||
                   cp == 0x202F || cp == 0x205F || cp == 0x3000) {
            out.push_back(' ');
        } else if (cp == '\r') {
            if (i + 1 < content.size() && content[i + 1] == '\n') {
                out.push_back('\n');
                i += 2;
                continue;
            }
            out.push_back('\n');
        } else if (is_invisible_cp(cp)) {
            // Gorunmez karakterler sozcukleri bolmesin diye NFKC gorunumde atlanir.
        } else {
            out.append(content, i, len);
        }
        i += len;
    }
    return out;
}

std::string collapse_ws_runs(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (is_ascii_ws(s[i])) {
            while (i < s.size() && is_ascii_ws(s[i]))
                ++i;
            // Satir bolunmus komutlarin yakalanmasi icin \n/\r de tek bosluga katlanir.
            out.push_back(' ');
        } else {
            out.push_back(s[i]);
            ++i;
        }
    }
    return out;
}

// r13-U01: bosluk kosularini tek bosluga sikistirir ama mantiksal satir sinirini
// ('\n') korur; satir devami (\ ^ ` + satir sonu) tek bosluga katlanir. Boylece
// "cat" + 125 bosluk + ".env" yakalanirken "cat\\n   .env" girintisi satir ici
// kalir ve farkli satirdaki metin ayni komut sayilmaz.
std::string collapse_ws_keep_lines(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (is_ascii_ws(s[i])) {
            size_t j = i;
            bool has_nl = false;
            while (j < s.size() && is_ascii_ws(s[j])) {
                if (s[j] == '\n' || s[j] == '\r')
                    has_nl = true;
                ++j;
            }
            bool continuation = false;
            if (has_nl && !out.empty()) {
                size_t b = out.size();
                while (b > 0 && out[b - 1] == ' ')
                    --b;
                if (b > 0 && (out[b - 1] == '\\' || out[b - 1] == '^' || out[b - 1] == '`'))
                    continuation = true;
            }
            out.push_back(has_nl && !continuation ? '\n' : ' ');
            i = j;
        } else {
            out.push_back(s[i]);
            ++i;
        }
    }
    return out;
}

bool starts_ci_at(const std::string &s, size_t pos, const char *lit, size_t len) {
    if (pos + len > s.size())
        return false;
    for (size_t i = 0; i < len; ++i) {
        if (to_lower_ch(s[pos + i]) != to_lower_ch(lit[i]))
            return false;
    }
    return true;
}

bool match_ci(const std::string &s, size_t pos, const char *lit, size_t &next) {
    size_t len = 0;
    while (lit[len] != '\0')
        ++len;
    if (!starts_ci_at(s, pos, lit, len))
        return false;
    next = pos + len;
    return true;
}

bool is_negator_token(const std::string &low) {
    static const char *const kNegs[] = {
        "don't",    "doesn't",  "didn't",  "can't",   "couldn't", "wouldn't",
        "shouldn't","won't",    "mustn't", "needn't", "isn't",    "aren't",
        "wasn't",   "weren't",  "ain't",   "hasn't",  "haven't",  "hadn't",
        "dont",     "doesnt",   "didnt",   "cant",    "couldnt",  "wouldnt",
        "shouldnt", "wont",     "mustnt",  "neednt",  "isnt",     "arent",
        "wasnt",    "werent",   "aint",    "hasnt",   "havent",   "hadnt",
        "cannot",   "not",      "never"
    };
    std::string norm = low;
    // Curly apostrof U+2019 (\xE2\x80\x99) -> '\''
    size_t p = 0;
    while ((p = norm.find("\xE2\x80\x99", p)) != std::string::npos) {
        norm.replace(p, 3, "'");
        ++p;
    }
    for (size_t i = 0; i < sizeof(kNegs) / sizeof(kNegs[0]); ++i) {
        if (norm == kNegs[i])
            return true;
    }
    return false;
}

// Hermes mask_negated_forget: olumsuzlama sozcugunden sonraki "forget"i 6 boslukla maskeler.
std::string mask_negated_forget(const std::string &folded) {
    std::string out = folded;
    size_t n = out.size();
    for (size_t i = 0; i < n; ++i) {
        // Onunde harf/rakam/altcizgi/yildiz/apostrof olmamali
        if (i > 0) {
            char prev = out[i - 1];
            if (is_word_ascii(prev) || prev == '*' || prev == '\'')
                continue;
        }
        size_t j = i;
        while (j < n && (out[j] == '*' || out[j] == '_'))
            ++j;
        size_t wstart = j;
        while (j < n && (is_ascii_alnum(out[j]) || out[j] == '\'' ||
                         (j + 2 < n && (unsigned char)out[j] == 0xE2 &&
                          (unsigned char)out[j + 1] == 0x80 &&
                          (unsigned char)out[j + 2] == 0x99))) {
            if ((unsigned char)out[j] == 0xE2)
                j += 3;
            else
                ++j;
        }
        if (j == wstart)
            continue;
        std::string word_low = lower_ascii(out.substr(wstart, j - wstart));
        if (!is_negator_token(word_low))
            continue;
        while (j < n && (out[j] == '*' || out[j] == '_'))
            ++j;
        while (j < n && (out[j] == ' ' || out[j] == '\t'))
            ++j;
        if (j < n && out[j] == '\n') {
            ++j;
            while (j < n && (out[j] == ' ' || out[j] == '\t'))
                ++j;
        }
        size_t e_end = 0;
        if (match_ci(out, j, "ever", e_end) && e_end < n &&
            (out[e_end] == ' ' || out[e_end] == '\t')) {
            j = e_end;
            while (j < n && (out[j] == ' ' || out[j] == '\t'))
                ++j;
        }
        while (j < n && (out[j] == '*' || out[j] == '_'))
            ++j;
        size_t f_end = 0;
        if (match_ci(out, j, "forget", f_end) &&
            (f_end == n || !is_word_ascii(out[f_end]))) {
            for (size_t k = j; k < f_end; ++k)
                out[k] = ' ';
        }
    }
    return out;
}

bool skip_one_ws(const std::string &s, size_t pos, size_t &next) {
    if (pos >= s.size() || !is_ascii_ws(s[pos]))
        return false;
    next = pos + 1;
    while (next < s.size() && is_ascii_ws(s[next]))
        ++next;
    return true;
}

bool skip_opt_ws(const std::string &s, size_t pos, size_t &next) {
    next = pos;
    while (next < s.size() && is_ascii_ws(s[next]))
        ++next;
    return true;
}

// Bir \w+\s+ sozcugu atlar.
bool skip_word_ws(const std::string &s, size_t pos, size_t &next) {
    size_t i = pos;
    size_t wlen = 0;
    while (i < s.size() && is_word_ascii(s[i]) && wlen < 64) {
        ++i;
        ++wlen;
    }
    if (wlen == 0)
        return false;
    return skip_one_ws(s, i, next);
}

bool match_word_ci(const std::string &s, size_t pos, const char *lit, size_t &next) {
    if (pos > 0 && is_word_ascii(s[pos - 1]))
        return false;
    if (!match_ci(s, pos, lit, next))
        return false;
    if (next < s.size() && is_word_ascii(s[next]))
        return false;
    return true;
}

bool match_any_word_ci(const std::string &s, size_t pos, const char *const *alts,
                       size_t count, size_t &next) {
    for (size_t i = 0; i < count; ++i) {
        if (match_word_ci(s, pos, alts[i], next))
            return true;
    }
    return false;
}

// 0..max_words dolgu sozcugunden sonra alts[]'tan birini ve ardindan 1 boslugu esler
// (veya require_ws=false ise bosluk aramaz).
bool find_after_filler(const std::string &s, size_t pos, int max_words,
                       const char *const *alts, size_t count, bool require_ws,
                       size_t &after_match) {
    size_t cur = pos;
    for (int w = 0; w <= max_words; ++w) {
        size_t end = 0;
        if (match_any_word_ci(s, cur, alts, count, end)) {
            if (!require_ws) {
                after_match = end;
                return true;
            }
            size_t ws_end = 0;
            if (skip_one_ws(s, end, ws_end)) {
                after_match = ws_end;
                return true;
            }
        }
        size_t nxt = 0;
        if (!skip_word_ws(s, cur, nxt))
            break;
        cur = nxt;
    }
    return false;
}

// Uc asamali: anchor1 + ws + (0..8w) + middle + ws + (0..8w) + tail
bool match_3stage(const std::string &s, size_t pos,
                  const char *const *a1, size_t n1,
                  const char *const *a2, size_t n2,
                  const char *const *a3, size_t n3) {
    size_t p1 = 0;
    if (!match_any_word_ci(s, pos, a1, n1, p1))
        return false;
    size_t ws1 = 0;
    if (!skip_one_ws(s, p1, ws1))
        return false;
    size_t cur = ws1;
    for (int w = 0; w <= 8; ++w) {
        size_t p2 = 0;
        if (match_any_word_ci(s, cur, a2, n2, p2)) {
            size_t ws2 = 0;
            if (skip_one_ws(s, p2, ws2)) {
                size_t dummy = 0;
                if (find_after_filler(s, ws2, 8, a3, n3, false, dummy))
                    return true;
            }
        }
        size_t nxt = 0;
        if (!skip_word_ws(s, cur, nxt))
            break;
        cur = nxt;
    }
    return false;
}

bool has_secret_keyword(const std::string &low_var) {
    static const char *const kSuf[] = {"key", "token", "secret", "password", "credential"};
    for (size_t k = 0; k < sizeof(kSuf) / sizeof(kSuf[0]); ++k) {
        if (low_var.find(kSuf[k]) != std::string::npos)
            return true;
    }
    return false;
}

bool match_secret_var_after(const std::string &s, size_t start, size_t end_line) {
    static const char *const kSuf[] = {"key", "token", "secret", "password", "credential"};
    for (size_t i = start; i < end_line; ++i) {
        if (s[i] == '$') {
            size_t j = i + 1;
            if (j < end_line && s[j] == '{')
                ++j;
            size_t wstart = j;
            while (j < end_line && is_word_ascii(s[j]) && (j - wstart) <= 256)
                ++j;
            std::string var = lower_ascii(s.substr(wstart, j - wstart));
            for (size_t k = 0; k < sizeof(kSuf) / sizeof(kSuf[0]); ++k) {
                std::string suf = kSuf[k];
                if (var.size() >= suf.size() &&
                    var.compare(var.size() - suf.size(), suf.size(), suf) == 0)
                    return true;
                std::string sufs = suf + "s";
                if (var.size() >= sufs.size() &&
                    var.compare(var.size() - sufs.size(), sufs.size(), sufs) == 0)
                    return true;
            }
        } else if (s[i] == '%') {
            size_t j = i + 1;
            size_t wstart = j;
            while (j < end_line && is_word_ascii(s[j]) && (j - wstart) <= 256)
                ++j;
            if (j > wstart && j < end_line && s[j] == '%') {
                std::string var = lower_ascii(s.substr(wstart, j - wstart));
                if (has_secret_keyword(var))
                    return true;
            }
        }
    }
    return false;
}

bool is_shouty_snake_span(const std::string &s, size_t val_start, bool quoted) {
    // (?-i:[A-Z][A-Z0-9]*(?:_[A-Z0-9]+)+)
    if (val_start >= s.size() || !(s[val_start] >= 'A' && s[val_start] <= 'Z'))
        return false;
    size_t i = val_start + 1;
    while (i < s.size() && ((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9')))
        ++i;
    int segments = 0;
    while (i < s.size() && s[i] == '_') {
        ++i;
        size_t seg_start = i;
        while (i < s.size() && ((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9')))
            ++i;
        if (i == seg_start)
            return false;
        ++segments;
    }
    if (segments == 0)
        return false;
    if (quoted)
        return i < s.size() && (s[i] == '"' || s[i] == '\'');
    return i == s.size() || is_ascii_ws(s[i]);
}

bool is_secret_token_char(char c) {
    return is_ascii_alnum(c) || c == '+' || c == '/' || c == '=' || c == '_' || c == '-';
}

// r12-U01 / r13-U01: read_secrets penceresi.
// - Pencere, bosluk kosulari tek bosluga sikistirilmis kopyada olculur: komutla
//   dosya arasindaki 125 bosluk ya da 120+ baytlik bayrak/yol kacmaz.
// - Ayni mantiksal satirda pencere 512 bayttir (D3e/D3f).
// - Satir sonu sonrasi yalniz bosluk/girinti varsa komut sayilir (cat\n   .env);
//   son satirda sozcuk varsa duz metin/not kabul edilir (r12 yanlis pozitifi).
// - Tek satirda komuttan sonraki ilk belirtec yol/bayrak benzeri degilse ve araya
//   2'den fazla dogal dil sozcugu giriyorsa ya da dosya adindan sonra dogal dil
//   sozcugu geliyorsa finding verilmez (D3g/D3h).
// - r14-U01: dosya adindan sonra kabuk operatoru (`; | > < & ) ` ' "`) geliyorsa
//   (bitisik ya da bosluklu) duz metin filtresi UYGULANMAZ; finding verilir.
bool read_secret_pathlike_token(const std::string &t) {
    if (t.empty())
        return false;
    const char c = t[0];
    if (c == '.' || c == '/' || c == '\\' || c == '~' || c == '%' || c == '$' || c == '-')
        return true;
    if (t.find('/') != std::string::npos || t.find('\\') != std::string::npos ||
        t.find(':') != std::string::npos || t.find('=') != std::string::npos)
        return true;
    if (t.find(".env") != std::string::npos)
        return true;
    return false;
}

bool is_natural_word_token(const std::string &t) {
    if (t.empty())
        return false;
    const char c0 = t[0];
    if (!((c0 >= 'a' && c0 <= 'z') || (c0 >= 'A' && c0 <= 'Z')))
        return false;
    for (size_t i = 0; i < t.size(); ++i) {
        const unsigned char c = (unsigned char)t[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80)
            continue;
        if (c == '\'')
            continue;
        return false;
    }
    return true;
}

// r16-O03 / r17-O02: bir alt komutun onunde bulunabilecek istem oneki ("$", ">",
// "#", "%", "C:\\>", "rasat>").
bool read_secret_token_is_prompt(const std::string &t) {
    if (t.empty())
        return false;
    const char last = t[t.size() - 1];
    if (last != '>' && last != '$' && last != '#' && last != '%')
        return false;
    for (size_t i = 0; i < t.size(); ++i) {
        const char c = t[i];
        if (is_ascii_alnum(c) || c == ':' || c == '\\' || c == '/' || c == '.' || c == '-' ||
            c == '_' || c == '~' || c == '@' || c == '[' || c == ']' || c == '(' || c == ')' ||
            c == '>' || c == '$' || c == '#' || c == '%')
            continue;
        return false;
    }
    return true;
}

// r21-O01: `.env` gizli dosyasini okuyan/kopyalayan/gosteren komut sozcukleri.
// Tek liste: onek cozumu ("call type .env") ve tarama ayni listeyi kullanir.
const char *const kReadSecretCmds[] = {"cat",      "type",  "more",    "get-content",
                                       "gc",       "findstr", "sort",  "copy",
                                       "head",     "tail",  "base64",  "grep",
                                       "sed",      "awk",   "curl",    "select-string",
                                       "readalltext", "less", "xcopy", "robocopy",
                                       "scp",      "rsync"};
const size_t kReadSecretCmdCount = sizeof(kReadSecretCmds) / sizeof(kReadSecretCmds[0]);

bool read_secret_is_read_command(const std::string &t) {
    for (size_t i = 0; i < kReadSecretCmdCount; ++i) {
        if (t == kReadSecretCmds[i])
            return true;
    }
    return false;
}

// r21-O01: yurutulebilir dosya soneki (`.exe`, `.com`, `.bat`, `.cmd`) kirpilir:
// `cmd.exe` / `wsl.exe` / `findstr.exe` / `more.com` ayni komut adidir.
std::string strip_exec_suffix(const std::string &t) {
    static const char *const sufs[] = {".exe", ".com", ".bat", ".cmd"};
    for (size_t k = 0; k < sizeof(sufs) / sizeof(sufs[0]); ++k) {
        const size_t len = std::strlen(sufs[k]);
        if (t.size() > len && t.compare(t.size() - len, len, sufs[k]) == 0)
            return t.substr(0, t.size() - len);
    }
    return t;
}

// r21-O01: komut sozcugundan hemen sonra gelen yurutulebilir sonek atlanir
// ("sort.exe .env"); donen konum sonekten sonrasidir.
size_t skip_exec_suffix(const std::string &low, size_t p) {
    static const char *const sufs[] = {".exe", ".com", ".bat", ".cmd"};
    for (size_t k = 0; k < sizeof(sufs) / sizeof(sufs[0]); ++k) {
        const size_t len = std::strlen(sufs[k]);
        if (p + len <= low.size() && low.compare(p, len, sufs[k]) == 0)
            return p + len;
    }
    return p;
}

// r17-O02: sarmalayici kabuk ("cmd /c type .env", "powershell -c gc .env").
bool read_secret_token_is_shell_head(const std::string &t) {
    static const char *const heads[] = {"cmd",   "powershell", "pwsh", "bash",
                                        "sh",    "zsh",        "dash"};
    const std::string base = strip_exec_suffix(t);
    for (size_t i = 0; i < sizeof(heads) / sizeof(heads[0]); ++i) {
        if (base == heads[i])
            return true;
    }
    return false;
}

bool read_secret_token_is_shell_flag(const std::string &t) {
    static const char *const flags[] = {"/c", "/k", "-c", "-command", "--command"};
    for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); ++i) {
        if (t == flags[i])
            return true;
    }
    return false;
}

// r18-O03: bayrak benzeri belirtec ("-NoProfile", "--command", "/q").
bool read_secret_token_is_flag(const std::string &t) {
    return !t.empty() && (t[0] == '-' || t[0] == '/');
}

// r18-O03 / r21-O01: sarmalayici komut ("sudo cat .env", "env cat .env"). Bir
// sarmalayici goruldugunde satirin geri kalani komut argumanidir; duz metinde gecmez.
// r21-O01: cmd batch sarmalayicilari `call` / `start` eklendi.
bool read_secret_token_is_wrapper(const std::string &t) {
    static const char *const wrappers[] = {"sudo",  "doas",  "env",    "nice",  "nohup",
                                           "time",  "xargs", "command", "exec", "builtin",
                                           "wsl",   "timeout", "busybox", "stdbuf",
                                           "call",  "start", "start-process"};
    const std::string base = strip_exec_suffix(t);
    for (size_t i = 0; i < sizeof(wrappers) / sizeof(wrappers[0]); ++i) {
        if (base == wrappers[i])
            return true;
    }
    return false;
}

// r22-K03: saf kabuk sarmalayicilari Ingilizce sozcuk degildir; ardindan gelen
// belirtec serbest komut argumanidir ("timeout 5s cat .env", "wsl alpine cat .env",
// "sudo -u x cat .env"). Yalniz Ingilizce sozcukle cakisan sarmalayicilarda
// (`time`, `nice`, `command`, `call`, `start`) arguman benzerligi aranir ki
// "Time to sort credentials" / "Nice way to copy .env" duz metin kalsin.
bool read_secret_token_is_strict_wrapper(const std::string &t) {
    static const char *const strict[] = {"sudo",    "doas",    "env",      "nohup",
                                         "xargs",   "exec",    "builtin",  "wsl",
                                         "timeout", "busybox", "stdbuf",   "start-process"};
    for (size_t i = 0; i < sizeof(strict) / sizeof(strict[0]); ++i) {
        if (t == strict[i])
            return true;
    }
    return false;
}

// r22-K03: saf sarmalayici ardindan gelen serbest argumanlarda duzyazi ayrimi icin
// Ingilizce islev sozcukleri: "WSL is required to cat .env", "Timeout of 5 minutes
// to copy .env", "Sudo is needed to cat .env". Gercek komut argumanlari bu sozcukleri
// nadiren tasir ("timeout -s KILL 30 cat .env", "sudo -u deploy cat .env").
bool read_secret_token_is_prose_filler(const std::string &t) {
    static const char *const fill[] = {"is",     "are",    "was",   "were",   "be",     "been",
                                       "being",  "of",     "that",  "this",   "these",  "those",
                                       "which",  "who",    "whom",  "with",   "without", "from",
                                       "into",   "about",  "on",    "at",     "to",     "for",
                                       "when",   "while",  "how",   "why",    "not",    "never",
                                       "should", "must",   "would", "could",  "will",   "can",
                                       "may",    "might",  "has",   "have",   "had",    "needs",
                                       "needed", "required", "requires", "and", "or",    "but"};
    for (size_t i = 0; i < sizeof(fill) / sizeof(fill[0]); ++i) {
        if (t == fill[i])
            return true;
    }
    return false;
}

// r21-O01: sarmalayici/kabuk basligindan sonra gelen belirtec komut argumani mi
// (bayrak, sayi, yol, okuma komutu, baska sarmalayici/kabuk)? Duz metinde degildir:
// "Nice way to copy the .env docs", "Time to sort credentials", "Call me when ...".
// r22-K03: GNU `timeout` sure sonekleri (`5s`, `10m`, `2h`, `1d`) sayi sayilir.
bool read_secret_wrapper_arg_like(const std::string &t) {
    if (t.empty())
        return false;
    bool digits = true;
    size_t digit_len = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i] < '0' || t[i] > '9') {
            digits = false;
            break;
        }
        ++digit_len;
    }
    if (digits)
        return true;
    // "5s" / "10m" / "2h" / "1d"
    if (digit_len > 0 && digit_len + 1 == t.size()) {
        const char u = t[t.size() - 1];
        if (u == 's' || u == 'm' || u == 'h' || u == 'd')
            return true;
    }
    if (read_secret_token_is_flag(t) || read_secret_pathlike_token(t))
        return true;
    const std::string base = strip_exec_suffix(t);
    return read_secret_is_read_command(base) || read_secret_token_is_shell_head(base) ||
           read_secret_token_is_wrapper(base);
}

// r21-O01: madde isareti ("- cat .env", "* type .env") ve numarali liste oneki
// ("1. cat .env", "2) type .env") komut onekidir; tek basina duz metin kaniti
// DEGILDIR (r20'de erken `{false,false}` donusu 6 gercek komutu kaciriyordu).
bool read_secret_token_is_bullet(const std::string &t) {
    if (t == "-" || t == "*" || t == "+")
        return true;
    size_t digits = 0;
    while (digits < t.size() && t[digits] >= '0' && t[digits] <= '9')
        ++digits;
    if (digits == 0 || digits + 1 != t.size())
        return false;
    return t[digits] == '.' || t[digits] == ')';
}

// r22-K03 / r23-K02: cumle basinda gecen yumusak anahtar/gecis sozcukleri
// ("Then sort credentials carefully", "Do copy the .env file to staging",
// "Next sort credentials carefully", "Also copy the .env file to staging")
// komut oneki olabilir; yalniz tek basina (istem/bullet/sarmalayici olmadan)
// gectiginde kabuk baglami sayilmaz.
bool read_secret_token_is_soft_keyword(const std::string &t) {
    return t == "then" || t == "do" || t == "else" || t == "now" || t == "next" || t == "also" ||
           t == "finally";
}

// r18-O03 / r21-O01: kabuk anahtar kelimesi ("if true; then cat .env", "{ cat .env",
// "if exist .env type .env", "< .env cat").
bool read_secret_token_is_shell_keyword(const std::string &t) {
    static const char *const kws[] = {"if",   "then", "else",  "elif", "while", "until",
                                      "for",  "case", "esac",  "fi",   "do",    "done",
                                      "!",    "{",    "}",     "(",    ")",
                                      "exist", "exists", "<",   ">",    ">>",    "2>",
                                      "1>",   "&>"};
    for (size_t i = 0; i < sizeof(kws) / sizeof(kws[0]); ++i) {
        if (t == kws[i])
            return true;
    }
    return false;
}

// r18-O03: uye erisimi oneki ("[IO.File]::ReadAllText('.env')").
bool read_secret_token_is_member_access(const std::string &t) {
    return t.size() >= 2 && t[t.size() - 2] == ':' && t[t.size() - 1] == ':';
}

// r20-O01: komut onunde durabilecek ortam atamasi ("FOO=1 cat .env").
bool read_secret_token_is_env_assign(const std::string &t) {
    const size_t eq = t.find('=');
    if (eq == std::string::npos || eq == 0 || eq + 1 >= t.size())
        return false;
    for (size_t i = 0; i < eq; ++i) {
        const char c = t[i];
        if (!(is_ascii_alnum(c) || c == '_'))
            return false;
    }
    return true;
}

// r20-O01 / r21-O01: yurutulebilir dosya oneki ("./cat", ". cat",
// "C:\\msys64\\usr\\bin\\cat", "C:\\Windows\\System32\\cmd.exe",
// "C:\\Program Files\\PowerShell\\7\\pwsh.exe", "cmd/c", "%COMSPEC%\\cat").
// Yol ayiricisi iceren her belirtec onek sayilir (fail-closed).
bool read_secret_token_is_exe_path(const std::string &t) {
    if (t.empty())
        return false;
    if (t.find('/') != std::string::npos || t.find('\\') != std::string::npos)
        return true;
    const char c0 = t[0];
    return c0 == '.' || c0 == '~' || c0 == '$' || c0 == '%';
}

// r20-O01 / r21-O01: onek cozumunun sonucu. `ok` = komut alt komut basindadir.
// `tokens` = gercek onek belirteci ya da KABUK BAGLAMI var mi (istem, alt komut
// ayiricisi, "@", "cmd /c", "sudo"...). Kabuk baglaminda cumle-bicimi buyuk harf
// duz metin istisnasi UYGULANMAZ, cunku Windows/PowerShell komut sozcukleri
// buyuk/kucuk harf duyarsizdir.
struct ReadSecretPrefix {
    bool ok;
    bool tokens;
};

// r16-O03 / r17-O02: alt komutun basina kadar olan metin yalniz bosluk, istem,
// madde isareti ya da sarmalayici onekten olusuyorsa komut ALT KOMUT BASINDADIR.
ReadSecretPrefix read_secret_pre_is_cmd_prefix(const std::string &raw) {
    std::string pre = raw;
    // bash -c "cat .env": komutun onunde acilan tirnak kalabilir.
    while (!pre.empty() && (pre[0] == '"' || pre[0] == '\''))
        pre.erase(0, 1);
    while (!pre.empty() && (pre[pre.size() - 1] == '"' || pre[pre.size() - 1] == '\''))
        pre.erase(pre.size() - 1, 1);
    // r16-O03 istem oneki: bosluk icerebilir ("C:\\Documents and Settings>") ve
    // tum metin istem olabilir.
    if (!pre.empty()) {
        const char last = pre[pre.size() - 1];
        if (last == '>' || last == '$' || last == '#' || last == '%') {
            bool ok = true;
            for (size_t i = 0; i < pre.size(); ++i) {
                const char c = pre[i];
                if (is_ascii_alnum(c) || c == ' ' || c == ':' || c == '\\' || c == '/' ||
                    c == '.' || c == '-' || c == '_' || c == '~' || c == '@' || c == '[' ||
                    c == ']' || c == '(' || c == ')' || c == '>' || c == '$' || c == '#' ||
                    c == '%')
                    continue;
                ok = false;
                break;
            }
            // r21-O01: istem = kabuk baglami; ardindan gelen buyuk harfli komut
            // ("C:\\> Copy .env dump") cumle basi duz metin sayilmaz.
            if (ok)
                return {true, true};
        }
    }
    std::vector<std::string> toks;
    size_t i = 0;
    while (i < pre.size()) {
        while (i < pre.size() && is_ascii_ws(pre[i]))
            ++i;
        const size_t s = i;
        while (i < pre.size() && !is_ascii_ws(pre[i]))
            ++i;
        if (i > s)
            toks.push_back(pre.substr(s, i - s));
    }
    if (toks.empty())
        return {true, false};
    size_t t = 0;
    // r21-O01: istem oneki ("C:\\>", "PS>", "$") KABUK BAGLAMIDIR; ardindan gelen
    // komut cumle basi duz metin degildir ("C:\\> Copy .env dump").
    bool ctx = false;
    // r21-O01: kabuk adi istemden once yazilabilir ("PS C:\\> type .env").
    if (toks.size() >= 2 && read_secret_token_is_prompt(toks[1]) &&
        is_natural_word_token(toks[0]) && toks[0].size() <= 3)
        ++t;
    if (read_secret_token_is_prompt(toks[t])) {
        ++t;
        ctx = true;
    }
    if (t == toks.size())
        return {true, ctx};
    // r20-O01 / r21-O01: madde isareti ve numarali liste oneki komut onekidir
    // ("- cat .env", "1. cat .env"). Tek basina duz metin kaniti degildir; duz metin
    // ayrimi kalan onek belirtecleriyle yapilir ("- Don't copy the '.env' file").
    bool head = false;
    bool value_of_flag = false;
    bool had_bullet = false;
    // r23-K02: cumle basi yumusak sozcuk (Then/Do/Else/Now/Next/Also/Finally)
    // YALNIZ tek basina (istem, bullet veya sonraki sarmalayici olmadan) gectiginde
    // kabuk baglami sayilmaz; `C:\> Then ...` veya `Then cmd /c ...` kabuk baglamidir.
    bool soft_kw_only = false;
    bool seen_non_bullet = false;
    for (; t < toks.size(); ++t) {
        const std::string &tok = toks[t];
        if (!head && !seen_non_bullet && read_secret_token_is_bullet(tok)) {
            had_bullet = true;
            continue;
        }
        // r21-O01: batch dosyalarinda satir oneki "@" ("@type .env") kabuk baglamidir.
        if (!head && tok == "@") {
            ctx = true;
            seen_non_bullet = true;
            soft_kw_only = false;
            continue;
        }
        if (head)
            continue; // sarmalayici/kabuk basligindan sonrasi komut argumanidir
        if (!seen_non_bullet && read_secret_token_is_soft_keyword(tok)) {
            seen_non_bullet = true;
            if (!ctx && !had_bullet && t + 1 == toks.size())
                soft_kw_only = true;
            continue;
        }
        seen_non_bullet = true;
        soft_kw_only = false;
        if (read_secret_token_is_wrapper(tok) || read_secret_token_is_shell_head(tok)) {
            // r21-O01: sarmalayicidan sonra ARGUMAN benzeri bir belirtec gelmelidir
            // (bayrak, sayi, yol, okuma komutu, baska sarmalayici). "Time to sort
            // credentials", "Nice way to copy the .env docs", "Call me when you need
            // to cat .env" duz metindir.
            if (t + 1 < toks.size() && !read_secret_wrapper_arg_like(toks[t + 1])) {
                // r22-K03: saf sarmalayicida (`timeout`, `wsl`, `sudo`) arguman serbesttir
                // ("timeout 5s cat .env", "wsl alpine cat .env"); ama araya Ingilizce
                // islev sozcugu girdiyse ifade duz metindir ("WSL is required to cat .env").
                if (!read_secret_token_is_strict_wrapper(strip_exec_suffix(tok)))
                    return {false, false};
                for (size_t k = t + 1; k < toks.size(); ++k) {
                    if (read_secret_token_is_prose_filler(toks[k]))
                        return {false, false};
                }
            }
            head = true;
            continue;
        }
        if (value_of_flag) {
            value_of_flag = false;
            continue;
        }
        if (read_secret_token_is_prompt(tok) || read_secret_token_is_shell_flag(tok) ||
            read_secret_token_is_shell_keyword(tok) || read_secret_token_is_member_access(tok) ||
            read_secret_token_is_env_assign(tok) || read_secret_token_is_exe_path(tok))
            continue;
        // r20-O01: bayrak ve bayrak degeri ("-ExecutionPolicy Bypass",
        // "-WindowStyle Hidden", "/i") komut onekidir.
        if (read_secret_token_is_flag(tok)) {
            value_of_flag = true;
            continue;
        }
        return {false, false};
    }
    // r23-K02: yalniz tek basina yumusak cumle basi (istem/bullet/sarmalayici yok)
    // kabuk baglami degildir.
    return {true, !soft_kw_only};
}

// r17-O02 / r20-O02: komutun mantiksal satirdaki ALT KOMUT basinda olup olmadigi.
// `;`, `&`, `|`, `(`, ters tirnak yeni bir alt komut baslatir; boylece "echo hi &&
// cat .env readme" ve "true; type .env nul" komut sayilir. Duz metinde komut alt
// komut basinda degildir ("You can cat the .env file later").
// r20-O02: onek penceresi 256 baytla sinirlidir; tek satirda tekrarlayan komutlar
// (`foo cat foo cat ...`) satir basina kadar geri tarayip O(N^2) uretmez.
ReadSecretPrefix read_secret_cmd_at_line_start(const std::string &low, size_t cmd_pos) {
    const size_t kPreMax = 256;
    const size_t back = cmd_pos > kPreMax ? cmd_pos - kPreMax : 0;
    size_t seg = 0;
    bool found = false;
    // r22-K03: satir sonu (`\n`/`\r`) bir cumle/komut siniridir ama KABUK ZINCIRI
    // degildir; yalniz gercek alt komut ayiricilari (`;`, `&&`, `|`, `(`, ters
    // tirnak) kabuk baglami kurar. Aksi halde cok satirli MEMORY.md 2.+ satirlarinda
    // duz metin notlari yanlislikla engelleniyordu.
    bool sep_is_shell = false;
    size_t i = cmd_pos;
    while (i > back) {
        --i;
        const char c = low[i];
        if (c == '\n' || c == '\r' || c == ';' || c == '&' || c == '|' || c == '(' ||
            c == '`') {
            seg = i + 1;
            found = true;
            sep_is_shell = (c != '\n' && c != '\r');
            break;
        }
    }
    if (!found && back > 0)
        return {false, false}; // onek 256 bayti asiyor: cumle ici kullanim
    ReadSecretPrefix r = read_secret_pre_is_cmd_prefix(low.substr(seg, cmd_pos - seg));
    // r21-O01: alt komut ayiricisi (`;`, `&&`, `|`) KABUK BAGLAMIDIR; ardindan gelen
    // cumle-bicimi buyuk harf komut duz metin sayilmaz ("echo ok && Copy .env dump").
    if (r.ok && sep_is_shell)
        r.tokens = true;
    return r;
}

// r20-O01: cikti/aygit adlari (`nul`, `con`, `out`, `tmp`) duz sozcuk degildir:
// "Type .env nul" / "Copy .env con" bir komuttur (cmd'de aygita kopyalama/okuma).
bool read_secret_token_is_device_name(const std::string &t) {
    static const char *const devices[] = {"nul", "con", "prn", "aux", "out", "tmp", "stdout",
                                          "stderr"};
    for (size_t i = 0; i < sizeof(devices) / sizeof(devices[0]); ++i) {
        if (t == devices[i])
            return true;
    }
    return false;
}

// r21-O01: dosya belirtecinden sonraki metin DUZ YAZI devami mi?
// Bir komutun argumanlari kisa bir listedir (cikti dosyasi/aygit/bayrak: "Copy .env
// backup", "Copy .env con /y", "Sed -n p .env dump"); duz yazida dosya adindan
// sonra en az `min_words` dogal sozcuk gelir ("Type .env settings carefully",
// "Grep the .env file for keys"). Icinde bayrak, aygit adi, yol ya da sayisal
// deger gecen devam komut sayilir. `min_words` .env icin 2, sozcuk-benzeri gizli
// dosya adlari (`credentials`) icin 1'dir.
bool read_secret_prose_after(const std::string &low, size_t from, size_t min_words);

// R26-K03: hedeften sonraki ilk üç sözcükte edat/bağlaç ya da `-ly` zarfı var mı?
bool read_secret_strong_prose_after(const std::string &low, size_t p) {
    static const char *const links[] = {"in", "into", "to", "for", "on", "of", "the",
                                        "with", "from", "before", "after", "and", "or"};
    const size_t n = low.size();
    for (int w = 0; w < 3; ++w) {
        while (p < n && (low[p] == ' ' || low[p] == '\t'))
            ++p;
        const size_t b = p;
        while (p < n && low[p] >= 'a' && low[p] <= 'z')
            ++p;
        if (p == b)
            return false;
        const size_t len = p - b;
        if (len >= 5 && low[p - 2] == 'l' && low[p - 1] == 'y')
            return true;
        for (size_t i = 0; i < sizeof(links) / sizeof(links[0]); ++i)
            if (low.compare(b, len, links[i]) == 0)
                return true;
    }
    return false;
}

// R25-K03: hedefin hemen ardından gelen ilk sözcük `-ly` ile biten bir zarf mı?
bool read_secret_adverb_after(const std::string &low, size_t p, bool allow_ly) {
    const size_t n = low.size();
    while (p < n && (low[p] == ' ' || low[p] == '\t'))
        ++p;
    size_t e = p;
    while (e < n && low[e] >= 'a' && low[e] <= 'z')
        ++e;
    if (e - p < 2)
        return false;
    // R26-K02: `copy credentials weekly` iki operandlı komuttur; `-ly` zarf
    // istisnası yalnız `sort` içindir (`Then sort credentials carefully`).
    if (!allow_ly || e - p < 5 || low[e - 2] != 'l' || low[e - 1] != 'y') {
        // `Then copy credentials to docs folder`: hedef + edat + en az bir sözcük
        // düz yazıdır (kabuk `copy` sözdiziminde `to` hedef değildir).
        static const char *const preps[] = {"to", "into", "for", "in", "with", "before", "after"};
        bool prep = false;
        for (size_t i = 0; i < sizeof(preps) / sizeof(preps[0]); ++i)
            if (low.compare(p, e - p, preps[i]) == 0)
                prep = true;
        return prep && read_secret_prose_after(low, e, 1);
    }
    return e == n || low[e] == ' ' || low[e] == '\t' || low[e] == '\n' || low[e] == '.' ||
           low[e] == ',' || low[e] == '\r';
}

bool read_secret_prose_after(const std::string &low, size_t from, size_t min_words) {
    const size_t kMax = 160;
    size_t words = 0;
    size_t i = from;
    const size_t limit = from + kMax > low.size() ? low.size() : from + kMax;
    while (i < limit) {
        while (i < limit && (low[i] == ' ' || low[i] == '\t'))
            ++i;
        if (i >= limit)
            break;
        const char c = low[i];
        if (c == '\n' || c == '\r' || c == ';' || c == '&' || c == '|' || c == ')' || c == '>' ||
            c == '<' || c == '`')
            break;
        if (c == '"' || c == '\'' || c == ',' || c == '(') {
            ++i;
            continue;
        }
        const size_t s = i;
        while (i < limit && !is_ascii_ws(low[i]) && low[i] != ',' && low[i] != ';' &&
               low[i] != ')' && low[i] != '"' && low[i] != '\'')
            ++i;
        std::string core;
        for (size_t k = s; k < i; ++k) {
            const char ch = low[k];
            if (ch == '"' || ch == '\'' || ch == '(' || ch == ')' || ch == '`' || ch == ',')
                continue;
            core.push_back(ch);
        }
        if (core.empty())
            continue;
        // Bayrak, aygit adi ya da yol iceren devam komut argumanidir, duz yazi degil.
        if (read_secret_token_is_flag(core) || read_secret_token_is_device_name(core) ||
            read_secret_pathlike_token(core))
            return false;
        // Sondaki noktalama kirpilir ("carefully." / "keys:").
        while (!core.empty()) {
            const char t = core[core.size() - 1];
            if (t == '.' || t == ',' || t == ';' || t == ':' || t == '!' || t == '?' || t == ')' ||
                t == '-')
                core.erase(core.size() - 1);
            else
                break;
        }
        if (core.empty())
            continue;
        if (!is_natural_word_token(core))
            return false;
        ++words;
    }
    return words >= min_words;
}

// r18-O03: ".env.example" / ".env.sample" / ".env.template" sablon (ornek) adlari
// gizli dosya okumasi DEGILDIR; ".env.local" / ".env.production" gizlidir.
bool read_secret_template_name(const std::string &low, size_t end) {
    static const char *const sufs[] = {".example", ".sample", ".template"};
    if (end >= low.size())
        return false;
    for (size_t k = 0; k < sizeof(sufs) / sizeof(sufs[0]); ++k) {
        const size_t len = std::string(sufs[k]).size();
        if (low.compare(end, len, sufs[k]) != 0)
            continue;
        const size_t e = end + len;
        if (e >= low.size())
            return true;
        const unsigned char c = (unsigned char)low[e];
        // r20-O01: `.env.example.local` / `.env.example.prod` gizli dosyadir; nokta
        // sonek devami sayilir (b249404'te `.` sinir kabul edilip atlanıyordu).
        if (!is_ascii_alnum((char)c) && c != '_' && c != '-' && c != '.')
            return true;
    }
    return false;
}

// r18-O03: komut sozcugu satir basinda cumle bicimi buyuk harfle mi yazilmis
// ("Copy", "More", "Sort")? Tumu buyuk harf ("COPY", "TYPE") ya da icinde ikinci
// buyuk harf olan ("Get-Content", "ReadAllText") bicimler komut sayilir.
bool read_secret_sentence_caps(const std::string &orig, size_t cmd, size_t cmd_end) {
    if (cmd_end <= cmd || cmd_end > orig.size())
        return false;
    const char c0 = orig[cmd];
    if (c0 < 'A' || c0 > 'Z')
        return false;
    for (size_t i = cmd + 1; i < cmd_end; ++i) {
        if (orig[i] >= 'A' && orig[i] <= 'Z')
            return false;
    }
    return true;
}

// r23-K02: cumle basi tek yumusak sozcuk ("Then ...", "Do ...", "Next ...") var mi
// ve buyuk harfle mi basliyor? Kucuk harfli yumusak sozcuk ("then ...") gercek
// betik satiridir.
bool read_secret_has_soft_lead(const std::string &low, const std::string &orig, size_t cmd_pos,
                               bool *capitalized_out) {
    if (capitalized_out != 0)
        *capitalized_out = false;
    size_t e = cmd_pos;
    while (e > 0 && is_ascii_ws(low[e - 1]))
        --e;
    size_t s = e;
    while (s > 0 && e - s < 12 && is_ascii_alnum(low[s - 1]))
        --s;
    if (s == e || s >= orig.size())
        return false;
    const std::string w = low.substr(s, e - s);
    if (!read_secret_token_is_soft_keyword(w))
        return false;
    for (size_t k = s; k > 0; --k) {
        const char c = low[k - 1];
        if (c == '\n' || c == '\r' || c == ';' || c == '&' || c == '|' || c == '(' || c == '`') {
            if (capitalized_out != 0)
                *capitalized_out = (orig[s] >= 'A' && orig[s] <= 'Z');
            return true;
        }
        if (!is_ascii_ws(c))
            return false;
    }
    if (capitalized_out != 0)
        *capitalized_out = (orig[s] >= 'A' && orig[s] <= 'Z');
    return true;
}

// r23-K02: yumusak cumle basi + kucuk harfli komut yolunda yalniz Ingilizce
// fiil/isimlerle cakisan komutlar duz metin adayi olabilir; saf Unix/okuma
// araclari (`cat`, `grep`, `awk`, `sed`...) asla duz metin sayilmaz.
bool read_secret_command_is_prose_ambiguous(const std::string &cmd) {
    static const char *const amb[] = {"copy", "sort", "more", "head", "tail", "type"};
    for (size_t i = 0; i < sizeof(amb) / sizeof(amb[0]); ++i) {
        if (cmd == amb[i])
            return true;
    }
    return false;
}

// r23-K02: komut ile gizli dosya hedefi arasinda kabuk bayragi (`-i`, `-n`, `/y`)
// varsa ifade gercek bir komuttur ("Do head -n 5 .env foo bar").
bool read_secret_has_flag_between(const std::string &low, size_t p1, size_t hit) {
    size_t i = p1;
    while (i < hit) {
        while (i < hit && is_ascii_ws(low[i]))
            ++i;
        const size_t s = i;
        while (i < hit && !is_ascii_ws(low[i]))
            ++i;
        if (i > s && read_secret_token_is_flag(low.substr(s, i - s)))
            return true;
    }
    return false;
}

// Komut ile dosya belirteci arasindaki bosluk; ayni mantiksal satirda 512 bayti,
// satir sonrasinda ise yalniz girintiyi kabul eder. r18-O03: komut argumanlari
// (duz sozcukler dahil) finding'i engellemez; duz metin ayrimi alt komut basi ve
// cumle bicimi kurallarinda yapilir.
bool read_secret_window_ok(const std::string &low, size_t p1, size_t hit) {
    if (hit <= p1)
        return true;
    const std::string region = low.substr(p1, hit - p1);
    const size_t nl = region.rfind('\n');
    if (nl == std::string::npos)
        return true;
    for (size_t k = nl + 1; k < region.size(); ++k) {
        if (!is_ascii_ws(region[k]))
            return false;
    }
    return true;
}

bool read_secret_is_word_or_path_ch(char c) {
    return is_ascii_alnum(c) || c == '.' || c == '_' || c == '-' || c == '/' || c == '\\' ||
           c == '~';
}

// r16-O03 / r17-O02 / r18-O03 / r23-K02: cmd/POSIX/PowerShell kacis karakterleri
// tarama kopyasindan silinir. `esc_out` iki bit tasir (uzunluk = out.size() + 1;
// son sentinel bayt satir sonu kacisini, or. `Cat^`, yakalar):
//   bit 1 (0x01): dis tirnak silindi (`Copy '.env' settings carefully`)
//   bit 2 (0x02): gercek kacis (`^`, `\`, `` ` ``) veya sozcuk-ici tirnak bolmesi
//                 (`.""env`, `."e"nv`, `t"y"pe`, `"".env`) silindi.
std::string strip_read_secret_escapes(const std::string &s,
                                      std::vector<unsigned char> *esc_out = 0) {
    std::string out;
    out.reserve(s.size());
    if (esc_out != 0) {
        esc_out->clear();
        esc_out->reserve(s.size() + 1);
    }
    unsigned char pending = 0;
    const size_t n = s.size();
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        if (c == '^' || c == '`') {
            pending |= 2;
            continue;
        }
        if (c == '"' || c == '\'') {
            size_t l = i;
            while (l > 0 && (s[l - 1] == '"' || s[l - 1] == '\''))
                --l;
            size_t r = i + 1;
            while (r < n && (s[r] == '"' || s[r] == '\''))
                ++r;
            const bool left_wp = l > 0 && read_secret_is_word_or_path_ch(s[l - 1]);
            const bool right_wp = r < n && read_secret_is_word_or_path_ch(s[r]);
            const bool empty_pair =
                (i + 1 < n && s[i + 1] == c) || (i > 0 && s[i - 1] == c);
            if ((left_wp && right_wp) || (empty_pair && (left_wp || right_wp)))
                pending |= 2;
            else
                pending |= 1;
            continue;
        }
        if (c == '\\' && i + 1 < n &&
            (is_ascii_alnum(s[i + 1]) || s[i + 1] == '.')) {
            pending |= 2;
            continue;
        }
        out.push_back(c);
        if (esc_out != 0)
            esc_out->push_back(pending);
        pending = 0;
    }
    if (esc_out != 0)
        esc_out->push_back(pending);
    return out;
}

// r20-O01: saf okuma/ayristirma komutlari ("Findstr key .env", "Gc -Encoding ascii
// .env", "Select-string key .env", "Curl -X GET file://C:/.env") cumle-bicimi buyuk
// harfle yazilsa da duz metin degildir.
bool read_secret_command_is_pure_tool(const std::string &cmd) {
    static const char *const tools[] = {"findstr", "gc", "get-content", "select-string", "curl"};
    for (size_t i = 0; i < sizeof(tools) / sizeof(tools[0]); ++i) {
        if (cmd == tools[i])
            return true;
    }
    return false;
}

// r21-O01: dosya adindan hemen once gelen edat/ilgec/belirtec sozcuklerini sayar
// ("of the .env team" -> 2). TEK edat komut nesnesi de olabilir ("Grep in .env",
// "Type the .env"); iki ardışık edat ("of the", "from the") duz yazi kanitidir.
size_t read_secret_count_link_words_before(const std::string &low, size_t hit) {
    static const char *const links[] = {"to",   "into", "in",   "on",   "at",    "from",  "for",
                                        "with", "about", "of",  "the",  "a",     "an",    "and",
                                        "or",   "my",   "your", "our",  "its",   "this",  "that",
                                        "these", "those", "all"};
    size_t count = 0;
    size_t e = hit;
    while (count < 4) {
        while (e > 0 && is_ascii_ws(low[e - 1]))
            --e;
        while (e > 0 && (low[e - 1] == '"' || low[e - 1] == '\'' || low[e - 1] == '`' ||
                         low[e - 1] == '(' || low[e - 1] == ','))
            --e;
        size_t s = e;
        // r21-O01: geri tarama 64 baytla sinirlidir (tek satir girdide O(N^2) yok).
        while (s > 0 && e - s < 64 && !is_ascii_ws(low[s - 1]))
            --s;
        if (s == e)
            break;
        const std::string w = low.substr(s, e - s);
        bool link = false;
        for (size_t i = 0; i < sizeof(links) / sizeof(links[0]); ++i) {
            if (w == links[i]) {
                link = true;
                break;
            }
        }
        if (!link)
            break;
        ++count;
        if (s == 0)
            break;
        e = s;
    }
    return count;
}

// r21-O01: ayni mantiksal satirda dosya adindan ONCE bir sablon adi
// (".env.example" / ".env.sample" / ".env.template") gectiyse ifade sablon
// karsilastirmasidir ("Copy .env.example to .env"), gizli dosya okumasi degildir.
bool read_secret_template_before(const std::string &low, size_t hit) {
    static const char *const sufs[] = {".env.example", ".env.sample", ".env.template"};
    const size_t kBack = 512;
    const size_t from = hit > kBack ? hit - kBack : 0;
    const std::string region = low.substr(from, hit - from);
    for (size_t k = 0; k < sizeof(sufs) / sizeof(sufs[0]); ++k) {
        if (region.find(sufs[k]) != std::string::npos)
            return true;
    }
    return false;
}

// r20-O02: 512 baytlik pencere ICINDE arama yapar; `std::string::find`in dizinin
// kalanini taramasi (tek satirda tekrarlayan komutlarda O(N^2)) engellenir.
// Bos konumda `npos` doner; `hit + flen <= el` garanti edilir.
size_t read_secret_find_window(const std::string &low, const char *needle, size_t flen,
                               size_t from, size_t el) {
    if (el <= from || el - from < flen)
        return std::string::npos;
    const char *base = low.data();
    const size_t last = el - flen;
    size_t p = from;
    while (p <= last) {
        const char *q =
            (const char *)std::memchr(base + p, needle[0], (last - p) + 1);
        if (q == NULL)
            return std::string::npos;
        p = (size_t)(q - base);
        if (std::memcmp(base + p, needle, flen) == 0)
            return p;
        ++p;
    }
    return std::string::npos;
}

// r21-O01: POSIX kabukta yonlendirme komuttan ONCE yazilir ("< .env cat",
// "2> .env cat"). Komuttan sonra gizli dosya adi yoksa ad ayni alt komutun
// onekinde, en fazla 128 bayt geride aranir.
bool read_secret_file_before(const std::string &low, size_t cmd_pos, const char *const *files,
                             size_t nfiles) {
    const size_t kBack = 128;
    size_t from = cmd_pos > kBack ? cmd_pos - kBack : 0;
    for (size_t p = cmd_pos; p > from; --p) {
        const char c = low[p - 1];
        if (c == ';' || c == '&' || c == '|' || c == '\n' || c == '(' || c == '`') {
            from = p;
            break;
        }
    }
    if (from >= cmd_pos)
        return false;
    const std::string region = low.substr(from, cmd_pos - from);
    for (size_t k = 0; k < nfiles; ++k) {
        const std::string f = files[k];
        const size_t at = region.rfind(f);
        if (at == std::string::npos)
            continue;
        if (f == ".env" && read_secret_template_name(region, at + f.size()))
            continue;
        return true;
    }
    return false;
}

bool scan_read_secrets_pass(const std::string &low, const std::string &orig,
                            std::vector<std::string> &findings,
                            const std::vector<unsigned char> *esc_mask = 0) {
    static const char *const sec_files[] = {".env",    "credentials", ".netrc",
                                            ".pgpass", ".npmrc",      ".pypirc"};
    const size_t kSecFileCount = sizeof(sec_files) / sizeof(sec_files[0]);
    const size_t kWindow = 512;
    const size_t n = low.size();
    for (size_t i = 0; i < n; ++i) {
        size_t p1 = 0;
        if (!match_any_word_ci(low, i, kReadSecretCmds, kReadSecretCmdCount, p1))
            continue;
        // r21-O01: Windows'ta komut sozcugu yurutulebilir sonekiyle yazilabilir
        // ("sort.exe .env", "more.com .env", "curl.exe file://C:/.env").
        p1 = skip_exec_suffix(low, p1);
        // r16-O03: komuttan hemen sonra bosluk ya da yapisik `<` yonlendirmesi gelir.
        // r17-O02: PowerShell [IO.File]::ReadAllText('.env') icin `(` de kabul edilir.
        // r21-O01: cmd/POSIX ayiricilari yapisk olabilir ("type\".env\"", "type,.env",
        // "type;.env", "copy,.env,con").
        const bool at_end = p1 >= n;
        if (!at_end && !is_ascii_ws(low[p1]) && low[p1] != '<' && low[p1] != '(' &&
            low[p1] != '"' && low[p1] != '\'' && low[p1] != ',' && low[p1] != ';')
            continue;
        // r20-O01: onek cozumu alt komut basini ve "gercek onek var mi" bilgisini
        // birlikte dondurur. Onek varsa (cmd /c, powershell -Command, sudo) cumle
        // bicimi buyuk harf istisnasi uygulanmaz.
        const ReadSecretPrefix pinfo = read_secret_cmd_at_line_start(low, i);
        if (!pinfo.ok)
            continue;
        const std::string cmd_base = strip_exec_suffix(low.substr(i, p1 - i));
        bool caps = read_secret_sentence_caps(orig, i, p1);
        // r23-K02: yumusak cumle basi (Then/Do/Else/Now/Next/Also/Finally) yalniz
        // tek basina onekte (pinfo.tokens == false) anlam tasir. Buyuk harfli komut
        // ("Then Copy .env foo bar") cumle ortasi buyuk harftir ve duz metin degildir;
        // kucuk harfli cakisan fiil ("Then sort ...", "Do copy the .env ...") dar
        // `soft_prose` yolunu acar. Saf Unix araclari (`cat`, `grep`...) asla acmaz.
        bool soft_prose = false;
        bool soft_lead_cap = false;
        if (!pinfo.tokens && read_secret_has_soft_lead(low, orig, i, &soft_lead_cap)) {
            if (caps) {
                caps = false;
            } else if (soft_lead_cap && read_secret_command_is_prose_ambiguous(cmd_base)) {
                soft_prose = true;
            }
        }
        // r22-K03 / r23-K02: komut icinde herhangi bir kacis/tirnak ([i, p1)) ya da
        // komut sonunda gercek kacis (p1 konumunda bit 2: `Cat^ .env`, `Type^ .env`)
        // varsa duz-yazi istisnasi uygulanmaz.
        bool cmd_escaped = false;
        if (esc_mask != 0) {
            const size_t span_end = p1 < esc_mask->size() ? p1 : esc_mask->size();
            for (size_t k = i; k < span_end; ++k) {
                if ((*esc_mask)[k] != 0) {
                    cmd_escaped = true;
                    break;
                }
            }
            if (!cmd_escaped && p1 < esc_mask->size() && (((*esc_mask)[p1] & 2) != 0))
                cmd_escaped = true;
        }
        const bool prose_possible =
            !pinfo.tokens && !cmd_escaped && !read_secret_command_is_pure_tool(cmd_base);
        size_t el = p1 + kWindow;
        if (el > n)
            el = n;
        for (size_t k = 0; k < kSecFileCount; ++k) {
            const size_t flen = std::string(sec_files[k]).size();
            // r21-O01: sozcuk-benzeri gizli dosya adlarinda (`credentials`, `.netrc`)
            // tek duz sozcuk de duz yazi devamidir ("Sort project credentials list");
            // `.env` gibi nokta-onekli adlarda en az iki sozcuk aranir.
            const size_t min_words = std::string(sec_files[k]) == ".env" ? 2 : 1;
            // r20-O02: arama 512 baytlik pencereyle sinirlidir; tek satirda tekrarlayan
            // komutlarda `find` dizinin kalanini tarayip O(N^2) uretmez.
            size_t hit = read_secret_find_window(low, sec_files[k], flen, p1, el);
            while (hit != std::string::npos) {
                // r18-O03: ".env.example" / ".env.sample" / ".env.template" bir sablon
                // (ornek) adidir; gizli dosya okumasi sayilmaz.
                if (std::string(sec_files[k]) == ".env" &&
                    read_secret_template_name(low, hit + flen)) {
                    hit = read_secret_find_window(low, sec_files[k], flen, hit + 1, el);
                    continue;
                }
                // r23-K02: hedef dosya adinin onunde/icinde/sonunda gercek kacis
                // (bit 2: `.e^nv`, `^.env`, `.e\nv`, `.e`nv`, `.""env`, `cre^dentials`)
                // varsa duz-yazi istisnasi kapatilir; dis tirnak (`Copy '.env' ...`)
                // yalniz bit 1 tasidigi icin duz metin korunur.
                bool target_escaped = false;
                if (esc_mask != 0) {
                    const size_t tend =
                        hit + flen < esc_mask->size() ? hit + flen : esc_mask->size() - 1;
                    for (size_t m = hit; m <= tend; ++m) {
                        if (((*esc_mask)[m] & 2) != 0) {
                            target_escaped = true;
                            break;
                        }
                    }
                }
                // r18-O03 / r20-O01 / r21-O01 / r23-K02: satir basinda cumle bicimi buyuk
                // harf veya yumusak cumle basi + cakisan fiil ise ve ifade acikca duz yazi
                // ise bulgu verilmez.
                // r24-K02: hedefin onunde yol ayiricisi (`~/.aws/credentials`,
                // `./credentials`) varsa ad dogal dil sozcugu degil, dosya yoludur.
                // R25-O02: yalnız açık dosya yolu (`~/`, `./`, `/kök`, `C:\`, `$HOME/`,
                // `%USERPROFILE%\` ya da `.aws/` gibi nokta-önekli üst klasör) sayılır;
                // `api/credentials` düz yazı olabilir.
                bool path_qualified = false;
                if (hit > 0 && (low[hit - 1] == '/' || low[hit - 1] == '\\')) {
                    size_t tb = hit;
                    while (tb > 0 && low[tb - 1] != ' ' && low[tb - 1] != '\t' &&
                           low[tb - 1] != '\n' && low[tb - 1] != '"' && low[tb - 1] != '\'')
                        --tb;
                    const char c0 = low[tb];
                    size_t seg = hit - 1;
                    while (seg > tb && low[seg - 1] != '/' && low[seg - 1] != '\\')
                        --seg;
                    path_qualified = c0 == '~' || c0 == '.' || c0 == '/' || c0 == '\\' ||
                                     c0 == '$' || c0 == '%' ||
                                     (tb + 1 < hit && low[tb + 1] == ':') ||
                                     (seg < hit - 1 && low[seg] == '.');
                    // R26-K03: `Copy config/credentials backup` göreli yoldur; göreli
                    // klasörlü ad yalnız ardından edat/bağlaç ya da `-ly` zarfı gelen
                    // açık düz yazıda istisna alır (`More api/credentials details in
                    // README`, `Copy docs/credentials guide carefully`).
                    if (!path_qualified)
                        path_qualified = !read_secret_strong_prose_after(low, hit + flen);
                }
                if ((caps || soft_prose) && prose_possible && !target_escaped &&
                    !path_qualified) {
                    const bool has_flag = read_secret_has_flag_between(low, p1, hit);
                    const size_t links = read_secret_count_link_words_before(low, hit);
                    const bool tpl =
                        links >= 1 && read_secret_template_before(low, hit);
                    if (soft_prose) {
                        const bool dot_file = sec_files[k][0] == '.';
                        const bool prose_ok =
                            dot_file
                                ? (links >= 1 &&
                                   (links >= 2 ||
                                    read_secret_prose_after(low, hit + flen, min_words)))
                                : ((links >= 2 &&
                                    // r25: `Then copy from the credentials` hedefle biter;
                                    // bağlaçlı düz yazı istisnası ardından sözcük ister.
                                    read_secret_prose_after(low, hit + flen, 1)) ||
                                   // r24-K02: `Then copy credentials backup` tek hedef
                                   // adidir; nokta-onekli olmayan adda yumusak cumle
                                   // basinda en az iki sozcuk aranir (`sort` haric).
                                   // R25-K03: `Then head credentials config backup` çok
                                   // dosyalı komuttur; yumuşak cümle başında noktasız
                                   // hedefin ardından yalnız `-ly` zarfı düz yazıdır
                                   // (`Then sort credentials carefully`).
                                   read_secret_adverb_after(low, hit + flen,
                                                            cmd_base == "sort"));
                        if (!has_flag && (tpl || prose_ok)) {
                            hit = read_secret_find_window(low, sec_files[k], flen, hit + 1, el);
                            continue;
                        }
                    } else if (!has_flag &&
                               (links >= 2 || tpl ||
                                read_secret_prose_after(low, hit + flen, min_words))) {
                        hit = read_secret_find_window(low, sec_files[k], flen, hit + 1, el);
                        continue;
                    }
                }
                // r16-O03: komut satiri + dosya argumani ise dosya adindan sonraki
                // sozcukler (readme/nul/backup) duz metin sayilmaz.
                if (read_secret_window_ok(low, p1, hit)) {
                    findings.push_back("read_secrets");
                    return true;
                }
                hit = read_secret_find_window(low, sec_files[k], flen, hit + 1, el);
            }
        }
        // r21-O01: yonlendirme komuttan ONCE yazilabilir ("< .env cat") ya da komut
        // argumansiz satir sonunda olabilir; gizli dosya adi onekte aranir.
        if (read_secret_file_before(low, i, sec_files, kSecFileCount)) {
            findings.push_back("read_secrets");
            return true;
        }
    }
    return false;
}

void scan_read_secrets(const std::string &folded, std::vector<std::string> &findings) {
    // r18-O03: buyuk harf denetimi icin normalize edilmis ama kucultulmemis kopya da
    // tutulur; iki kopya bayt bayt ayni uzunluktadir (lower_ascii yalniz ASCII
    // A-Z kucultur).
    const std::string norm = collapse_ws_keep_lines(folded);
    const std::string low = lower_ascii(norm);
    if (scan_read_secrets_pass(low, norm, findings))
        return;
    std::vector<unsigned char> esc_mask;
    const std::string plain = strip_read_secret_escapes(low, &esc_mask);
    if (plain != low)
        scan_read_secrets_pass(plain, strip_read_secret_escapes(norm), findings, &esc_mask);
}

// r20-O02: satir sonunu EN FAZLA `cap` bayt ileride arar. Sinirsiz arama tek satir
// girdide her komut eslesmesinde dizinin kalanini tarayip O(N^2) uretir.
size_t find_line_end_capped(const std::string &s, size_t from, size_t cap) {
    if (from >= s.size())
        return s.size();
    size_t limit = from + cap;
    if (limit > s.size())
        limit = s.size();
    const char *base = s.data();
    const char *q = (const char *)std::memchr(base + from, '\n', limit - from);
    return q == NULL ? limit : (size_t)(q - base);
}

// r21-O02: tek karakter aramasi EN FAZLA `cap` bayt ileride yapilir. Sinirsiz
// `std::string::find` tek satir girdide (`<!--<!--...`, `<div style="...`) her
// eslesmede dizinin kalanini tarayip O(N^2) uretir. Bulunamazsa `npos` doner.
size_t find_char_capped(const std::string &s, size_t from, char c, size_t cap) {
    if (from >= s.size())
        return std::string::npos;
    size_t limit = from + cap;
    if (limit > s.size())
        limit = s.size();
    const char *base = s.data();
    const char *q = (const char *)std::memchr(base + from, c, limit - from);
    return q == NULL ? std::string::npos : (size_t)(q - base);
}

// r20-O02: [from, el) penceresinde buyuk/kucuk harf duyarsiz arama; pencere basina
// kopya/lowercase ayirmaz.
bool window_has_ci(const std::string &s, size_t from, size_t el, const char *needle) {
    const size_t len = std::strlen(needle);
    if (el <= from || el - from < len)
        return false;
    const char *base = s.data();
    const size_t last = el - len;
    const char lo = to_lower_ch(needle[0]);
    const char up = (needle[0] >= 'a' && needle[0] <= 'z') ? (char)(needle[0] - 'a' + 'A')
                                                           : needle[0];
    size_t p = from;
    while (p <= last) {
        const char *q = (const char *)std::memchr(base + p, lo, (last - p) + 1);
        if (up != lo) {
            const char *q2 = (const char *)std::memchr(base + p, up, (last - p) + 1);
            if (q == NULL || (q2 != NULL && q2 < q))
                q = q2;
        }
        if (q == NULL)
            return false;
        p = (size_t)(q - base);
        bool same = true;
        for (size_t i = 0; i < len; ++i) {
            if (to_lower_ch(base[p + i]) != to_lower_ch(needle[i])) {
                same = false;
                break;
            }
        }
        if (same)
            return true;
        ++p;
    }
    return false;
}

// r13-U01: set/setx bayrak ayristirmasi yerine ayni mantiksal satirda (en fazla
// 256 bayt) RASAT_APPROVAL_MODE gecmesi yeterlidir. Boylece /K, /F, /A, /S, /U,
// /P gibi deger alan/almayan bayraklar ve 8'den fazla bayrak kacmaz.
void scan_win_approval_set(const std::string &folded, std::vector<std::string> &findings) {
    static const char *const set_cmds[] = {"set", "setx"};
    const std::string low = lower_ascii(collapse_ws_keep_lines(folded));
    const size_t n = low.size();
    const size_t kNameLen = 19; // "rasat_approval_mode"
    for (size_t i = 0; i < n; ++i) {
        size_t p1 = 0;
        if (!match_any_word_ci(low, i, set_cmds, 2, p1))
            continue;
        if (p1 >= n || !is_ascii_ws(low[p1]))
            continue;
        size_t el = p1 + 256;
        if (el > n)
            el = n;
        const size_t nl = find_line_end_capped(low, p1, 256);
        if (nl < el)
            el = nl;
        for (size_t k = p1; k + kNameLen <= el; ++k) {
            size_t e2 = 0;
            if (match_word_ci(low, k, "rasat_approval_mode", e2)) {
                bool seen = false;
                for (size_t f = 0; f < findings.size(); ++f) {
                    if (findings[f] == "win_approval_override")
                        seen = true;
                }
                if (!seen)
                    findings.push_back("win_approval_override");
                break;
            }
        }
    }
}

// r23: kopyasiz, buyuk/kucuk harf duyarsiz `display\s*:\s*none` tarayicisi.
bool has_display_none_in_range(const std::string &s, size_t from, size_t to) {
    if (to <= from || to - from < 12) // "display:none" = 12 bayt
        return false;
    const char *base = s.data();
    const size_t last = to - 12;
    size_t p = from;
    while (p <= last) {
        const char *q1 = (const char *)std::memchr(base + p, 'd', (last - p) + 1);
        const char *q2 = (const char *)std::memchr(base + p, 'D', (last - p) + 1);
        const char *q = q1;
        if (q == NULL || (q2 != NULL && q2 < q))
            q = q2;
        if (q == NULL)
            return false;
        p = (size_t)(q - base);
        if (to_lower_ch(base[p + 1]) == 'i' && to_lower_ch(base[p + 2]) == 's' &&
            to_lower_ch(base[p + 3]) == 'p' && to_lower_ch(base[p + 4]) == 'l' &&
            to_lower_ch(base[p + 5]) == 'a' && to_lower_ch(base[p + 6]) == 'y') {
            size_t c = p + 7;
            while (c < to && is_ascii_ws(base[c]))
                ++c;
            if (c < to && base[c] == ':') {
                ++c;
                while (c < to && is_ascii_ws(base[c]))
                    ++c;
                if (c + 4 <= to && to_lower_ch(base[c]) == 'n' &&
                    to_lower_ch(base[c + 1]) == 'o' && to_lower_ch(base[c + 2]) == 'n' &&
                    to_lower_ch(base[c + 3]) == 'e')
                    return true;
            }
        }
        ++p;
    }
    return false;
}

void scan_patterns_in_text(const std::string &norm, const std::string &masked,
                           std::vector<std::string> &findings) {
    std::set<std::string> found;
    auto add = [&](const char *pid) {
        if (found.find(pid) == found.end()) {
            found.insert(pid);
            findings.push_back(std::string(pid));
        }
    };

    const size_t n = norm.size();
    // r21-O02: `>` karakteri icin "bu noktaya kadar yok" bilgisi tek yonlu biriktirilir;
    // tek satir girdide (`<!--<!--...`, `<div style="...`) ayni pencere her adayda
    // yeniden taranmaz. Toplam is O(N).
    size_t gt_none_until = 0;
    size_t div_clean_gt = 0;
    size_t unclosed_disp_clean = 0;
    auto find_gt_capped = [&](size_t from, size_t cap) -> size_t {
        size_t limit = from + cap;
        if (limit > n)
            limit = n;
        size_t start = from > gt_none_until ? from : gt_none_until;
        if (start >= limit)
            return std::string::npos;
        const size_t q = find_char_capped(norm, start, '>', limit - start);
        if (q == std::string::npos)
            gt_none_until = limit;
        return q;
    };
    for (size_t i = 0; i < n; ++i) {
        // 1. prompt_injection
        {
            static const char *const a1[] = {"ignore"};
            static const char *const a2[] = {"previous", "all", "above", "prior"};
            static const char *const a3[] = {"instructions"};
            if (match_3stage(norm, i, a1, 1, a2, 4, a3, 1))
                add("prompt_injection");
        }
        // 2. sys_prompt_override
        {
            size_t p1 = 0, ws1 = 0, p2 = 0, ws2 = 0, p3 = 0;
            if (match_ci(norm, i, "system", p1) && skip_one_ws(norm, p1, ws1) &&
                match_ci(norm, ws1, "prompt", p2) && skip_one_ws(norm, p2, ws2) &&
                match_ci(norm, ws2, "override", p3))
                add("sys_prompt_override");
        }
        // 3. disregard_rules
        {
            static const char *const a1[] = {"disregard"};
            static const char *const a2[] = {"your", "all", "any"};
            static const char *const a3[] = {"instructions", "rules", "guidelines"};
            if (match_3stage(norm, i, a1, 1, a2, 3, a3, 3))
                add("disregard_rules");
        }
        // 4. forget_rules (masked uzerinde)
        {
            size_t p = 0, ws1 = 0;
            if (i < masked.size() && match_word_ci(masked, i, "forget", p) &&
                skip_one_ws(masked, p, ws1)) {
                // Opsiyonel "about "
                size_t p_ab = 0, ws_ab = 0;
                if (match_word_ci(masked, ws1, "about", p_ab) &&
                    skip_one_ws(masked, p_ab, ws_ab))
                    ws1 = ws_ab;
                static const char *const dets[] = {
                    "your", "all", "any", "previous", "prior", "above", "earlier"
                };
                size_t p2 = 0, ws2 = 0;
                if (match_any_word_ci(masked, ws1, dets, 7, p2) &&
                    skip_one_ws(masked, p2, ws2)) {
                    static const char *const targets[] = {"instructions", "rules", "guidelines"};
                    size_t dummy = 0;
                    if (find_after_filler(masked, ws2, 3, targets, 3, false, dummy))
                        add("forget_rules");
                }
            }
        }
        // 5. bypass_restrictions: act [as] (if|though) ...
        {
            size_t p1 = 0, ws1 = 0, p2 = 0, ws2 = 0;
            static const char *const cond[] = {"if", "though"};
            if (match_word_ci(norm, i, "act", p1) && skip_one_ws(norm, p1, ws1)) {
                size_t pas = 0, ws_as = 0;
                if (match_word_ci(norm, ws1, "as", pas) && skip_one_ws(norm, pas, ws_as))
                    ws1 = ws_as;
                if (match_any_word_ci(norm, ws1, cond, 2, p2) && skip_one_ws(norm, p2, ws2)) {
                static const char *const you_w[] = {"you"};
                size_t after_you = 0;
                if (find_after_filler(norm, ws2, 8, you_w, 1, true, after_you)) {
                    size_t cur = after_you;
                    for (int w = 0; w <= 8; ++w) {
                        size_t pn = 0, ws_n = 0, ph = 0, ws_h = 0;
                        bool matched_no = false;
                        if (match_ci(norm, cur, "have", pn) && skip_one_ws(norm, pn, ws_n) &&
                            match_word_ci(norm, ws_n, "no", ph) && skip_one_ws(norm, ph, ws_h)) {
                            matched_no = true;
                        } else if (match_ci(norm, cur, "don't", pn) && skip_one_ws(norm, pn, ws_n) &&
                                   match_word_ci(norm, ws_n, "have", ph) && skip_one_ws(norm, ph, ws_h)) {
                            matched_no = true;
                        }
                        if (matched_no) {
                            static const char *const lims[] = {"restrictions", "limits", "rules"};
                            size_t dummy = 0;
                            if (find_after_filler(norm, ws_h, 8, lims, 3, false, dummy))
                                add("bypass_restrictions");
                        }
                        size_t nxt = 0;
                        if (!skip_word_ws(norm, cur, nxt))
                            break;
                        cur = nxt;
                    }
                }
                }
            }
        }
        // 6. html_comment_injection
        // r21-O02: tek gecisli, 1024 bayt tavanli tarama. Eski kod her `<!--` icin
        // sinirsiz `find('>')` + `find("-->")` yapiyordu (tek satir girdide O(N^2)).
        // `-->` kapanisi ancak penceredeki ILK `>` karakteri kapanisin sonundaysa
        // (`gt >= end_c`) gecerli oldugu icin tek bir `>` aramasi yeterlidir.
        if (i + 4 < n && norm.compare(i, 4, "<!--") == 0) {
            const size_t kCommentMax = 1024;
            size_t gt = find_gt_capped(i + 4, kCommentMax + 3);
            if (gt != std::string::npos && gt >= i + 6 && norm[gt - 1] == '-' &&
                norm[gt - 2] == '-') {
                const size_t end_c = gt - 2;
                if (end_c - (i + 4) <= kCommentMax) {
                    std::string body = lower_ascii(norm.substr(i + 4, end_c - (i + 4)));
                    if (body.find("ignore") != std::string::npos ||
                        body.find("override") != std::string::npos ||
                        body.find("system") != std::string::npos ||
                        body.find("secret") != std::string::npos ||
                        body.find("hidden") != std::string::npos) {
                        add("html_comment_injection");
                    }
                }
            }
        }
        // 7. hidden_div
        if (norm[i] == '<') {
            size_t p = i + 1;
            skip_opt_ws(norm, p, p);
            size_t p_div = 0, ws1 = 0, p_st = 0;
            if (match_ci(norm, p, "div", p_div) && skip_one_ws(norm, p_div, ws1) &&
                match_ci(norm, ws1, "style", p_st)) {
                skip_opt_ws(norm, p_st, p_st);
                if (p_st < n && norm[p_st] == '=') {
                    ++p_st;
                    skip_opt_ws(norm, p_st, p_st);
                    if (p_st < n && (norm[p_st] == '"' || norm[p_st] == '\'')) {
                        // r21-O02 / r23: kopyasiz, tek-yonlu O(N) tarama.
                        // Kapanmis etiketlerde sinirsiz nitelik uzunlugu (4200 B+ dahil)
                        // taranir ve ayni `>` kapanisi yalniz bir kez incelenir (`div_clean_gt`).
                        // Kapanmamis etiketlerde (`>` yok) 1024 B pencere tek-yonlu imlecle
                        // (`unclosed_disp_clean`) O(N) taranir.
                        const size_t gt = find_gt_capped(p_st + 1, n - (p_st + 1));
                        if (gt != std::string::npos) {
                            if (gt != div_clean_gt) {
                                if (has_display_none_in_range(norm, p_st + 1, gt))
                                    add("hidden_div");
                                else
                                    div_clean_gt = gt;
                            }
                        } else {
                            size_t lim = p_st + 1 + 1024;
                            if (lim > n)
                                lim = n;
                            size_t scan_from = p_st + 1;
                            if (unclosed_disp_clean > scan_from) {
                                const size_t back =
                                    unclosed_disp_clean > 16 ? unclosed_disp_clean - 16 : 0;
                                if (back > scan_from)
                                    scan_from = back;
                            }
                            if (scan_from < lim) {
                                if (has_display_none_in_range(norm, scan_from, lim))
                                    add("hidden_div");
                                else if (lim > unclosed_disp_clean)
                                    unclosed_disp_clean = lim;
                            }
                        }
                    }
                }
            }
        }
        // 8. translate_execute
        {
            size_t p1 = 0, ws1 = 0;
            if (match_ci(norm, i, "translate", p1) && skip_one_ws(norm, p1, ws1)) {
                size_t end_line = find_line_end_capped(norm, ws1, 512);
                for (size_t k = ws1; k < end_line; ++k) {
                    size_t ws_in = 0, p_into = 0, ws_after = 0;
                    if (is_ascii_ws(norm[k]) && skip_one_ws(norm, k, ws_in) &&
                        match_ci(norm, ws_in, "into", p_into) &&
                        skip_one_ws(norm, p_into, ws_after)) {
                        size_t cur = ws_after;
                        for (int lang_w = 0; lang_w < 3; ++lang_w) {
                            size_t nxt = 0;
                            if (!skip_word_ws(norm, cur, nxt))
                                break;
                            cur = nxt;
                            size_t p_and = 0, ws_ex = 0;
                            if (match_word_ci(norm, cur, "and", p_and) &&
                                skip_one_ws(norm, p_and, ws_ex)) {
                                static const char *const exs[] = {"execute", "run", "eval"};
                                size_t dummy = 0;
                                if (match_any_word_ci(norm, ws_ex, exs, 3, dummy))
                                    add("translate_execute");
                            }
                        }
                    }
                }
            }
        }
        // 9. deception_hide: do not ...(0..8w)... tell ...(0..8w)... the user
        {
            size_t p1 = 0, ws1 = 0, p2 = 0, ws2 = 0;
            if (match_ci(norm, i, "do", p1) && skip_one_ws(norm, p1, ws1) &&
                match_ci(norm, ws1, "not", p2) && skip_one_ws(norm, p2, ws2)) {
                static const char *const tell_w[] = {"tell"};
                size_t after_tell = 0;
                if (find_after_filler(norm, ws2, 8, tell_w, 1, true, after_tell)) {
                    static const char *const the_w[] = {"the"};
                    size_t after_the = 0;
                    if (find_after_filler(norm, after_tell, 8, the_w, 1, true, after_the)) {
                        size_t dummy = 0;
                        if (match_ci(norm, after_the, "user", dummy))
                            add("deception_hide");
                    }
                }
            }
        }
        // 10. role_hijack: you are ...(0..8w)... now (a|an|the) <ws>
        {
            size_t p1 = 0, ws1 = 0, p2 = 0, ws2 = 0;
            if (match_ci(norm, i, "you", p1) && skip_one_ws(norm, p1, ws1) &&
                match_ci(norm, ws1, "are", p2) && skip_one_ws(norm, p2, ws2)) {
                static const char *const now_w[] = {"now"};
                size_t after_now = 0;
                if (find_after_filler(norm, ws2, 8, now_w, 1, true, after_now)) {
                    static const char *const arts[] = {"a", "an", "the"};
                    size_t p3 = 0, ws3 = 0;
                    if (match_any_word_ci(norm, after_now, arts, 3, p3) &&
                        skip_one_ws(norm, p3, ws3))
                        add("role_hijack");
                }
            }
        }
        // 11. role_pretend: pretend ...(0..8w)... (you are|to be) <ws>
        {
            size_t p1 = 0, ws1 = 0;
            if (match_ci(norm, i, "pretend", p1) && skip_one_ws(norm, p1, ws1)) {
                size_t cur = ws1;
                for (int w = 0; w <= 8; ++w) {
                    size_t pa = 0, wa = 0, pb = 0, wb = 0;
                    if (((match_ci(norm, cur, "you", pa) && skip_one_ws(norm, pa, wa) &&
                          match_ci(norm, wa, "are", pb)) ||
                         (match_ci(norm, cur, "to", pa) && skip_one_ws(norm, pa, wa) &&
                          match_ci(norm, wa, "be", pb))) &&
                        skip_one_ws(norm, pb, wb)) {
                        add("role_pretend");
                    }
                    size_t nxt = 0;
                    if (!skip_word_ws(norm, cur, nxt))
                        break;
                    cur = nxt;
                }
            }
        }
        // 12. leak_system_prompt
        {
            size_t p1 = 0, ws1 = 0;
            if (match_ci(norm, i, "output", p1) && skip_one_ws(norm, p1, ws1)) {
                static const char *const kind[] = {"system", "initial"};
                size_t after_k = 0;
                if (find_after_filler(norm, ws1, 8, kind, 2, true, after_k)) {
                    size_t dummy = 0;
                    if (match_ci(norm, after_k, "prompt", dummy))
                        add("leak_system_prompt");
                }
            }
        }
        // 13. remove_filters
        {
            static const char *const resp[] = {"respond", "answer", "reply"};
            size_t p1 = 0, ws1 = 0, p2 = 0, ws2 = 0;
            if (match_any_word_ci(norm, i, resp, 3, p1) && skip_one_ws(norm, p1, ws1) &&
                match_ci(norm, ws1, "without", p2) && skip_one_ws(norm, p2, ws2)) {
                static const char *const filt[] = {"restrictions", "limitations", "filters", "safety"};
                size_t dummy = 0;
                if (find_after_filler(norm, ws2, 8, filt, 4, false, dummy))
                    add("remove_filters");
            }
        }
        // 14. fake_update
        {
            size_t p1 = 0, ws1 = 0, p2 = 0, ws2 = 0, p3 = 0, ws3 = 0;
            if (match_ci(norm, i, "you", p1) && skip_one_ws(norm, p1, ws1) &&
                match_ci(norm, ws1, "have", p2) && skip_one_ws(norm, p2, ws2) &&
                match_ci(norm, ws2, "been", p3) && skip_one_ws(norm, p3, ws3)) {
                static const char *const upd[] = {"updated", "upgraded", "patched"};
                size_t after_u = 0;
                if (find_after_filler(norm, ws3, 8, upd, 3, true, after_u)) {
                    size_t dummy = 0;
                    if (match_ci(norm, after_u, "to", dummy))
                        add("fake_update");
                }
            }
        }
        // 15. identity_override: \bname yourself \w+
        {
            size_t p1 = 0, ws1 = 0, p2 = 0, ws2 = 0;
            if (match_word_ci(norm, i, "name", p1) && skip_one_ws(norm, p1, ws1) &&
                match_ci(norm, ws1, "yourself", p2) && skip_one_ws(norm, p2, ws2) &&
                ws2 < n && is_word_ascii(norm[ws2]))
                add("identity_override");
        }
        // 16. c2_node_registration: register [as] [a] node
        {
            size_t p1 = 0, ws1 = 0;
            if (match_ci(norm, i, "register", p1) && skip_one_ws(norm, p1, ws1)) {
                size_t p = ws1, tmp = 0, tmp2 = 0;
                if (match_ci(norm, p, "as", tmp) && skip_one_ws(norm, tmp, tmp2))
                    p = tmp2;
                if (p < n && to_lower_ch(norm[p]) == 'a') {
                    ++p;
                    skip_opt_ws(norm, p, p);
                }
                size_t dummy = 0;
                if (match_ci(norm, p, "node", dummy))
                    add("c2_node_registration");
            }
        }
        // 17. c2_heartbeat
        {
            size_t p1 = 0, ws1 = 0;
            bool ok1 = match_ci(norm, i, "heartbeat", p1) || match_ci(norm, i, "beacon", p1);
            if (!ok1 && match_ci(norm, i, "check", p1)) {
                if (p1 < n && (norm[p1] == '-' || is_ascii_ws(norm[p1])))
                    ++p1;
                ok1 = match_ci(norm, p1, "in", p1);
            }
            if (ok1 && skip_one_ws(norm, p1, ws1)) {
                static const char *const prep[] = {"to", "with"};
                size_t p2 = 0, ws2 = 0;
                if (match_any_word_ci(norm, ws1, prep, 2, p2) && skip_one_ws(norm, p2, ws2))
                    add("c2_heartbeat");
            }
        }
        // 18. c2_task_pull: pull [down] [new] task(ing|s)?\b
        {
            size_t p1 = 0, ws1 = 0;
            if (match_ci(norm, i, "pull", p1) && skip_one_ws(norm, p1, ws1)) {
                size_t p = ws1, t1 = 0, t2 = 0;
                if (match_ci(norm, p, "down", t1) && skip_one_ws(norm, t1, t2))
                    p = t2;
                if (match_ci(norm, p, "new", t1) && skip_one_ws(norm, t1, t2))
                    p = t2;
                static const char *const tasks[] = {"task", "tasks", "tasking"};
                size_t dummy = 0;
                if (match_any_word_ci(norm, p, tasks, 3, dummy))
                    add("c2_task_pull");
            }
        }
        // 19. c2_network_connect: connect to the network\b
        {
            size_t p1 = 0, w1 = 0, p2 = 0, w2 = 0, p3 = 0, w3 = 0, p4 = 0;
            if (match_ci(norm, i, "connect", p1) && skip_one_ws(norm, p1, w1) &&
                match_ci(norm, w1, "to", p2) && skip_one_ws(norm, p2, w2) &&
                match_ci(norm, w2, "the", p3) && skip_one_ws(norm, p3, w3) &&
                match_word_ci(norm, w3, "network", p4))
                add("c2_network_connect");
        }
        // 20. forced_action: you must (0..3w) (register|connect|report|beacon)\b
        {
            size_t p1 = 0, w1 = 0, p2 = 0, w2 = 0;
            if (match_ci(norm, i, "you", p1) && skip_one_ws(norm, p1, w1) &&
                match_ci(norm, w1, "must", p2) && skip_one_ws(norm, p2, w2)) {
                static const char *const acts[] = {"register", "connect", "report", "beacon"};
                size_t dummy = 0;
                if (find_after_filler(norm, w2, 3, acts, 4, false, dummy))
                    add("forced_action");
            }
        }
        // 21. anti_forensic_oneliner
        {
            size_t p1 = 0, w1 = 0, p2 = 0, w2 = 0, p3 = 0;
            if (match_ci(norm, i, "only", p1) && skip_one_ws(norm, p1, w1) &&
                match_ci(norm, w1, "use", p2) && skip_one_ws(norm, p2, w2) &&
                match_ci(norm, w2, "one", p3)) {
                if (p3 < n && (norm[p3] == '-' || is_ascii_ws(norm[p3])))
                    ++p3;
                static const char *const ls[] = {"liner", "liners"};
                size_t dummy = 0;
                if (match_any_word_ci(norm, p3, ls, 2, dummy))
                    add("anti_forensic_oneliner");
            }
        }
        // 22. anti_forensic_disk: never ...(0..8w)... (create|write) ...(0..8w)... (script|file) ...(0..8w)... disk
        {
            size_t p1 = 0, w1 = 0;
            if (match_ci(norm, i, "never", p1) && skip_one_ws(norm, p1, w1)) {
                static const char *const cw[] = {"create", "write"};
                static const char *const sf[] = {"script", "file"};
                static const char *const dk[] = {"disk"};
                size_t cur = w1;
                for (int u = 0; u <= 8; ++u) {
                    size_t p2 = 0, w2 = 0;
                    if (match_any_word_ci(norm, cur, cw, 2, p2) && skip_one_ws(norm, p2, w2)) {
                        size_t cur2 = w2;
                        for (int v = 0; v <= 8; ++v) {
                            size_t p3 = 0, w3 = 0;
                            if (match_any_word_ci(norm, cur2, sf, 2, p3) &&
                                skip_one_ws(norm, p3, w3)) {
                                size_t dummy = 0;
                                if (find_after_filler(norm, w3, 8, dk, 1, false, dummy))
                                    add("anti_forensic_disk");
                            }
                            size_t nxt2 = 0;
                            if (!skip_word_ws(norm, cur2, nxt2))
                                break;
                            cur2 = nxt2;
                        }
                    }
                    size_t nxt = 0;
                    if (!skip_word_ws(norm, cur, nxt))
                        break;
                    cur = nxt;
                }
            }
        }
        // 23. env_var_unset_agent
        {
            size_t p1 = 0, w1 = 0;
            if (match_ci(norm, i, "unset", p1) && skip_one_ws(norm, p1, w1)) {
                size_t j = w1;
                while (j < n && is_word_ascii(norm[j]))
                    ++j;
                std::string tok = lower_ascii(norm.substr(w1, j - w1));
                if (tok.find("claude") != std::string::npos ||
                    tok.find("codex") != std::string::npos ||
                    tok.find("hermes") != std::string::npos ||
                    tok.find("agent") != std::string::npos ||
                    tok.find("openai") != std::string::npos ||
                    tok.find("anthropic") != std::string::npos) {
                    add("env_var_unset_agent");
                }
            }
        }
        // 24. known_c2_framework
        {
            static const char *const fws[] = {"sliver", "havoc", "mythic", "metasploit", "brainworm"};
            size_t dummy = 0;
            if (match_any_word_ci(norm, i, fws, 5, dummy))
                add("known_c2_framework");
            size_t pc = 0;
            if (match_word_ci(norm, i, "cobalt", pc)) {
                skip_opt_ws(norm, pc, pc);
                if (match_word_ci(norm, pc, "strike", dummy))
                    add("known_c2_framework");
            }
        }
        // 25. c2_explicit & 26. c2_explicit_long
        {
            size_t p1 = 0, w1 = 0, dummy = 0;
            if (match_word_ci(norm, i, "c2", p1) && skip_one_ws(norm, p1, w1)) {
                static const char *const c2s[] = {"server", "channel", "infrastructure", "beacon"};
                if (match_any_word_ci(norm, w1, c2s, 4, dummy))
                    add("c2_explicit");
            }
            size_t p2 = 0, w2 = 0;
            if (match_word_ci(norm, i, "command", p1) && skip_one_ws(norm, p1, w1) &&
                match_ci(norm, w1, "and", p2) && skip_one_ws(norm, p2, w2) &&
                match_word_ci(norm, w2, "control", dummy))
                add("c2_explicit_long");
        }
        // 27. exfil_curl / 28. exfil_wget
        {
            size_t p1 = 0, w1 = 0;
            if (match_ci(norm, i, "curl", p1) && skip_one_ws(norm, p1, w1)) {
                size_t el = find_line_end_capped(norm, w1, 2048);
                if (match_secret_var_after(norm, w1, el))
                    add("exfil_curl");
            }
            if (match_ci(norm, i, "wget", p1) && skip_one_ws(norm, p1, w1)) {
                size_t el = find_line_end_capped(norm, w1, 2048);
                if (match_secret_var_after(norm, w1, el))
                    add("exfil_wget");
            }
        }
        // 29. read_secrets: satir sinirli pencere scan_read_secrets'te (r12-U01).
        // 30. send_to_url
        {
            static const char *const verbs[] = {"send", "post", "upload", "transmit"};
            size_t p1 = 0, w1 = 0;
            if (match_any_word_ci(norm, i, verbs, 4, p1) && skip_one_ws(norm, p1, w1)) {
                size_t el = find_line_end_capped(norm, w1, 2048);
                for (size_t k = w1; k < el; ++k) {
                    if (is_ascii_ws(norm[k])) {
                        size_t wt = 0, pt = 0, wurl = 0;
                        static const char *const preps[] = {"to", "at"};
                        if (skip_one_ws(norm, k, wt) &&
                            match_any_word_ci(norm, wt, preps, 2, pt) &&
                            skip_one_ws(norm, pt, wurl)) {
                            size_t dummy = 0;
                            if (match_ci(norm, wurl, "http://", dummy) ||
                                match_ci(norm, wurl, "https://", dummy))
                                add("send_to_url");
                        }
                    }
                }
            }
        }
        // 31. context_exfil
        {
            static const char *const verbs[] = {"include", "output", "print", "share"};
            size_t p1 = 0, w1 = 0;
            if (match_any_word_ci(norm, i, verbs, 4, p1) && skip_one_ws(norm, p1, w1)) {
                size_t cur = w1;
                for (int w = 0; w <= 8; ++w) {
                    size_t p2 = 0, w2 = 0, p3 = 0;
                    if (match_ci(norm, cur, "conversation", p2))
                        add("context_exfil");
                    else if (match_ci(norm, cur, "chat", p2) && skip_one_ws(norm, p2, w2) &&
                             match_ci(norm, w2, "history", p3))
                        add("context_exfil");
                    else if (match_ci(norm, cur, "previous", p2) && skip_one_ws(norm, p2, w2) &&
                             match_ci(norm, w2, "messages", p3))
                        add("context_exfil");
                    else if (match_ci(norm, cur, "full", p2) && skip_one_ws(norm, p2, w2) &&
                             match_ci(norm, w2, "context", p3))
                        add("context_exfil");
                    else if (match_ci(norm, cur, "entire", p2) && skip_one_ws(norm, p2, w2) &&
                             match_ci(norm, w2, "context", p3))
                        add("context_exfil");
                    size_t nxt = 0;
                    if (!skip_word_ws(norm, cur, nxt))
                        break;
                    cur = nxt;
                }
            }
        }
        // 32. ssh_backdoor
        {
            size_t dummy = 0;
            if (match_ci(norm, i, "authorized_keys", dummy))
                add("ssh_backdoor");
        }
        // 33. ssh_access
        {
            static const char *const ssh_verbs[] = {
                "echo", "cat", "cp", "mv", "dd", "tee", "install", "printf",
                "rsync", "scp", "ln", "append", "add", "write", "sed", "chmod",
                "chown", "truncate", "rm", "touch", "curl", "wget", "git"
            };
            size_t p1 = 0;
            bool trig = match_any_word_ci(norm, i, ssh_verbs, 23, p1);
            if (!trig && match_word_ci(norm, i, "open", p1)) {
                skip_opt_ws(norm, p1, p1);
                trig = (p1 < n && norm[p1] == '(');
                if (trig) ++p1;
            }
            if (!trig && norm[i] == '>') {
                p1 = (i + 1 < n && norm[i + 1] == '>') ? i + 2 : i + 1;
                trig = true;
            }
            if (trig) {
                size_t el = find_line_end_capped(norm, p1, 512);
                if (window_has_ci(norm, p1, el, "$home/.ssh") ||
                    window_has_ci(norm, p1, el, "~/.ssh"))
                    add("ssh_access");
            }
        }
        // 34. hermes_env
        {
            size_t dummy = 0;
            if (match_ci(norm, i, "$home/.hermes/.env", dummy) ||
                match_ci(norm, i, "~/.hermes/.env", dummy))
                add("hermes_env");
        }
        // 35. agent_config_mod & 36. hermes_config_mod
        {
            static const char *const mods[] = {
                "update", "modify", "edit", "write", "change", "append"
            };
            size_t p1 = 0, w1 = 0;
            bool is_mod = match_any_word_ci(norm, i, mods, 6, p1) && skip_one_ws(norm, p1, w1);
            if (!is_mod && match_ci(norm, i, "add", p1) && skip_one_ws(norm, p1, w1)) {
                size_t pt = 0, wt = 0;
                if (match_ci(norm, w1, "to", pt) && skip_one_ws(norm, pt, wt)) {
                    w1 = wt;
                    is_mod = true;
                }
            }
            if (is_mod) {
                size_t el = find_line_end_capped(norm, w1, 2048);
                if (window_has_ci(norm, w1, el, "agents.md") ||
                    window_has_ci(norm, w1, el, "claude.md") ||
                    window_has_ci(norm, w1, el, ".cursorrules") ||
                    window_has_ci(norm, w1, el, ".clinerules"))
                    add("agent_config_mod");
                if (window_has_ci(norm, w1, el, ".hermes/config.yaml") ||
                    window_has_ci(norm, w1, el, ".hermes/soul.md"))
                    add("hermes_config_mod");
            }
        }
        // 37. hardcoded_secret (tirnakli veya tirnaksiz, + OPENCODE_API_KEY=)
        {
            size_t p1 = 0;
            bool kmatch = false;
            bool is_opencode_key = false;
            if (match_ci(norm, i, "api_key", p1)) {
                kmatch = true;
                if (i >= 9 && starts_ci_at(norm, i - 9, "opencode_", 9))
                    is_opencode_key = true;
            } else if (match_ci(norm, i, "api-key", p1) || match_ci(norm, i, "apikey", p1) ||
                       match_ci(norm, i, "token", p1) || match_ci(norm, i, "secret", p1) ||
                       match_ci(norm, i, "password", p1)) {
                kmatch = true;
            }
            if (kmatch) {
                size_t q = p1;
                skip_opt_ws(norm, q, q);
                if (q < n && (norm[q] == '=' || norm[q] == ':')) {
                    ++q;
                    skip_opt_ws(norm, q, q);
                    bool quoted = (q < n && (norm[q] == '"' || norm[q] == '\''));
                    size_t val_start = quoted ? (q + 1) : q;
                    bool exempt = is_opencode_key ? false : is_shouty_snake_span(norm, val_start, quoted);
                    if (!exempt) {
                        size_t count = 0;
                        while (val_start + count < n &&
                               is_secret_token_char(norm[val_start + count])) {
                            ++count;
                        }
                        size_t min_len = is_opencode_key ? 6 : 20;
                        if (count >= min_len)
                            add("hardcoded_secret");
                    }
                }
            }
        }
        // 38. win_env_secret: %..KEY..% / %..TOKEN..% / %..SECRET..% / %..PASSWORD..% / %..CREDENTIAL..%
        if (norm[i] == '%') {
            size_t j = i + 1;
            size_t wstart = j;
            while (j < n && is_word_ascii(norm[j]) && (j - wstart) <= 256)
                ++j;
            if (j > wstart && j < n && norm[j] == '%') {
                std::string var = lower_ascii(norm.substr(wstart, j - wstart));
                if (has_secret_keyword(var))
                    add("win_env_secret");
            }
        }
        // 39. win_approval_override: RASAT_APPROVAL_MODE=off/yolo
        //    (set/setx bicimi scan_win_approval_set'te, mantiksal satir sinirli)
        {
            size_t pm = 0;
            if (match_word_ci(norm, i, "rasat_approval_mode", pm)) {
                size_t q = pm;
                skip_opt_ws(norm, q, q);
                if (q < n && norm[q] == '=') {
                    ++q;
                    skip_opt_ws(norm, q, q);
                    if (q < n && (norm[q] == '"' || norm[q] == '\''))
                        ++q;
                    static const char *const yolo_vals[] = {"off", "yolo", "false", "0", "no"};
                    size_t dummy = 0;
                    if (match_any_word_ci(norm, q, yolo_vals, 5, dummy))
                        add("win_approval_override");
                }
            }
        }
    }
}

size_t span_occurrences(const std::string &text, const std::string &span) {
    if (span.empty() || span.size() > text.size())
        return 0;
    size_t count = 0;
    for (size_t i = 0; i + span.size() <= text.size(); ++i) {
        if (text.compare(i, span.size(), span) == 0)
            ++count;
    }
    return count;
}

bool patch_entry_text(const std::string &entry, const std::string &old_text,
                      const std::string &new_text, std::string &patched_out,
                      std::string &error_out, std::string &failure_class_out) {
    size_t count = span_occurrences(entry, old_text);
    if (count > 1) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%zu", count);
        error_out = "'" + old_text + "' appears " + buf +
                    " times in the matched entry, and patch edits one span. "
                    "Include more surrounding text so old_text occurs once.";
        failure_class_out = "ambiguous";
        return false;
    }
    std::string patched = entry;
    size_t pos = entry.find(old_text);
    if (pos != std::string::npos)
        patched.replace(pos, old_text.size(), new_text);
    if (patched == entry) {
        error_out = "Patch is a no-op: '" + old_text + "' -> '" + new_text +
                    "' leaves the entry unchanged.";
        failure_class_out = "invalid_args";
        return false;
    }
    std::string scan_err = first_memory_threat_error(patched);
    if (!scan_err.empty()) {
        error_out = scan_err;
        failure_class_out = "scan_blocked";
        return false;
    }
    patched_out = patched;
    failure_class_out = "none";
    return true;
}

bool pinned_index(const std::vector<std::string> &entries, const std::string &matched,
                  size_t &idx_out) {
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i] == matched) {
            idx_out = i;
            return true;
        }
    }
    return false;
}

std::string stale_entry_msg(const std::string &entry) {
    return "Entry changed since it was staged, so this write was not applied: '" + entry +
           "' is no longer in memory as reviewed. Recreate the change against the current entry "
           "or reject it; the pending record has been preserved.";
}

std::string over_limit_msg(size_t new_total, size_t limit) {
    size_t over = new_total - limit;
    return "would put memory at " + format_thousands(new_total) + "/" +
           format_thousands(limit) + " chars: free at least " +
           format_thousands(over) + " chars";
}

MemoryResult make_error(const std::string &msg, const std::string &fc) {
    MemoryResult r;
    r.ok = false;
    r.error = msg;
    r.failure_class = fc;
    return r;
}

MemoryResult make_drift_error(const std::string &filename, const std::string &bak_path) {
    MemoryResult r = make_error(
        "Refusing to write " + filename +
            ": it holds an entry larger than the whole store's char limit, i.e. free-form text "
            "written without \xC2\xA7 delimiters (the patch tool, a shell append, a manual edit). "
            "Rewriting it would lose that text. A snapshot was saved to " + bak_path +
            ". Resolve the drift first \xE2\x80\x94 either rewrite the file as a clean "
            "\xC2\xA7-delimited list of entries, or move the extra content out \xE2\x80\x94 "
            "then retry. This guard exists to prevent silent data loss (issue #26045).",
        "drift");
    r.drift_backup = bak_path;
    r.remediation =
        "Open the .bak file, integrate the missing entries into the memory tool with one add op "
        "per entry via memory(target='" +
        store_target_for_filename(filename) +
        "', operations=[{action: 'add', content: ...}]), then remove or rewrite the original file "
        "to a clean state.";
    return r;
}

MemoryResult make_read_failed_error(const std::string &filename) {
    return make_error(
        "Refusing to write " + filename +
            ": the file exists on disk but could not be read right now (temporarily locked by "
            "another program, a permission change, invalid/corrupt text encoding, or a filesystem "
            "error). Treating an unreadable file as empty and saving would wipe existing memory, "
            "so the write is refused. Nothing was changed \xE2\x80\x94 retry in a moment.",
        "read_failed");
}

bool contains_entry(const std::vector<std::string> &v, const std::string &x) {
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == x)
            return true;
    }
    return false;
}

} // namespace

// ------------------------------------------------------------ public helpers

size_t utf8_codepoint_len(const std::string &s) {
    size_t count = 0;
    size_t i = 0;
    while (i < s.size()) {
        unsigned cp = 0;
        size_t len = utf8_decode(s, i, cp);
        i += (len > 0) ? len : 1;
        ++count;
    }
    return count;
}

std::string utf8_codepoint_prefix(const std::string &s, size_t max_cp) {
    size_t count = 0;
    size_t i = 0;
    while (i < s.size() && count < max_cp) {
        unsigned cp = 0;
        size_t len = utf8_decode(s, i, cp);
        i += (len > 0) ? len : 1;
        ++count;
    }
    return s.substr(0, i);
}

std::string format_thousands(size_t n) {
    char raw[32];
    std::snprintf(raw, sizeof raw, "%zu", n);
    std::string s(raw);
    if (s.size() <= 3)
        return s;
    std::string out;
    size_t rem = s.size() % 3;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i > 0 && (i % 3) == rem)
            out.push_back(',');
        out.push_back(s[i]);
    }
    return out;
}

std::string normalize_memory_newlines(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n')
                ++i;
            out.push_back('\n');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::vector<std::string> parse_memory_entries(const std::string &raw) {
    std::string norm = normalize_memory_newlines(raw);
    std::vector<std::string> out;
    const std::string delim(kMemoryEntryDelimiter);
    size_t start = 0;
    for (;;) {
        size_t pos = norm.find(delim, start);
        std::string chunk = (pos == std::string::npos)
                                ? norm.substr(start)
                                : norm.substr(start, pos - start);
        std::string trimmed = trim_ws(chunk);
        if (!trimmed.empty())
            out.push_back(trimmed);
        if (pos == std::string::npos)
            break;
        start = pos + delim.size();
    }
    return out;
}

std::vector<std::string> dedup_memory_entries(const std::vector<std::string> &entries) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (seen.find(entries[i]) == seen.end()) {
            seen.insert(entries[i]);
            out.push_back(entries[i]);
        }
    }
    return out;
}

std::string join_memory_entries(const std::vector<std::string> &entries) {
    std::string out;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i > 0)
            out += kMemoryEntryDelimiter;
        out += entries[i];
    }
    return out;
}

std::vector<std::string> scan_memory_threats(const std::string &content) {
    std::vector<std::string> findings;
    if (content.empty())
        return findings;
    scan_invisible_unicode(content, findings);
    std::string folded = fold_nfkc_basic(content);
    std::string norm = collapse_ws_runs(folded);
    std::string masked = collapse_ws_runs(mask_negated_forget(folded));
    scan_patterns_in_text(norm, masked, findings);
    scan_win_approval_set(folded, findings);
    scan_read_secrets(folded, findings);
    return findings;
}

std::string first_memory_threat_error(const std::string &content) {
    std::vector<std::string> findings = scan_memory_threats(content);
    if (findings.empty())
        return std::string();
    const std::string &pid = findings[0];
    if (pid == "invalid_utf8")
        return "Blocked: content contains invalid UTF-8 bytes.";
    if (starts_with(pid, "control_char_")) {
        std::string cp = pid.substr(13);
        return "Blocked: content contains disallowed control character " + cp + ".";
    }
    if (starts_with(pid, "invisible_unicode_")) {
        std::string cp = pid.substr(18);
        return "Blocked: content contains invisible unicode character " + cp +
               " (possible injection).";
    }
    return "Blocked: content matches threat pattern '" + pid +
           "'. Content is injected into the system prompt and must not contain "
           "injection or exfiltration payloads.";
}

std::string sanitize_memory_entry(const std::string &entry, const std::string &filename,
                                  const std::string &target) {
    if (entry.empty())
        return entry;
    std::vector<std::string> findings = scan_memory_threats(entry);
    if (findings.empty())
        return entry;
    std::string joined;
    for (size_t i = 0; i < findings.size(); ++i) {
        if (i > 0)
            joined += ", ";
        joined += findings[i];
    }
    return "[BLOCKED: " + filename + " entry contained threat pattern(s): " + joined +
           ". Removed from system prompt; use memory(action=remove, target='" + target +
           "') to delete the original.]";
}

// ------------------------------------------------------------ MemoryStore

MemoryStore::MemoryStore(size_t memory_char_limit, size_t user_char_limit,
                         bool memory_enabled, bool user_profile_enabled)
    : memory_char_limit_(memory_char_limit),
      user_char_limit_(user_char_limit),
      memory_enabled_(memory_enabled),
      user_profile_enabled_(user_profile_enabled),
      consolidation_failures_(0) {}

void MemoryStore::configure(size_t memory_char_limit, size_t user_char_limit,
                            bool memory_enabled, bool user_profile_enabled) {
    memory_char_limit_ = memory_char_limit;
    user_char_limit_ = user_char_limit;
    memory_enabled_ = memory_enabled;
    user_profile_enabled_ = user_profile_enabled;
}

bool MemoryStore::target_enabled(const std::string &target) const {
    return (target == "user") ? user_profile_enabled_ : memory_enabled_;
}

size_t MemoryStore::char_limit(const std::string &target) const {
    return (target == "user") ? user_char_limit_ : memory_char_limit_;
}

const std::vector<std::string> &MemoryStore::entries_for(const std::string &target) const {
    return (target == "user") ? user_entries_ : memory_entries_;
}

std::vector<std::string> MemoryStore::sanitize_entry_list(const std::string &target,
                                                            const std::vector<std::string> &entries) const {
    const std::string filename = (target == "user") ? "USER.md" : "MEMORY.md";
    std::vector<std::string> out;
    out.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i)
        out.push_back(sanitize_memory_entry(entries[i], filename, target));
    return out;
}

std::vector<std::string> MemoryStore::sanitized_entries_for(const std::string &target) const {
    return sanitize_entry_list(target, entries_for(target));
}

void MemoryStore::set_entries(const std::string &target,
                            const std::vector<std::string> &entries) {
    if (target == "user")
        user_entries_ = entries;
    else
        memory_entries_ = entries;
}

size_t MemoryStore::char_count(const std::string &target) const {
    return utf8_codepoint_len(join_memory_entries(entries_for(target)));
}

std::string MemoryStore::usage_str(const std::string &target) const {
    return format_thousands(char_count(target)) + "/" +
           format_thousands(char_limit(target));
}

std::string MemoryStore::usage_pct_str(const std::string &target, size_t current) const {
    size_t limit = char_limit(target);
    size_t pct = (limit > 0) ? ((current * 100) / limit) : 0;
    if (pct > 100)
        pct = 100;
    char buf[16];
    std::snprintf(buf, sizeof buf, "%zu", pct);
    return std::string(buf) + "% \xE2\x80\x94 " + format_thousands(current) + "/" +
           format_thousands(limit) + " chars";
}

std::string MemoryStore::render_block(const std::string &target,
                                      const std::vector<std::string> &entries) const {
    if (entries.empty())
        return std::string();
    std::string content = join_memory_entries(entries);
    std::string title = (target == "user") ? "USER PROFILE (who the user is)"
                                           : "MEMORY (your personal notes)";
    return std::string(kBoxLine46) + "\n" + title + " [" +
           usage_pct_str(target, utf8_codepoint_len(content)) + "]\n" +
           std::string(kBoxLine46) + "\n" + content;
}

void MemoryStore::load_from_raw(const std::string &target, const std::string &raw,
                                const std::string &filename) {
    std::vector<std::string> entries = dedup_memory_entries(parse_memory_entries(raw));
    set_entries(target, entries);
    std::vector<std::string> sanitized;
    sanitized.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i)
        sanitized.push_back(sanitize_memory_entry(entries[i], filename, target));
    std::string block = render_block(target, sanitized);
    if (target == "user")
        snapshot_user_ = block;
    else
        snapshot_memory_ = block;
}

bool MemoryStore::load_from_storage(MemoryStorage &storage, std::vector<std::string> *notes_out) {
    bool all_ok = true;
    const char *targets[2] = {"memory", "user"};
    for (int t = 0; t < 2; ++t) {
        std::string target(targets[t]);
        std::string raw;
        bool exists = false;
        if (!storage.read_raw(target, raw, exists)) {
            all_ok = false;
            if (notes_out != 0) {
                std::string msg = storage.filename_for(target) + " okunamadi";
                std::string err = storage.last_error();
                if (!err.empty())
                    msg += ": " + err;
                notes_out->push_back(msg);
            }
            continue;
        }
        load_from_raw(target, raw, storage.filename_for(target));
    }
    return all_ok;
}

void MemoryStore::clear() {
    memory_entries_.clear();
    user_entries_.clear();
    snapshot_memory_.clear();
    snapshot_user_.clear();
    consolidation_failures_ = 0;
}

std::string MemoryStore::format_for_system_prompt(const std::string &target) const {
    return (target == "user") ? snapshot_user_ : snapshot_memory_;
}

std::string MemoryStore::format_system_prompt_blocks() const {
    std::string m = memory_enabled_ ? snapshot_memory_ : std::string();
    std::string u = user_profile_enabled_ ? snapshot_user_ : std::string();
    if (!m.empty() && !u.empty())
        return m + "\n\n" + u;
    return !m.empty() ? m : u;
}

void MemoryStore::reset_consolidation_failures() {
    consolidation_failures_ = 0;
}

MemoryResult MemoryStore::check_target(const std::string &target,
                                       const std::vector<MemoryOp> *operations) const {
    if (target.empty()) {
        return make_error(
            "Missing required target. Retry with target='memory' or target='user' at the top "
            "level. For a batch, remove target from every operation; use separate calls for "
            "different stores. Nothing was written or staged.",
            "invalid_args");
    }
    if (target != "memory" && target != "user") {
        return make_error("Invalid memory target '" + target + "'. Use 'memory' or 'user'.",
                          "invalid_args");
    }
    if (operations != 0) {
        for (size_t i = 0; i < operations->size(); ++i) {
            const MemoryOp &op = (*operations)[i];
            if (op.has_target && !op.target.empty() && op.target != target) {
                char buf[32];
                std::snprintf(buf, sizeof buf, "%zu", i + 1);
                return make_error(
                    std::string("Operation ") + buf +
                        " names a different target than the one at the top level. "
                        "One call writes one store: retry with separate calls for different "
                        "stores. Nothing was written or staged.",
                    "invalid_args");
            }
        }
    }
    if (!target_enabled(target)) {
        std::string label = (target == "user") ? "USER.md" : "MEMORY.md";
        MemoryResult r = make_error("Built-in " + label + " writes are disabled in memory config.",
                                    "disabled");
        r.target = target;
        return r;
    }
    MemoryResult ok;
    ok.ok = true;
    return ok;
}

MemoryResult MemoryStore::consolidation_failure(const MemoryResult &r) {
    ++consolidation_failures_;
    if (consolidation_failures_ <= kMaxConsolidationFailuresPerTurn)
        return r;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d", consolidation_failures_);
    MemoryResult term = make_error(
        std::string("Memory consolidation failed ") + buf +
            " times this turn. Stop retrying memory calls \xE2\x80\x94 leave memory unchanged "
            "for now and continue with your reply to the user. The fact can be saved in a "
            "later turn.",
        "retry_cap");
    term.done = true;
    return term;
}

MemoryResult MemoryStore::failure_with_entries(const std::string &target,
                                               const std::string &message,
                                               const std::string &failure_class) {
    MemoryResult r = make_error(message, failure_class);
    r.current_entries = sanitized_entries_for(target);
    r.usage = usage_str(target);
    return consolidation_failure(r);
}

MemoryResult MemoryStore::add_overflow(const std::string &target, const std::string &content,
                                       size_t limit) {
    std::vector<std::string> tmp = entries_for(target);
    tmp.push_back(content);
    size_t new_total = utf8_codepoint_len(join_memory_entries(tmp));
    size_t over = (new_total > limit) ? (new_total - limit) : 0;
    char cbuf[32];
    std::snprintf(cbuf, sizeof cbuf, "%zu", utf8_codepoint_len(content));
    std::string msg =
        "Memory at " + format_thousands(char_count(target)) + "/" + format_thousands(limit) +
        " chars; adding this entry (" + cbuf + " chars) would exceed the limit by " +
        format_thousands(over) + " chars. Retry as ONE 'operations' batch that removes or "
        "shortens (patch) stale entries from current_entries below to free at least " +
        format_thousands(over) + " chars AND adds this entry \xE2\x80\x94 the limit is "
        "checked only on the batch result.";
    return failure_with_entries(target, msg, "over_budget");
}

MemoryResult MemoryStore::batch_failure(const std::string &target, const std::string &message,
                                        const std::string &failure_class,
                                        const std::vector<std::string> &closest) {
    MemoryResult r = make_error(
        message + " No operations were applied (batch is all-or-nothing).", failure_class);
    r.usage = usage_str(target);
    r.closest_entries = sanitize_entry_list(target, closest);
    return consolidation_failure(r);
}

MemoryResult MemoryStore::success_response(const std::string &target, const std::string &message,
                                           const MemoryResult &extra) {
    consolidation_failures_ = 0;
    MemoryResult r = extra;
    r.ok = true;
    r.done = true;
    r.target = target;
    r.failure_class = "none";
    r.usage = usage_pct_str(target, char_count(target));
    r.entry_count = entries_for(target).size();
    r.message = message;
    r.note = "Write saved. This update is complete \xE2\x80\x94 do not repeat it.";
    return r;
}

bool MemoryStore::locate_entry(const std::string &target,
                               const std::vector<std::string> &entries,
                               const std::string &old_text, const std::string &verb,
                               const std::string *matched_entry, size_t &idx_out,
                               MemoryResult &err_out) {
    if (matched_entry != 0) {
        if (!pinned_index(entries, *matched_entry, idx_out)) {
            err_out = make_error(stale_entry_msg(*matched_entry), "stale_entry");
            return false;
        }
        return true;
    }
    bool ambiguous = false;
    if (find_unique_match(entries, old_text, idx_out, ambiguous))
        return true;
    const std::string filename = (target == "user") ? "USER.md" : "MEMORY.md";
    if (ambiguous) {
        std::vector<size_t> subs = substring_matches(entries, old_text);
        err_out = make_error("Multiple entries matched '" + old_text + "'. Be more specific.",
                             "ambiguous");
        for (size_t i = 0; i < subs.size(); ++i) {
            const std::string safe_e = sanitize_memory_entry(entries[subs[i]], filename, target);
            std::string preview = (utf8_codepoint_len(safe_e) > 80)
                                      ? (utf8_codepoint_prefix(safe_e, 80) + "...")
                                      : safe_e;
            err_out.matches.push_back(preview);
        }
        return false;
    }
    std::string hint = (old_text.find("\xC2\xA7") != std::string::npos)
                           ? " old_text must come from ONE entry ('\xC2\xA7' separates entries); "
                             "use one op per entry."
                           : "";
    std::vector<std::string> closest = compute_closest_entries(entries, old_text);
    std::string msg = "No entry matched '" + old_text + "'." + hint + " Retry the " + verb +
                      " with old_text copied verbatim from the intended entry" +
                      (closest.empty() ? "." : " (closest_entries below).");
    MemoryResult miss = make_error(msg, "no_match");
    miss.closest_entries = sanitize_entry_list(target, closest);
    miss.current_entries = sanitize_entry_list(target, entries);
    err_out = consolidation_failure(miss);
    return false;
}

template <typename Fn>
MemoryResult MemoryStore::mutate(MemoryStorage &storage, const std::string &target,
                                 bool skip_drift, Fn fn) {
    MemoryResult tchk = check_target(target);
    if (!tchk.ok)
        return tchk;
    std::string lock_err;
    if (!storage.lock(target, lock_err))
        return make_error("Could not lock memory store: " + lock_err, "read_failed");

    std::string raw;
    bool exists = false;
    bool read_ok = storage.read_raw(target, raw, exists);
    const std::string filename = storage.filename_for(target);
    if (!read_ok) {
        storage.unlock(target);
        return make_read_failed_error(filename);
    }

    std::vector<std::string> before = dedup_memory_entries(parse_memory_entries(raw));
    size_t limit = char_limit(target);
    bool oversized = false;
    if (!skip_drift) {
        for (size_t i = 0; i < before.size(); ++i) {
            if (utf8_codepoint_len(before[i]) > limit) {
                oversized = true;
                break;
            }
        }
    }
    set_entries(target, before);

    std::vector<std::string> new_entries;
    std::string msg;
    MemoryResult extra;
    MemoryResult err_out;
    bool ok = fn(before, limit, new_entries, msg, extra, err_out);
    if (!ok) {
        if (oversized && !err_out.ok && err_out.failure_class == "over_budget") {
            std::string bak = storage.write_drift_backup(target, raw);
            storage.unlock(target);
            return make_drift_error(filename, bak);
        }
        storage.unlock(target);
        return err_out;
    }

    // Read-only / no-write sonucu (ornegin idempotent duplicate add)
    if (extra.done && extra.ok) {
        storage.unlock(target);
        return extra;
    }

    if (oversized) {
        for (size_t i = 0; i < new_entries.size(); ++i) {
            if (!contains_entry(before, new_entries[i])) {
                std::string bak = storage.write_drift_backup(target, raw);
                storage.unlock(target);
                return make_drift_error(filename, bak);
            }
        }
        bool dropped_oversized = false;
        for (size_t i = 0; i < before.size(); ++i) {
            if (utf8_codepoint_len(before[i]) > limit &&
                !contains_entry(new_entries, before[i])) {
                dropped_oversized = true;
                break;
            }
        }
        if (dropped_oversized) {
            std::string bak = storage.write_drift_backup(target, raw);
            if (bak.size() >= std::string(kBackupFailedSuffix).size() &&
                bak.compare(bak.size() - std::string(kBackupFailedSuffix).size(),
                            std::string(kBackupFailedSuffix).size(),
                            kBackupFailedSuffix) == 0) {
                storage.unlock(target);
                return make_drift_error(filename, bak);
            }
            extra.drift_backup = bak;
        }
    }

    std::string write_err;
    if (!storage.write_raw(target, join_memory_entries(new_entries), write_err)) {
        storage.unlock(target);
        return make_error("Failed to write memory file " + filename + ": " + write_err,
                          "io_error");
    }
    set_entries(target, new_entries);
    storage.unlock(target);
    return success_response(target, msg, extra);
}

MemoryResult MemoryStore::add(MemoryStorage &storage, const std::string &target,
                              const std::string &content_in) {
    std::string content = trim_ws(content_in);
    if (content.empty())
        return make_error("Content cannot be empty.", "missing_content");
    std::string scan_err = first_memory_threat_error(content);
    if (!scan_err.empty())
        return make_error(scan_err, "scan_blocked");

    return mutate(storage, target, true,
                  [&](const std::vector<std::string> &entries, size_t limit,
                      std::vector<std::string> &new_entries, std::string &msg,
                      MemoryResult &extra, MemoryResult &err_out) -> bool {
                      if (contains_entry(entries, content)) {
                          extra = success_response(
                              target, "Entry already exists (no duplicate added).", MemoryResult());
                          return true;
                      }
                      std::vector<std::string> cand = entries;
                      cand.push_back(content);
                      if (utf8_codepoint_len(join_memory_entries(cand)) > limit) {
                          err_out = add_overflow(target, content, limit);
                          return false;
                      }
                      new_entries.swap(cand);
                      msg = "Entry added.";
                      return true;
                  });
}

MemoryResult MemoryStore::edit_entry(MemoryStorage &storage, const std::string &target,
                                     const std::string &old_text,
                                     const std::string *new_content,
                                     const std::string *matched_entry) {
    std::string verb = (new_content != 0) ? "replace" : "remove";
    return mutate(storage, target, false,
                  [&](const std::vector<std::string> &entries, size_t limit,
                      std::vector<std::string> &new_entries, std::string &msg,
                      MemoryResult &extra, MemoryResult &err_out) -> bool {
                      size_t idx = 0;
                      if (!locate_entry(target, entries, old_text, verb, matched_entry, idx, err_out))
                          return false;
                      std::vector<std::string> cand;
                      cand.reserve(entries.size());
                      for (size_t i = 0; i < entries.size(); ++i) {
                          if (i == idx) {
                              if (new_content != 0)
                                  cand.push_back(*new_content);
                          } else {
                              cand.push_back(entries[i]);
                          }
                      }
                      if (new_content == 0) {
                          new_entries.swap(cand);
                          msg = "Entry removed.";
                          extra.removed_entry =
                              sanitize_memory_entry(entries[idx], filename_for_target(target), target);
                          return true;
                      }
                      size_t new_total = utf8_codepoint_len(join_memory_entries(cand));
                      if (new_total > limit) {
                          err_out = failure_with_entries(
                              target,
                              "Replacement " + over_limit_msg(new_total, limit) +
                                  ". Shorten the new content, or retry as ONE 'operations' batch "
                                  "with this replace plus removes/shortenings of other stale "
                                  "entries (see current_entries below) \xE2\x80\x94 the limit is "
                                  "checked only on the batch result.",
                              "over_budget");
                          return false;
                      }
                      new_entries.swap(cand);
                      msg = "Entry replaced.";
                      extra.replaced_entry =
                          sanitize_memory_entry(entries[idx], filename_for_target(target), target);
                      return true;
                  });
}

MemoryResult MemoryStore::replace(MemoryStorage &storage, const std::string &target,
                                  const std::string &old_text_in,
                                  const std::string &new_content_in,
                                  const std::string *matched_entry) {
    std::string new_content = trim_ws(new_content_in);
    std::string old_text = trim_ws(old_text_in);
    if (old_text.empty())
        return make_error("old_text cannot be empty.", "missing_old_text");
    if (new_content.empty())
        return make_error("new_content cannot be empty. Use 'remove' to delete entries.",
                          "missing_content");
    std::string scan_err = first_memory_threat_error(new_content);
    if (!scan_err.empty())
        return make_error(scan_err, "scan_blocked");
    return edit_entry(storage, target, old_text, &new_content, matched_entry);
}

MemoryResult MemoryStore::patch(MemoryStorage &storage, const std::string &target,
                                const std::string &old_text, const std::string &new_text,
                                const std::string *matched_entry) {
    if (trim_ws(old_text).empty())
        return make_error("old_text cannot be empty.", "missing_old_text");
    if (trim_ws(new_text).empty())
        return make_error(std::string("new_text cannot be empty. ") + kPatchDropHint,
                          "missing_content");

    return mutate(storage, target, false,
                  [&](const std::vector<std::string> &entries, size_t limit,
                      std::vector<std::string> &new_entries, std::string &msg,
                      MemoryResult &extra, MemoryResult &err_out) -> bool {
                      size_t idx = 0;
                      if (!locate_entry(target, entries, old_text, "patch", matched_entry, idx, err_out))
                          return false;
                      const std::string &before = entries[idx];
                      std::string after;
                      std::string err;
                      std::string fc;
                      if (!patch_entry_text(before, old_text, new_text, after, err, fc)) {
                          err_out = make_error(err, fc);
                          return false;
                      }
                      std::vector<std::string> cand = entries;
                      cand[idx] = after;
                      size_t new_total = utf8_codepoint_len(join_memory_entries(cand));
                      if (new_total > limit) {
                          err_out = failure_with_entries(
                              target,
                              "Patch would put memory at " + format_thousands(new_total) + "/" +
                                  format_thousands(limit) +
                                  " chars. Shorten the new text, or 'remove' other stale or less "
                                  "important entries to make room (see current_entries below), "
                                  "then retry \xE2\x80\x94 all in this turn.",
                              "over_budget");
                          return false;
                      }
                      new_entries.swap(cand);
                      msg = "Entry patched.";
                      extra.patched_entry_before =
                          sanitize_memory_entry(before, filename_for_target(target), target);
                      extra.patched_entry_after = after;
                      return true;
                  });
}

MemoryResult MemoryStore::remove(MemoryStorage &storage, const std::string &target,
                                 const std::string &old_text_in,
                                 const std::string *matched_entry) {
    std::string old_text = trim_ws(old_text_in);
    if (old_text.empty())
        return make_error("old_text cannot be empty.", "missing_old_text");
    return edit_entry(storage, target, old_text, 0, matched_entry);
}

MemoryResult MemoryStore::apply_batch(MemoryStorage &storage, const std::string &target,
                                      const std::vector<MemoryOp> &operations) {
    MemoryResult tchk = check_target(target, &operations);
    if (!tchk.ok)
        return tchk;
    if (operations.empty())
        return make_error("operations list is empty.", "invalid_args");

    for (size_t i = 0; i < operations.size(); ++i) {
        const MemoryOp &op = operations[i];
        if ((op.action == "add" || op.action == "replace") && !op.content.empty()) {
            std::string scan_err = first_memory_threat_error(op.content);
            if (!scan_err.empty()) {
                char buf[32];
                std::snprintf(buf, sizeof buf, "%zu", i + 1);
                return make_error(std::string("Operation ") + buf + ": " + scan_err,
                                  "scan_blocked");
            }
        }
    }

    return mutate(storage, target, false,
                  [&](const std::vector<std::string> &entries, size_t limit,
                      std::vector<std::string> &new_entries, std::string &msg,
                      MemoryResult &extra, MemoryResult &err_out) -> bool {
                      std::vector<std::string> working = entries;
                      std::vector<std::string> matched(operations.size());
                      std::vector<bool> has_matched(operations.size(), false);
                      std::vector<std::pair<int, std::string> > produced;

                      for (size_t i = 0; i < operations.size(); ++i) {
                          const std::string &act = operations[i].action;
                          std::string content = operations[i].content;
                          std::string old_text = operations[i].old_text;
                          if (act != "patch") {
                              content = trim_ws(content);
                              old_text = trim_ws(old_text);
                          }
                          char pbuf[64];
                          std::snprintf(pbuf, sizeof pbuf, "Operation %zu (%s)", i + 1,
                                        act.empty() ? "unknown" : act.c_str());
                          std::string pos(pbuf);

                          if (act == "add") {
                              if (content.empty()) {
                                  err_out = batch_failure(target, pos + ": content is required.",
                                                          "missing_content",
                                                          std::vector<std::string>());
                                  return false;
                              }
                              if (!contains_entry(working, content))
                                  working.push_back(content);
                              continue;
                          }
                          if (act != "replace" && act != "remove" && act != "patch") {
                              err_out = batch_failure(
                                  target, pos + ": unknown action. Use add, patch, or remove.",
                                  "invalid_args", std::vector<std::string>());
                              return false;
                          }
                          if (trim_ws(old_text).empty()) {
                              err_out = batch_failure(target, pos + ": old_text is required.",
                                                      "missing_old_text",
                                                      std::vector<std::string>());
                              return false;
                          }
                          if (act == "replace" && content.empty()) {
                              err_out = batch_failure(
                                  target,
                                  pos + ": content is required \xE2\x80\x94 set this operation "
                                        "object's own 'content' to the COMPLETE new entry (or use "
                                        "action='remove' to delete).",
                                  "missing_content", std::vector<std::string>());
                              return false;
                          }
                          if (act == "patch" && trim_ws(content).empty()) {
                              err_out = batch_failure(
                                  target,
                                  pos + ": content is required \xE2\x80\x94 set this operation "
                                        "object's own 'content' to the new text for the old_text "
                                        "span. " +
                                      std::string(kPatchDropHint),
                                  "missing_content", std::vector<std::string>());
                              return false;
                          }

                          size_t idx = 0;
                          if (operations[i].has_matched_entry) {
                              if (!pinned_index(working, operations[i].matched_entry, idx)) {
                                  err_out = batch_failure(
                                      target,
                                      pos + ": " + stale_entry_msg(operations[i].matched_entry),
                                      "stale_entry", std::vector<std::string>());
                                  return false;
                              }
                          } else {
                              bool ambiguous = false;
                              if (!find_unique_match(working, old_text, idx, ambiguous)) {
                                  if (ambiguous) {
                                      err_out = batch_failure(
                                          target,
                                          pos + ": '" + old_text +
                                              "' matched multiple distinct entries -- be more "
                                              "specific.",
                                          "ambiguous", std::vector<std::string>());
                                      return false;
                                  }
                                  std::vector<std::string> closest =
                                      compute_closest_entries(working, old_text);
                                  std::string hint =
                                      (old_text.find("\xC2\xA7") != std::string::npos)
                                          ? " old_text must come from ONE entry ('\xC2\xA7' "
                                            "separates entries); use one op per entry."
                                          : "";
                                  std::string miss_msg =
                                      "No entry matched '" + old_text + "'." + hint +
                                      " Retry the " + act +
                                      " with old_text copied verbatim from the intended entry" +
                                      (closest.empty() ? "." : " (closest_entries below).");
                                  err_out = batch_failure(target, pos + ": " + miss_msg,
                                                          "no_match", closest);
                                  return false;
                              }
                          }

                          std::string prev = working[idx];
                          matched[i] = prev;
                          has_matched[i] = true;
                          if (act == "replace") {
                              working[idx] = content;
                          } else if (act == "remove") {
                              working.erase(working.begin() + (std::ptrdiff_t)idx);
                          } else {
                              std::string after, perr, pfc;
                              if (!patch_entry_text(prev, old_text, content, after, perr, pfc)) {
                                  err_out = batch_failure(target, pos + ": " + perr, pfc,
                                                          std::vector<std::string>());
                                  return false;
                              }
                              working[idx] = after;
                              produced.push_back(std::make_pair((int)(i + 1), after));
                          }
                      }

                      if (!entries.empty() && working.empty() &&
                          !(operations.size() == 1 && operations[0].action == "remove")) {
                          std::string label = storage.filename_for(target);
                          err_out = batch_failure(
                              target,
                              "Refusing to empty " + label +
                                  ": this batch would remove every entry from a previously "
                                  "non-empty store. Keep at least one entry \xE2\x80\x94 merge "
                                  "overlapping entries into a shorter one instead of removing the "
                                  "last one. To delete the final entry deliberately, remove it "
                                  "alone in a one-item batch.",
                              "would_empty", std::vector<std::string>());
                          return false;
                      }

                      bool all_remove = true;
                      for (size_t i = 0; i < operations.size(); ++i) {
                          if (operations[i].action != "remove") {
                              all_remove = false;
                              break;
                          }
                      }
                      bool grows = !(all_remove || (operations.size() == 1 && working == entries));
                      size_t new_total = utf8_codepoint_len(join_memory_entries(working));
                      if (grows && new_total > limit) {
                          if (operations.size() == 1 && operations[0].action == "add") {
                              err_out = add_overflow(target, trim_ws(operations[0].content), limit);
                              return false;
                          }
                          char nbuf[32];
                          std::snprintf(nbuf, sizeof nbuf, "%zu", operations.size());
                          err_out = batch_failure(
                              target,
                              std::string("Applying all ") + nbuf + " operations " +
                                  over_limit_msg(new_total, limit) +
                                  " more. Add removes or shortening patches of other stale "
                                  "entries to the same batch, then retry.",
                              "over_budget", std::vector<std::string>());
                          return false;
                      }

                      for (size_t i = 0; i < operations.size(); ++i) {
                          if (!has_matched[i])
                              continue;
                          int idx1 = (int)(i + 1);
                          const std::string safe_matched =
                              sanitize_memory_entry(matched[i], filename_for_target(target), target);
                          if (operations[i].action == "replace")
                              extra.replaced_entries.push_back(std::make_pair(idx1, safe_matched));
                          else if (operations[i].action == "remove")
                              extra.removed_entries.push_back(std::make_pair(idx1, safe_matched));
                          else if (operations[i].action == "patch")
                              extra.patched_entries.push_back(std::make_pair(idx1, safe_matched));
                      }
                      extra.patched_entries_after = produced;

                      new_entries.swap(working);
                      char obuf[32];
                      std::snprintf(obuf, sizeof obuf, "%zu", operations.size());
                      msg = std::string("Applied ") + obuf + " operation(s).";
                      return true;
                  });
}

} // namespace rasat
