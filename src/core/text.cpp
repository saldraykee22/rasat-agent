#include "text.h"

#include <cstdio>

#if defined(_WIN32)
#include <wchar.h>

#include "../platform/winenv.h" // fopen_utf8: UTF-16 + \\?\ uzun yol (ANSI yedegi yok)
#endif

namespace rasat {

std::string trim(const std::string &s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n'))
        ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n'))
        --e;
    return s.substr(b, e - b);
}

std::string chomp(const std::string &s) {
    size_t e = s.size();
    while (e > 0 && (s[e - 1] == '\r' || s[e - 1] == '\n'))
        --e;
    return s.substr(0, e);
}

std::string lower_ascii(const std::string &s) {
    std::string out = s;
    for (size_t i = 0; i < out.size(); ++i) {
        unsigned char c = (unsigned char)out[i];
        if (c >= 'A' && c <= 'Z')
            out[i] = (char)(c - 'A' + 'a');
    }
    return out;
}

namespace {

// Bir UTF-8 bas baytinin bekledigi toplam bayt sayisi; gecersiz bas baytinda 1
// (tek bayt olarak "tamam" sayilir) ya da 0 (yarim dizi olabilir) ayrimi
// cagiranda yapilir.
size_t utf8_expected(unsigned char c) {
    if (c < 0x80)
        return 1;
    if (c >= 0xC2 && c <= 0xDF)
        return 2;
    if (c >= 0xE0 && c <= 0xEF)
        return 3;
    if (c >= 0xF0 && c <= 0xF4)
        return 4;
    return 0;
}

bool is_string_seq_c1(unsigned cp) {
    return cp == 0x90 || cp == 0x9D || cp == 0x9E || cp == 0x9F;
}

// R10-K02 + R11-U01: onay/uyari ekraninda silinmemesi gereken gizleyici kod
// noktalari. Silinmez, gorunur "\uNNNN" kacisina cevrilir.
bool is_invisible_for_display(unsigned cp) {
    return cp == 0x00AD || cp == 0x034F || cp == 0x061C || cp == 0x115F || cp == 0x1160 ||
           cp == 0x180E || (cp >= 0x200B && cp <= 0x200F) || cp == 0x2028 || cp == 0x2029 ||
           (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x206F) || cp == 0x3164 ||
           (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0xFEFF || cp == 0xFFA0 ||
           (cp >= 0xFFF9 && cp <= 0xFFFB) || (cp >= 0xE0000 && cp <= 0xE007F) ||
           (cp >= 0xE0100 && cp <= 0xE01EF);
}

const char kHexDigits[] = "0123456789ABCDEF";

void append_hex_byte(std::string &out, unsigned char c) {
    out += "\\x";
    out.push_back(kHexDigits[(c >> 4) & 0xF]);
    out.push_back(kHexDigits[c & 0xF]);
}

void append_u_escape(std::string &out, unsigned cp) {
    const int digits = cp > 0xFFFF ? 5 : 4;
    char buf[8];
    buf[0] = '\\';
    buf[1] = 'u';
    for (int k = digits - 1; k >= 0; --k) {
        buf[2 + k] = kHexDigits[cp & 0xF];
        cp >>= 4;
    }
    out.append(buf, static_cast<size_t>(2 + digits));
}

// R7-K3a: yon (bidi) isaretleri ve satir/paragraf ayiricilari; onay panelinde
// komutu ters gosterebilir ya da satiri boler. Akis sanitizer'i siler.
bool is_bidi_or_format(unsigned cp) {
    return cp == 0x061C || (cp >= 0x200E && cp <= 0x200F) || (cp >= 0x202A && cp <= 0x202E) ||
           (cp >= 0x2066 && cp <= 0x2069) || (cp >= 0x2028 && cp <= 0x2029);
}

// buf[i] eksiksiz/gecerli bir UTF-8 dizisinin basi olabilir mi?
// Yeterli bayt yoksa ve mevcut devam baytlari gecerli (10xxxxxx) ise true doner.
bool utf8_incomplete_prefix(const std::string &buf, size_t i, size_t need) {
    if (i + need <= buf.size())
        return false;
    for (size_t k = i + 1; k < buf.size(); ++k) {
        if (((unsigned char)buf[k] & 0xC0) != 0x80)
            return false;
    }
    return true;
}

} // namespace

size_t utf8_decode(const std::string &s, size_t i, unsigned &cp) {
    cp = 0;
    if (i >= s.size())
        return 0;
    unsigned char c = (unsigned char)s[i];
    if (c < 0x80) {
        cp = c;
        return 1;
    }
    size_t need = 0;
    unsigned v = 0;
    unsigned min_cp = 0;
    if (c >= 0xC2 && c <= 0xDF) {
        need = 2;
        v = c & 0x1F;
        min_cp = 0x80;
    } else if (c >= 0xE0 && c <= 0xEF) {
        need = 3;
        v = c & 0x0F;
        min_cp = 0x800;
    } else if (c >= 0xF0 && c <= 0xF4) {
        need = 4;
        v = c & 0x07;
        min_cp = 0x10000;
    } else {
        return 0;
    }
    if (i + need > s.size())
        return 0;
    for (size_t k = 1; k < need; ++k) {
        unsigned char cc = (unsigned char)s[i + k];
        if ((cc & 0xC0) != 0x80)
            return 0;
        v = (v << 6) | (cc & 0x3F);
    }
    if (v < min_cp || v > 0x10FFFF)
        return 0;
    if (v >= 0xD800 && v <= 0xDFFF)
        return 0;
    cp = v;
    return need;
}

size_t utf8_complete_len(const std::string &s) {
    size_t i = 0;
    size_t last = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        size_t need = utf8_expected(c);
        if (need == 0) {
            // Gecersiz bas bayt: tek bayt ilerle (kayipsiz akis).
            ++i;
            last = i;
            continue;
        }
        if (i + need > s.size()) {
            // R7-U4: devam baytlari bozuksa dizi asla tamamlanmaz; bekletmeden ilerle.
            if (!utf8_incomplete_prefix(s, i, need))
                ++i;
            else
                break; // Gercek yarim dizi: sonraki parcayi bekle.
            last = i;
            continue;
        }
        unsigned cp = 0;
        size_t len = utf8_decode(s, i, cp);
        if (len == 0) {
            // Bozuk dizi: tek bayt ilerle.
            ++i;
            last = i;
            continue;
        }
        i += len;
        last = i;
    }
    return last;
}

std::string utf8_truncate(const std::string &s, size_t max_bytes) {
    if (s.size() <= max_bytes)
        return s;
    size_t cut = max_bytes;
    // Kesim noktasi bir devam baytina denk geldiyse dizi basina kadar geri cek.
    while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80)
        --cut;
    return s.substr(0, cut);
}

