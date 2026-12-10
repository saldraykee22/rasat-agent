// Rasat Agent — SOUL.md yukleyici ve sistem istemi derleyici uygulamasi (v0.0.4).
// Platformdan bagimsiz: <windows.h>/<winsock2.h> icermez, <fstream>/std::regex
// veya non-trivial fonksiyon-ici static kullanmaz.
#include "core/prompt_builder.h"

#include <cstdio>
#include <string>
#include <vector>

#include "core/text.h"
#include "core/yaml_min.h"
#include "platform/fs_win32.h"
#include "platform/winenv.h"

namespace rasat {
namespace {

// UTF-8 BOM soyma + CRLF/CR -> LF donusumu.
std::string normalize_newlines_and_bom(const std::string &raw) {
    size_t pos = 0;
    if (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF &&
        (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF) {
        pos = 3;
    }
    std::string out;
    out.reserve(raw.size() - pos);
    for (size_t i = pos; i < raw.size(); ++i) {
        char c = raw[i];
        if (c == '\r') {
            out.push_back('\n');
            if (i + 1 < raw.size() && raw[i + 1] == '\n')
                ++i;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

// R10-U01 / R11-U03: Gorunmez/bidi/TAG/varyasyon secici karakterlerini temizler:
// U+034F, U+061C, U+115F, U+1160, U+180E, U+200B-U+200F, U+2028-U+202E,
// U+2060-U+206F, U+3164, U+FE00-U+FE0F, U+FEFF (bastaki BOM normalize_newlines_and_bom'da
// zaten atilir), U+FFA0, U+FFF9-U+FFFB, U+E0000-U+E007F, U+E0100-U+E01EF, U+00AD.
// Kaldirilan kod noktasi sayisini doner; gecersiz UTF-8 baytlari korunur.
size_t strip_invisible_chars(std::string &s) {
    std::string out;
    out.reserve(s.size());
    size_t removed = 0;
    size_t i = 0;
    while (i < s.size()) {
        unsigned cp = 0;
        size_t len = utf8_decode(s, i, cp);
        if (len == 0) {
            out.push_back(s[i]);
            ++i;
            continue;
        }
        bool invisible = cp == 0x034F || cp == 0x061C || cp == 0x115F || cp == 0x1160 ||
                         cp == 0x180E || (cp >= 0x200B && cp <= 0x200F) ||
                         (cp >= 0x2028 && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x206F) ||
                         cp == 0x3164 || (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0xFEFF ||
                         cp == 0xFFA0 || (cp >= 0xFFF9 && cp <= 0xFFFB) ||
                         (cp >= 0xE0000 && cp <= 0xE007F) ||
                         (cp >= 0xE0100 && cp <= 0xE01EF) || cp == 0x00AD;
        if (invisible) {
            ++removed;
        } else {
            out.append(s, i, len);
        }
        i += len;
    }
    if (removed > 0)
        s.swap(out);
    return removed;
}

// Metin yalnizca bosluk ve HTML yorum bloklarindan (<!-- ... -->) mi olusuyor?
// Hermes default_soul.py'deki yorum-tabanli bos sablon davranisiyla uyumludur.
bool is_blank_or_comments_only(const std::string &s) {
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ++i;
            continue;
        }
        if (i + 4 <= n && s.compare(i, 4, "<!--") == 0) {
            size_t end = s.find("-->", i + 4);
            if (end == std::string::npos)
                return true; // kapanmamis yorum disinda icerik yok
            i = end + 3;
            continue;
        }
        return false;
    }
    return true;
}

// Bastan en fazla max_cps Unicode kod noktasi iceren bayt onek uzunlugunu dondurur.
size_t utf8_prefix_bytes_for_codepoints(const std::string &s, size_t max_cps) {
    size_t i = 0;
    size_t cps = 0;
    const size_t n = s.size();
    while (i < n && cps < max_cps) {
        unsigned cp = 0;
        size_t len = utf8_decode(s, i, cp);
        if (len == 0)
            len = 1;
        i += len;
        ++cps;
    }
    return i;
}

// Sondan en fazla max_cps Unicode kod noktasi iceren baslangic bayt indeksini dondurur.
size_t utf8_suffix_start_for_codepoints(const std::string &s, size_t max_cps) {
    if (max_cps == 0 || s.empty())
        return s.size();
    // Tek geciste tum kod noktasi baslangic ofsetlerini topla (cok baytli karakter bolunmez).
    std::vector<size_t> starts;
    starts.reserve(s.size() / 2 + 1);
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        starts.push_back(i);
        unsigned cp = 0;
        size_t len = utf8_decode(s, i, cp);
        if (len == 0)
            len = 1;
        i += len;
    }
    if (starts.size() <= max_cps)
        return 0;
    return starts[starts.size() - max_cps];
}

// Metnin zaten bir Markdown basligi (# ...) veya Hermes ═══ cercevesiyle baslayip
// baslamadigini denetler (cift baslik uretmemek icin).
bool has_own_heading(const std::string &s) {
    if (s.empty())
        return false;
    if (s[0] == '#')
        return true;
    // Hermes memory/user cercevesi: UTF-8 U+2550 ('═' = 0xE2 0x95 0x90)
    if (s.size() >= 9 && (unsigned char)s[0] == 0xE2 && (unsigned char)s[1] == 0x95 &&
        (unsigned char)s[2] == 0x90) {
        return true;
    }
    return false;
}

std::string format_section(const char *heading, const std::string &raw_body) {
    std::string body = trim(normalize_newlines_and_bom(raw_body));
    if (body.empty())
        return std::string();
    if (has_own_heading(body))
        return body;
    std::string out(heading);
    out += "\n";
    out += body;
    return out;
}

bool read_soul_file_capped(const std::string &path, size_t max_bytes,
                           std::string &data, std::string &err) {
    data.clear();
    err.clear();
#if defined(_WIN32)
    // v0.0.5: reparse denetimi (home_path_free_of_reparse) ile okuma arasindaki
    // TOCTOU penceresi daraltilir: SOUL.md tek handle uzerinden dogrulanip okunur,
    // arada reparse noktasina/sert baga cevrilse bile icerik yuklenmez.
    const std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty()) {
        err = "SOUL.md acilamadi";
        return false;
    }
    std::string rerr;
    bool too_large = false;
    if (!fs_read_file_checked(wpath, max_bytes, data, rerr, &too_large)) {
        if (too_large)
            err = "SOUL.md dosya boyutu sinirini asiyor (> 1 MiB)";
        else
            err = "SOUL.md okunamadi: " + rerr;
        return false;
    }
    return true;
#else
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (f == 0) {
        err = "SOUL.md acilamadi";
        return false;
    }
    char buf[4096];
    for (;;) {
        size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n > 0) {
            if (data.size() + n > max_bytes) {
                std::fclose(f);
                data.clear();
                err = "SOUL.md dosya boyutu sinirini asiyor (> 1 MiB)";
                return false;
            }
            data.append(buf, n);
        }
        if (n < sizeof buf) {
            if (std::ferror(f)) {
                std::fclose(f);
                data.clear();
                err = "SOUL.md okunurken G/C hatasi olustu";
                return false;
            }
            break;
        }
    }
    std::fclose(f);
    return true;
#endif
}

std::string join_home_soul(const std::string &home_dir) {
    if (home_dir.empty())
        return std::string();
    char last = home_dir[home_dir.size() - 1];
    if (last == '\\' || last == '/')
        return home_dir + "SOUL.md";
    return home_dir + "\\SOUL.md";
}

} // namespace

size_t utf8_codepoint_count(const std::string &s) {
    size_t i = 0;
    size_t count = 0;
    const size_t n = s.size();
    while (i < n) {
        unsigned cp = 0;
        size_t len = utf8_decode(s, i, cp);
        if (len == 0)
            len = 1;
        i += len;
        ++count;
    }
    return count;
}

std::string default_rasat_identity() {
    return std::string(
        "You are Rasat, a native AI agent running on Windows (Windows XP SP3 and 2000 included). "
        "Be direct, concise, and factual. Answer in the user's language.");
}

std::string default_tool_guidance() {
    return std::string(
        "Commands run through cmd.exe (the classic Windows shell), not bash. "
        "Use the provided tools whenever they help; you may request several in one turn. "
        "Read a file with read_file before you overwrite it. "
        "Explain a destructive action before you run it.");
}

SoulLoadResult prepare_soul_content(const std::string &raw_bytes, size_t max_chars) {
    SoulLoadResult res;
    if (raw_bytes.find('\0') != std::string::npos) {
        res.notes.push_back("SOUL.md ikili/NUL bayti iceriyor; yuklenmedi");
        return res;
    }

    std::string norm = normalize_newlines_and_bom(raw_bytes);
    // R10-U01: gorunmez/bidi/TAG karakterleri sistem istemine sizmadan temizlenir.
    size_t invisible_removed = strip_invisible_chars(norm);
    if (invisible_removed > 0) {
        char msg[96];
        std::snprintf(msg, sizeof msg, "SOUL.md: %u gorunmez karakter temizlendi",
                      (unsigned)invisible_removed);
        res.notes.push_back(msg);
    }
    norm = trim(norm);
    if (norm.empty() || is_blank_or_comments_only(norm)) {
        return res; // bos veya yalniz yorum -> varsayilan kimlige dusulur
    }

    const size_t limit = (max_chars > 0) ? max_chars : kDefaultSoulMaxChars;
    const size_t total_cps = utf8_codepoint_count(norm);

    if (total_cps <= limit) {
        res.loaded = true;
        res.content = norm;
        return res;
    }

    // Hermes _truncate_content kurali: %70 bas + kirpma belirteci + %20 son.
    // Sonuc kod noktasi sayisinin <= limit olmasi her limit degeri icin garanti edilir.
    res.truncated = true;
    res.loaded = true;
    res.notes.push_back("SOUL.md boyut sinirini asti; bas/son korunarak ortadan kirpildi");

    const std::string marker = "\n\n[...SOUL.md truncated]\n\n";
    const size_t marker_cps = utf8_codepoint_count(marker);

    if (limit <= marker_cps + 4) {
        size_t cut = utf8_prefix_bytes_for_codepoints(norm, limit);
        res.content = norm.substr(0, cut);
        return res;
    }

    const size_t avail = limit - marker_cps;
    size_t head_cps = (limit * 70) / 100;
    size_t tail_cps = (limit * 20) / 100;
    if (head_cps + tail_cps > avail) {
        head_cps = (avail * 7) / 9;
        tail_cps = avail - head_cps;
    }

    size_t head_bytes = utf8_prefix_bytes_for_codepoints(norm, head_cps);
    size_t tail_start = utf8_suffix_start_for_codepoints(norm, tail_cps);
    if (tail_start < head_bytes)
        tail_start = head_bytes;

    res.content = norm.substr(0, head_bytes) + marker + norm.substr(tail_start);
    return res;
}

SoulLoadResult load_soul_md(const std::string &rasat_home, size_t max_chars) {
    SoulLoadResult res;
    std::string home_reason;
    if (!is_trusted_home_dir(rasat_home, home_reason)) {
        res.notes.push_back(home_reason);
        return res;
    }

    const std::string soul_path = join_home_soul(rasat_home);

    // R11-O04: RASAT_HOME ile SOUL.md arasindaki herhangi bir bilesen (RASAT_HOME
    // dahil) junction/symlink ise dosya okunmaz (fail-closed); sistem istemine
    // disaridan kimlik metni sizamaz.
    {
        std::string reparse_reason;
        if (!home_path_free_of_reparse(rasat_home, soul_path, reparse_reason)) {
            res.notes.push_back("SOUL.md: " + reparse_reason);
            return res;
        }
    }

    if (!path_exists(soul_path))
        return res;

    res.found = true;
    std::string raw;
    std::string err;
    if (!read_soul_file_capped(soul_path, kMaxSoulFileBytes, raw, err)) {
        res.notes.push_back(err);
        return res;
    }

    SoulLoadResult parsed = prepare_soul_content(raw, max_chars);
    parsed.found = true;
    return parsed;
}

std::string build_system_prompt(const PromptParts &parts) {
    std::vector<std::string> blocks;

    // 1. Stable tier: kimlik (SOUL varsa o, yoksa varsayilan Rasat kimligi).
    std::string soul_clean = trim(normalize_newlines_and_bom(parts.soul));
    if (soul_clean.empty() || is_blank_or_comments_only(soul_clean)) {
        blocks.push_back(default_rasat_identity());
    } else {
        blocks.push_back(soul_clean);
    }

    // 2. Stable tier: arac kullanim notu (bos ise baslik basilmaz).
    std::string tool_block = format_section("## Tool Guidance", parts.tool_guidance);
    if (!tool_block.empty())
        blocks.push_back(tool_block);

    // 3. Context tier: Windows / cwd calisma ortami (ikisi de bossa baslik basilmaz).
    std::string win_clean = trim(normalize_newlines_and_bom(parts.windows_info));
    std::string cwd_clean = trim(normalize_newlines_and_bom(parts.cwd));
    if (!win_clean.empty() || !cwd_clean.empty()) {
        std::string env_block = "## Runtime Environment";
        if (!win_clean.empty()) {
            env_block += "\n- OS: ";
            env_block += win_clean;
        }
        if (!cwd_clean.empty()) {
            env_block += "\n- Working directory: ";
            env_block += cwd_clean;
        }
        blocks.push_back(env_block);
    }

    // 4. Volatile tier: beceri dizini (Hermes sirasi: skills -> memory -> user).
    std::string skills_block = format_section("## Skills", parts.skills_index);
    if (!skills_block.empty())
        blocks.push_back(skills_block);

    // 5. Volatile tier: hafiza snapshot'i (MEMORY).
    std::string mem_block = format_section("## Memory", parts.memory_text);
    if (!mem_block.empty())
        blocks.push_back(mem_block);

    // 6. Volatile tier: kullanici profili snapshot'i (USER).
    std::string user_block = format_section("## User Profile", parts.user_profile_text);
    if (!user_block.empty())
        blocks.push_back(user_block);

    // Parcalari Hermes _join_tier biciminde "\n\n" ile birlestir.
    std::string prompt;
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (i > 0)
            prompt += "\n\n";
        prompt += blocks[i];
    }

    const size_t max_total =
        (parts.max_total_chars > 0) ? parts.max_total_chars : kDefaultMaxSystemPromptChars;
    const size_t total_cps = utf8_codepoint_count(prompt);
    if (total_cps > max_total) {
        const std::string suffix = "\n\n[...system prompt truncated]";
        const size_t suffix_cps = utf8_codepoint_count(suffix);
        if (max_total <= suffix_cps) {
            size_t cut = utf8_prefix_bytes_for_codepoints(prompt, max_total);
            prompt.erase(cut);
        } else {
            size_t keep_cps = max_total - suffix_cps;
            size_t cut = utf8_prefix_bytes_for_codepoints(prompt, keep_cps);
            prompt = prompt.substr(0, cut) + suffix;
        }
    }

    return prompt;
}

} // namespace rasat