std::wstring utf8_to_utf16(const std::string &s) {
    std::wstring w;
    w.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned cp = 0;
        size_t n = utf8_decode(s, i, cp);
        if (n == 0) {
            w.push_back(L'?');
            ++i;
            continue;
        }
        if (cp < 0x10000) {
            w.push_back((wchar_t)cp);
        } else {
            unsigned v = cp - 0x10000;
            w.push_back((wchar_t)(0xD800 + (v >> 10)));
            w.push_back((wchar_t)(0xDC00 + (v & 0x3FF)));
        }
        i += n;
    }
    return w;
}

size_t utf16_chunk_len(const std::wstring &w, size_t off, size_t max_len) {
    if (off >= w.size() || max_len == 0)
        return 0;
    size_t remain = w.size() - off;
    size_t take = (remain < max_len) ? remain : max_len;
    // Parca sonu yuksek vekil ise cifti bolmemek icin bir eksilt.
    while (take > 1 && take < remain && w[off + take - 1] >= 0xD800 &&
           w[off + take - 1] <= 0xDBFF)
        --take;
    return take;
}

size_t utf16_safe_cut(const std::wstring &w, size_t cut) {
    if (cut == 0)
        return 0;
    if (cut >= w.size())
        return w.size();
    // Dusuk vekil (kesimden sonra yetim kalacak ikinci yari) veya \r\n'nin \n'si.
    if (w[cut] >= 0xDC00 && w[cut] <= 0xDFFF)
        return cut + 1;
    if (w[cut] == L'\n' && w[cut - 1] == L'\r')
        return cut + 1;
    return cut;
}

std::string Utf8StreamBuffer::feed(const std::string &chunk) {
    if (!chunk.empty())
        pending_ += chunk;
    size_t n = utf8_complete_len(pending_);
    if (n == 0)
        return std::string();
    std::string ready = pending_.substr(0, n);
    pending_.erase(0, n);
    return ready;
}

std::string Utf8StreamBuffer::flush() {
    std::string rest;
    rest.swap(pending_);
    return rest;
}

StreamSanitizer::StreamSanitizer() : state_(kNormal), str_len_(0) {}

// kStr'de tek birim: BEL/ESC \/ ham ya da UTF-8 ST sonlandirir; cok baytli
// UTF-8 karakteri bolunmeden atlanir. Parca sinirinda yarim birim icin 0 doner.
size_t StreamSanitizer::str_unit(const std::string &buf, size_t i, bool eof) {
    const size_t n = buf.size();
    unsigned char c = (unsigned char)buf[i];
    if (c == 0x07) { // BEL
        state_ = kNormal;
        return 1;
    }
    if (c == 0x1B) { // ESC: yalniz ESC \ sonlandirir
        if (i + 1 >= n)
            return eof ? 1 : 0;
        if (buf[i + 1] == '\\') {
            state_ = kNormal;
            return 2;
        }
        return 1;
    }
    // R6-O2: gecerli cok baytli UTF-8 karakteri (C3 9C 'Ü', E2 80 9C '“')
    // butun olarak atlanir; yalniz ham 0x9C veya UTF-8 C2 9C (U+009C) ST sayilir.
    size_t need = utf8_expected(c);
    if (need > 1) {
        if (i + need > n) {
            if (!eof && utf8_incomplete_prefix(buf, i, need))
                return 0;
            return 1;
        }
        unsigned cp = 0;
        size_t ulen = utf8_decode(buf, i, cp);
        if (ulen > 1) {
            if (cp == 0x9C)
                state_ = kNormal;
            return ulen;
        }
        return 1;
    }
    if (c == 0x9C) { // ham 8-bit ST
        state_ = kNormal;
        return 1;
    }
    return 1;
}

size_t StreamSanitizer::process(const std::string &buf, bool eof, std::string &out) {
    size_t i = 0;
    const size_t n = buf.size();
    while (i < n) {
        if (state_ == kStr && str_len_ >= kMaxStrSeqBytes) {
            // R7-O6: sonlanmamis dizi tavana ulasti; kalan metin gorunur olsun.
            state_ = kNormal;
            str_len_ = 0;
        }
        if (state_ == kCsi) {
            unsigned char c = (unsigned char)buf[i];
            if (c >= 0x20 && c <= 0x3F) {
                ++i;
                continue;
            }
            if (c >= 0x40 && c <= 0x7E)
                ++i;
            state_ = kNormal;
            continue;
        }
        if (state_ == kStr) {
            const size_t used = str_unit(buf, i, eof);
            if (used == 0)
                break; // parca sinirinda yarim birim: sonraki parcayi bekle
            i += used;
            str_len_ += used;
            continue;
        }
        // state_ == kNormal
        unsigned char c = (unsigned char)buf[i];
        if (c == 0x1B) { // ESC
            if (i + 1 >= n) {
                if (!eof)
                    break;
                ++i;
                continue;
            }
            char next = buf[i + 1];
            if (next == '[') { // CSI
                state_ = kCsi;
                i += 2;
                continue;
            }
            if (next == ']' || next == 'P' || next == '^' || next == '_') { // OSC/DCS/PM/APC
                state_ = kStr;
                str_len_ = 0;
                i += 2;
                continue;
            }
            ++i; // tek basina ESC (ve bilinmeyen dizisi) silinir
            continue;
        }
        if (c == '\n' || c == '\t') {
            out.push_back((char)c);
            ++i;
            continue;
        }
        if (c < 0x20 || c == 0x7F) {
            ++i;
            continue;
        }
        if (c == 0x9B) { // ham 8-bit CSI
            state_ = kCsi;
            ++i;
            continue;
        }
        if (is_string_seq_c1(c)) { // R6-U2: ham 8-bit DCS/OSC/PM/APC
            state_ = kStr;
            str_len_ = 0;
            ++i;
            continue;
        }
        if (c >= 0x80 && c <= 0x9F) { // diger ham 8-bit C1 baytlari
            ++i;
            continue;
        }
        size_t need = utf8_expected(c);
        if (need > 1 && i + need > n) {
            if (!eof && utf8_incomplete_prefix(buf, i, need))
                break;
        }
        unsigned cp = 0;
        size_t ulen = utf8_decode(buf, i, cp);
        if (ulen == 0) {
            out.push_back((char)c);
            ++i;
            continue;
        }
        if (cp == 0x9B) { // UTF-8 C1 CSI
            state_ = kCsi;
            i += ulen;
            continue;
        }
        if (is_string_seq_c1(cp)) { // R6-U2: UTF-8 C1 DCS/OSC/PM/APC
            state_ = kStr;
            str_len_ = 0;
            i += ulen;
            continue;
        }
        if (cp >= 0x80 && cp <= 0x9F) { // UTF-8 ile kodlanmis diger C1
            i += ulen;
            continue;
        }
        if (is_bidi_or_format(cp)) { // R7-K3a: yon isaretleri akistan silinir
            i += ulen;
            continue;
        }
        out.append(buf, i, ulen);
        i += ulen;
    }
    return i;
}

std::string StreamSanitizer::feed(const std::string &chunk) {
    std::string out;
    if (chunk.empty())
        return out;
    out.reserve(chunk.size() + pending_.size());
    if (pending_.empty()) {
        size_t used = process(chunk, false, out);
        if (used < chunk.size()) {
            size_t rem = chunk.size() - used;
            if (rem <= kMaxPendingBytes)
                pending_.assign(chunk, used, rem);
        }
        return out;
    }
    if (pending_.size() > kMaxPendingBytes)
        pending_.clear();
    pending_ += chunk;
    size_t used = process(pending_, false, out);
    if (used >= pending_.size()) {
        pending_.clear();
    } else {
        pending_.erase(0, used);
        if (pending_.size() > kMaxPendingBytes)
            pending_.clear();
    }
    return out;
}

std::string StreamSanitizer::flush() {
    std::string out;
    if (!pending_.empty()) {
        std::string tail;
        tail.swap(pending_);
        process(tail, true, out);
    }
    state_ = kNormal;
    str_len_ = 0;
    return out;
}

void StreamSanitizer::clear() {
    state_ = kNormal;
    str_len_ = 0;
    pending_.clear();
}

std::string sanitize_output(const std::string &s) {
    StreamSanitizer san;
    std::string out = san.feed(s);
    out += san.flush();
    return out;
}

std::string collapse_display_backslashes(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '\\' && i > 1 && s[i - 1] == '\\')
            continue; // ikinci ve sonraki ardisik ters bolu gosterilmez
        out.push_back(c);
    }
    return out;
}

std::string escape_for_display(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            if (c == '\n') {
                out.push_back('\n');
            } else if (c == '\t') {
                out += "\\t";
            } else if (c < 0x20 || c == 0x7F) {
                append_hex_byte(out, c);
            } else {
                out.push_back((char)c);
            }
            ++i;
            continue;
        }
        unsigned cp = 0;
        size_t n = utf8_decode(s, i, cp);
        if (n == 0) { // gecersiz UTF-8 bayti: kayipsiz ilerle
            append_hex_byte(out, c);
            ++i;
            continue;
        }
        if (cp <= 0x9F || is_invisible_for_display(cp)) {
            // Gecerli UTF-8 ile kodlanmis C1 (C2 80..C2 9F) ve gizleyiciler.
            append_u_escape(out, cp);
        } else {
            out.append(s, i, n);
        }
        i += n;
    }
    return out;
}

std::string escape_for_approval(const std::string &s) {
    // Onay metni tek mantiksal satirdir: escape_for_display'in biraktigi ham '\n'
    // gorunur "\n" kacisina cevrilir. Boylece ozet icine konan yeni satirlar
    // ("ok\n[ok]\nKullanici: ...") CLI/GUI transcript'inde sahte satir acmaz.
    const std::string esc = escape_for_display(s);
    std::string out;
    out.reserve(esc.size());
    for (size_t i = 0; i < esc.size(); ++i) {
        if (esc[i] == '\n') {
            out += "\\n";
        } else {
            out.push_back(esc[i]);
        }
    }
    return out;
}

std::string wrap_display_lines(const std::string &s, size_t width) {
    if (s.empty() || width == 0)
        return s;
    std::string out;
    out.reserve(s.size() + s.size() / width + 1);
    size_t i = 0;
    while (i < s.size()) {
        size_t line_end = s.find('\n', i);
        if (line_end == std::string::npos)
            line_end = s.size();
        size_t pos = i;
        while (pos < line_end) {
            size_t remain = line_end - pos;
            if (remain <= width) {
                out.append(s, pos, remain);
                pos = line_end;
                break;
            }
            size_t cut = pos + width;
            while (cut > pos && ((unsigned char)s[cut] & 0xC0) == 0x80)
                --cut;
            if (cut == pos) {
                // width tek karakterden kucuk: karakteri bolmemek icin bir tane al.
                unsigned cp = 0;
                size_t n = utf8_decode(s, pos, cp);
                cut = pos + (n == 0 ? 1 : n);
            }
            size_t sp = s.rfind(' ', cut - 1);
            if (sp != std::string::npos && sp >= pos && sp + 1 > pos)
                cut = sp + 1;
            out.append(s, pos, cut - pos);
            pos = cut;
            if (pos < line_end)
                out.push_back('\n');
        }
        if (line_end < s.size()) {
            out.push_back('\n');
            i = line_end + 1;
        } else {
            i = line_end;
        }
    }
    return out;
}

std::string display_preview(const std::string &s, size_t max_bytes) {
    std::string line;
    line.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        line.push_back((c == '\n' || c == '\r') ? ' ' : c);
    }
    if (line.size() <= max_bytes)
        return line;
    size_t cut = max_bytes;
    while (cut > 0 && ((unsigned char)line[cut] & 0xC0) == 0x80)
        --cut;
    const size_t omitted = line.size() - cut;
    return line.substr(0, cut) + " (+" + std::to_string(omitted) + " bayt daha)";
}


bool starts_with(const std::string &s, const char *prefix) {
    size_t n = 0;
    while (prefix[n] != '\0')
        ++n;
    if (s.size() < n)
        return false;
    for (size_t i = 0; i < n; ++i)
        if (s[i] != prefix[i])
            return false;
    return true;
}

bool iequals(const std::string &a, const char *b) {
    size_t n = 0;
    while (b[n] != '\0')
        ++n;
    if (a.size() != n)
        return false;
    return lower_ascii(a) == lower_ascii(std::string(b, n));
}

void secure_clear(std::string &s) {
    // volatile yazim: derleyici (-Os) olu yazimi kaldirmasin diye.
    volatile char *p = s.empty() ? 0 : &s[0];
    for (size_t i = 0; i < s.size(); ++i)
        p[i] = '\0';
    s.clear();
}

bool read_file(const std::string &path, std::string &data, std::string &err) {
    data.clear();
#if defined(_WIN32)
    // UTF-8 -> UTF-16 (+ > MAX_PATH icin \\?\); cevrilemezse NULL: ANSI'ye
    // sessiz dusus yok (fail-closed, winenv.h kontrati).
    std::FILE *f = fopen_utf8(path, "rb");
#else
    std::FILE *f = std::fopen(path.c_str(), "rb");
#endif
    if (f == 0) {
        err = "acilamadi: " + path;
        return false;
    }
    char buf[8192];
    for (;;) {
        size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n > 0)
            data.append(buf, n);
        if (n < sizeof buf) {
            if (std::ferror(f)) {
                std::fclose(f);
                data.clear();
                err = "okunamadi: " + path;
                return false;
            }
            break;
        }
    }
    std::fclose(f);
    return true;
}

} // namespace rasat
