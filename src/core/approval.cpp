// Rasat Agent — komut onay kapısı (fail-closed) uygulaması.
//
// Model (proje kararı, düzeltme B):
//  1. Normal mod fail-closed: Allow için cmd.exe kurallarına göre ayrıştırma başarılı,
//     her segmentin komut sözcüğü güvenli listede, dosyaya yönlendirme ve değişken
//     genişletmesi yok. Aksi Ask.
//  2. Katman A (Block) her modda: bilinen yıkıcı komutlar ve LOLBin biçimleri.
//     Best-effort: ayrıştırıcı tırnak durumunu dikkate alır, ayrıca "agresif" ikinci
//     geçiş (tırnakları yok sayarak böler) yalnız Block tespiti için koşar. En kötü
//     karar kazanır.
//  3. YOLO: Ask -> Allow, Block -> Block, ayrıştırma hatası -> Ask (YOLO'da da Ask;
//     çağıran apply_mode(const ApprovalResult&, ...) kullanmalı).
//
// Sınırlar: std::regex yok, <windows.h> yok, istisna fırlatılmaz (iç hata -> Block).
#include "core/approval.h"

#include "core/i18n.h"

#include <cstddef>
#include <vector>

namespace rasat {
namespace {

typedef std::string Str;

inline char lower_ascii(char c) {
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
    return c;
}

inline bool is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

inline bool is_digit(char c) { return c >= '0' && c <= '9'; }

inline bool starts_with(const Str& s, const char* p) {
    const std::size_t n = std::char_traits<char>::length(p);
    return s.size() >= n && s.compare(0, n, p) == 0;
}

inline bool contains(const Str& s, const char* p) {
    return s.find(p) != Str::npos;
}

bool all_alpha(const Str& s) {
    if (s.empty()) return false;
    for (std::size_t i = 0; i < s.size(); ++i)
        if (!is_alpha(s[i])) return false;
    return true;
}

bool all_digits(const Str& s) {
    if (s.empty()) return false;
    for (std::size_t i = 0; i < s.size(); ++i)
        if (!is_digit(s[i])) return false;
    return true;
}

Str trim_copy(const Str& s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n'))
        --e;
    return s.substr(b, e - b);
}

// cmd.exe sözcük ayıracı: boşluk, , = ( )
inline bool is_token_delim(char c) {
    return c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == ',' || c == '=' ||
           c == '(' || c == ')';
}

struct Tok {
    Str text;               // küçük harfe indirilmiş, tırnaklar çıkarılmış
    bool quoted = false;    // sözcük tırnak içerdi
    bool redirect = false;  // > >> < ve &N yönlendirme işleci
    bool file_write = false;  // dosyaya yazan yönlendirme
};

struct Seg {
    std::vector<Tok> toks;
    bool file_write = false;          // segmentte dosyaya yazma yönlendirmesi var
    bool escaped_meta = false;        // ^ kaçışı kullanıldı (fail-closed: Ask)
    bool has_percent = false;         // % genişletme
    bool has_bang = false;            // tırnak dışı ! (gecikmeli genişletme)
    bool has_bang_any = false;        // tırnak içi veya dışı ! (launcher bağlamında A21)
    bool has_semi = false;            // ; ile bitişik/bölünmüş segment (NU-03)
    bool has_nonspace_delim = false;  // tırnak dışı , = ( ) ayracı (NU-03)
    bool piped_into = false;          // bu segment bir | hedefi
};

struct Parsed {
    bool ok = true;
    Str error;
    std::vector<Seg> segs;
};

// cmd.exe tırnak/^ kurallarına göre ayrıştırır. Hata: kapanmamış tırnak, sondaki ^.
Parsed parse_quoted(const Str& raw) {
    Parsed p;
    Seg cur;
    Tok tok;
    bool has_tok = false;
    bool inq = false;
    bool next_piped = false;
    bool next_after_semi = false;

    // lambda'lar C++11; yasak C++17 özellikleri kullanılmıyor.
    auto flush_tok = [&]() {
        if (has_tok) {
            cur.toks.push_back(tok);
            tok = Tok();
            has_tok = false;
        }
    };
    auto end_seg = [&](bool pipe_next, bool semi_next) {
        flush_tok();
        cur.piped_into = next_piped;
        if (next_after_semi) cur.has_semi = true;
        next_piped = pipe_next;
        next_after_semi = semi_next;
        p.segs.push_back(cur);
        cur = Seg();
    };

    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];

        if (c == '"') {
            if (!inq) {
                inq = true;
                has_tok = true;
                tok.quoted = true;
                continue;
            }
            // R7-K01: cmd.exe tırnak içindeki "" çiftini literal " yapmaz; ilk " kapatır,
            // ikincisi yeniden açar ve parçalar birleşir ("cm""d" -> cmd). Burada da öyle.
            inq = false;
            continue;
        }

        if (inq) {
            tok.text.push_back(lower_ascii(c));
            has_tok = true;
            if (c == '%') cur.has_percent = true;  // % tırnak içinde de genişler
            if (c == '!') cur.has_bang_any = true;
            continue;
        }

        if (c == '^') {
            if (i + 1 >= raw.size()) {
                p.ok = false;
                p.error = "sondaki ^ kacisi";
                break;
            }
            const char n = raw[i + 1];
            if (n == '\n' || n == '\r') {  // satır devamı: fail-closed olarak bölünür
                cur.escaped_meta = true;
                end_seg(false, false);
                while (i + 1 < raw.size() && (raw[i + 1] == '\n' || raw[i + 1] == '\r')) ++i;
                continue;
            }
            cur.escaped_meta = true;
            tok.text.push_back(lower_ascii(n));
            has_tok = true;
            ++i;
            continue;
        }

        if (c == '\n' || c == '\r') {
            end_seg(false, false);
            while (i + 1 < raw.size() && (raw[i + 1] == '\n' || raw[i + 1] == '\r')) ++i;
            continue;
        }

        if (c == '&' || c == '|') {
            end_seg(c == '|', false);
            if (i + 1 < raw.size() && raw[i + 1] == c) ++i;  // && veya ||
            continue;
        }

        if (c == ';') {  // cmd'de segment ayracı değil ama fail-closed böleriz (NU-03)
            cur.has_semi = true;
            end_seg(false, true);
            continue;
        }

        if (c == '>' || c == '<') {
            if (has_tok) {
                if (!tok.quoted && all_digits(tok.text)) {  // 2> gibi fd numarası
                    tok = Tok();
                    has_tok = false;
                } else {
                    flush_tok();
                }
            }
            Tok rt;
            rt.redirect = true;
            rt.text = Str(1, c);
            std::size_t op_end = i;  // son tüketilen karakter
            if (c == '>' && i + 1 < raw.size() && raw[i + 1] == '>') {
                rt.text = ">>";
                op_end = i + 1;
            }
            std::size_t j = op_end + 1;
            while (j < raw.size() && (raw[j] == ' ' || raw[j] == '\t')) ++j;
            if (j < raw.size() && raw[j] == '&') {  // >&1 / 2>&1: fd kopyası, dosya yazımı değil
                rt.text += '&';
                ++j;
                while (j < raw.size() && is_digit(raw[j])) {
                    rt.text += raw[j];
                    ++j;
                }
                cur.toks.push_back(rt);
                i = j - 1;
                continue;
            }
            if (c == '>') {
                rt.file_write = true;
                cur.file_write = true;
            }
            cur.toks.push_back(rt);
            i = op_end;
            continue;
        }

        if (is_token_delim(c)) {
            if (c == ',' || c == '=' || c == '(' || c == ')') cur.has_nonspace_delim = true;
            flush_tok();
            continue;
        }

        tok.text.push_back(lower_ascii(c));
        has_tok = true;
        if (c == '%') cur.has_percent = true;
        if (c == '!') {
            cur.has_bang = true;
            cur.has_bang_any = true;
        }
    }

    flush_tok();
    if (inq) {
        p.ok = false;
        p.error = "kapanmamis tirnak";
    }
    cur.piped_into = next_piped;
    if (next_after_semi) cur.has_semi = true;
    p.segs.push_back(cur);
    return p;
}

// Agresif geçiş: tırnak durumunu YOK SAYARAK & | ; satır sonu üzerinden böler.
// Yalnız Block tespiti için kullanılır (Allow kararı buradan gelmez).
std::vector<Seg> parse_aggressive(const Str& raw, bool keep_quotes) {
    std::vector<Seg> out;
    Seg cur;
    Tok tok;
    bool has_tok = false;
    bool inq = false;  // yalnız % ve ! bayrakları için tutulur
    bool next_piped = false;

    auto flush_tok = [&]() {
        if (has_tok) {
            cur.toks.push_back(tok);
            tok = Tok();
            has_tok = false;
        }
    };
    auto end_seg = [&](bool pipe_next) {
        flush_tok();
        cur.piped_into = next_piped;
        next_piped = pipe_next;
        out.push_back(cur);
        cur = Seg();
    };

    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '"') {
            inq = !inq;
            // keep_quotes: tırnak metinde kalır, cmd_word soyar. R7-K01: ikinci geçişte
            // tırnaklar atılır; cmd.exe'nin "cm""d" -> cmd birleştirmesi de taranır.
            if (keep_quotes) tok.text.push_back('"');
            has_tok = true;
            continue;
        }
        if (c == '&' || c == '|' || c == ';' || c == '\n' || c == '\r') {
            end_seg(c == '|');
            if ((c == '&' || c == '|') && i + 1 < raw.size() && raw[i + 1] == c) ++i;
            continue;
        }
        if (is_token_delim(c)) {
            flush_tok();
            continue;
        }
        tok.text.push_back(lower_ascii(c));
        has_tok = true;
        if (c == '%') cur.has_percent = true;
        if (c == '!') {
            cur.has_bang_any = true;
            if (!inq) cur.has_bang = true;
        }
    }
    end_seg(false);
    return out;
}

// NO-02: cmd.exe'de ^ ardından gelen satır sonunu (\r\n, \n, \r) kaldırıp satırları birleştirir.
// Yalnız Katman A Block taraması için ek geçişte kullanılır.
Str join_caret_newlines(const Str& raw) {
    Str out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '^' && i + 1 < raw.size() && (raw[i + 1] == '\n' || raw[i + 1] == '\r')) {
            ++i;
            if (raw[i] == '\r' && i + 1 < raw.size() && raw[i + 1] == '\n') ++i;
            continue;
        }
        out.push_back(raw[i]);
    }
    return out;
}

// Token metnini boşluklara göre parçalara ayırır (tırnaklı metin içindeki komutları da yakalar).
std::vector<Str> flatten(const Seg& s) {
    std::vector<Str> out;
    for (std::size_t i = 0; i < s.toks.size(); ++i) {
        if (s.toks[i].redirect) continue;
        const Str& t = s.toks[i].text;
        std::size_t b = 0;
        while (b < t.size()) {
            while (b < t.size() && (t[b] == ' ' || t[b] == '\t')) ++b;
            std::size_t e = b;
            while (e < t.size() && t[e] != ' ' && t[e] != '\t') ++e;
            if (e > b) out.push_back(t.substr(b, e - b));
            b = e;
        }
    }
    return out;
}

// Baştaki cmd.exe sarmalayıcı/önek işaretlerini soyar: @ ( ' ` " , ; = )
Str strip_prefix_marks(Str w) {
    std::size_t b = 0;
    while (b < w.size()) {
        const char c = w[b];
        if (c == '@' || c == '(' || c == '\'' || c == '`' || c == '"' || c == ',' || c == ';' ||
            c == '=' || c == ')')
            ++b;
        else
            break;
    }
    std::size_t e = w.size();
    while (e > b) {
        const char c = w[e - 1];
        if (c == '"' || c == '\'' || c == ')' || c == ',' || c == ';' || c == '=' || c == '(')
            --e;
        else
            break;
    }
    return w.substr(b, e - b);
}

Str strip_exe_ext(Str base) {
    while (!base.empty() && base[base.size() - 1] == '.') base.erase(base.size() - 1);
    const std::size_t d = base.find_last_of('.');
    if (d != Str::npos && d > 0) {
        const Str ext = base.substr(d + 1);
        if (ext == "exe" || ext == "com" || ext == "bat" || ext == "cmd") base = base.substr(0, d);
    }
    return base;
}

// Yol/uzantı ve bitişik anahtar ayıklanmış aday komut sözcükleri:
//  - "windows\system32\format.com" -> {"format"} (NK-04: '\' asla anahtar öneki değil)
//  - "windows/system32/format.com" -> {"windows", "format"}
//  - "rd/s/q" -> {"rd", "q"}, "cmd.exe/c" -> {"cmd", "c"}, "format.com." -> {"format"}
std::vector<Str> cmd_words(Str w) {
    std::vector<Str> out;
    w = strip_prefix_marks(w);
    if (w.empty()) return out;

    auto push_unique = [&](const Str& s) {
        if (s.empty()) return;
        for (std::size_t i = 0; i < out.size(); ++i)
            if (out[i] == s) return;
        out.push_back(s);
    };

    const std::size_t last_bs = w.find_last_of('\\');
    const Str tail_bs = (last_bs == Str::npos) ? w : w.substr(last_bs + 1);
    const std::size_t first_fs = tail_bs.find('/');
    if (first_fs != Str::npos && first_fs > 0) {
        const Str pre = strip_exe_ext(tail_bs.substr(0, first_fs));
        if (all_alpha(pre)) push_unique(pre);
    }

    Str norm = w;
    for (std::size_t i = 0; i < norm.size(); ++i)
        if (norm[i] == '/') norm[i] = '\\';
    const std::size_t b = norm.find_last_of('\\');
    if (b == Str::npos) {
        push_unique(strip_exe_ext(norm));
    } else if (!(w[0] == '/' && w.find('/', 1) == Str::npos && last_bs == Str::npos)) {
        push_unique(strip_exe_ext(norm.substr(b + 1)));
    }
    return out;
}

// NO-02: /cdiskpart, /kdiskpart, /s/cdiskpart, cmd/cdiskpart gibi bitişik /c ve /k sonrasını çıkarır.
std::vector<Str> extract_cmd_ck_suffixes(const Str& tok) {
    std::vector<Str> out;
    for (std::size_t pos = 0; pos + 2 < tok.size(); ++pos) {
        const char ch = tok[pos];
        if (ch == '/' || (pos == 0 && ch == '-')) {
            const char sw = tok[pos + 1];
            if (sw == 'c' || sw == 'k') out.push_back(tok.substr(pos + 2));
        }
    }
    return out;
}

bool has_word(const std::vector<Str>& v, const char* s) {
    for (std::size_t i = 0; i < v.size(); ++i)
        if (v[i] == s) return true;
    return false;
}

// /s /q -set /reset/t /w:c:\temp -> {s,q} {set} {reset,t} {w}
// Komut sözcüğünün kendisinde bitişik yazılmış anahtarlar da (rd/s/q, win\rd.exe/s/q) ayıklanır.
std::vector<Str> flags_from(const std::vector<Str>& t, std::size_t k) {
    std::vector<Str> f;
    for (std::size_t i = k; i < t.size(); ++i) {
        const Str& raw_s = t[i];
        if (raw_s.empty()) continue;
        Str s = raw_s;
        std::size_t b = 0;
        if (s[0] == '/' || s[0] == '-') {
            while (b < s.size() && (s[b] == '/' || s[b] == '-')) ++b;
        } else if (i == k) {
            const std::size_t last_bs = s.find_last_of('\\');
            if (last_bs != Str::npos) s = s.substr(last_bs + 1);
            const std::size_t p = s.find_first_of("/-");
            if (p != Str::npos && p > 0 && all_alpha(strip_exe_ext(s.substr(0, p))))
                b = p;
            else
                continue;
        } else {
            continue;
        }
        Str rest = s.substr(b);
        const std::size_t c = rest.find(':');
        if (c != Str::npos) rest = rest.substr(0, c);
        std::size_t st = 0;
        while (st <= rest.size()) {
            std::size_t e = rest.find('/', st);
            if (e == Str::npos) e = rest.size();
            const Str part = rest.substr(st, e - st);
            if (!part.empty()) f.push_back(part);
            if (e >= rest.size()) break;
            st = e + 1;
        }
    }
    return f;
}

std::vector<Str> args_from(const std::vector<Str>& t, std::size_t k) {
    std::vector<Str> a;
    for (std::size_t i = k + 1; i < t.size(); ++i) {
        const Str& s = t[i];
        if (s.empty()) continue;
        if (s[0] == '/' || s[0] == '-') continue;
        a.push_back(s);
    }
    return a;
}

// NO-03: Yalnız '*' ve '.' karakterlerinden oluşan ve en az bir '*' içeren tam joker (*, **, *.*, *.*.*)
bool is_all_wildcard(const Str& s) {
    if (s.empty()) return false;
    bool has_star = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '*') {
            has_star = true;
        } else if (s[i] != '.') {
            return false;
        }
    }
    return has_star;
}

// Yolu "." / ".." / jokerler üzerinden köke indirger.
bool path_reduces_to_root(const Str& rest) {
    std::vector<Str> parts;
    std::size_t i = 0;
    while (i <= rest.size()) {
        std::size_t j = rest.find('\\', i);
        if (j == Str::npos) j = rest.size();
        Str part = rest.substr(i, j - i);
        while (!part.empty() && (part[part.size() - 1] == ' ' || part[part.size() - 1] == '\t'))
            part.erase(part.size() - 1);
        if (!part.empty()) {
            if (part == ".") {
                // yok say
            } else if (part == "..") {
                if (!parts.empty()) parts.pop_back();
            } else {
                Str p = part;
                if (!is_all_wildcard(p)) {
                    while (!p.empty() && p[p.size() - 1] == '.') p.erase(p.size() - 1);
                }
                if (!p.empty()) parts.push_back(p);
            }
        }
        if (j >= rest.size()) break;
        i = j + 1;
    }
    if (parts.empty()) return true;
    return parts.size() == 1 && is_all_wildcard(parts[0]);
}

// Sürücü kökü hedefi: c:\ c: c:\* c:\*.* c:\. \ \* \*.* \[..] \\?\c:\ %systemdrive%\*.*
bool is_root_target(const Str& raw) {
    Str t = raw;
    while (!t.empty() && (t[0] == ' ' || t[0] == '\t')) t.erase(0, 1);
    while (!t.empty() && (t[t.size() - 1] == ' ' || t[t.size() - 1] == '\t')) t.erase(t.size() - 1);
    while (!t.empty() && (t[0] == '"' || t[0] == '\'')) t.erase(0, 1);
    while (!t.empty() && (t[t.size() - 1] == '"' || t[t.size() - 1] == '\'')) t.erase(t.size() - 1);
    for (std::size_t i = 0; i < t.size(); ++i)
        if (t[i] == '/') t[i] = '\\';
    if (starts_with(t, "\\\\?\\"))
        t = t.substr(4);
    else if (starts_with(t, "\\\\.\\"))
        t = t.substr(4);
    if (t.empty()) return false;
    if (starts_with(t, "%systemdrive%"))
        return path_reduces_to_root(t.substr(std::char_traits<char>::length("%systemdrive%")));
    if (t.size() >= 2 && is_alpha(t[0]) && t[1] == ':') return path_reduces_to_root(t.substr(2));
    if (t[0] == '\\') return path_reduces_to_root(t);
    return false;
}

// Kök kayıt defteri kovanı: hklm, hkey_local_machine, \\host\hklm
bool is_root_hive(const Str& raw) {
    Str t = raw;
    while (!t.empty() && (t[0] == ' ' || t[0] == '\t')) t.erase(0, 1);
    while (!t.empty() && (t[t.size() - 1] == ' ' || t[t.size() - 1] == '\t' ||
                          t[t.size() - 1] == '\\'))
        t.erase(t.size() - 1);
    while (!t.empty() && (t[0] == '"' || t[0] == '\'')) t.erase(0, 1);
    while (!t.empty() && (t[t.size() - 1] == '"' || t[t.size() - 1] == '\'')) t.erase(t.size() - 1);
    for (std::size_t i = 0; i < t.size(); ++i)
        if (t[i] == '/') t[i] = '\\';
    if (starts_with(t, "\\\\")) {
        const std::size_t p = t.find('\\', 2);
        if (p == Str::npos) return false;
        t = t.substr(p + 1);
    }
    return t == "hklm" || t == "hkey_local_machine";
}

// Geçerli klasörün kendisini (kök iken) silen göreli hedef: ., .., .\, .\*.*, windows\.., **
bool is_relative_root_arg(const Str& raw) {
    Str t = raw;
    while (!t.empty() && (t[0] == ' ' || t[0] == '\t')) t.erase(0, 1);
    while (!t.empty() && (t[t.size() - 1] == ' ' || t[t.size() - 1] == '\t')) t.erase(t.size() - 1);
    while (!t.empty() && (t[0] == '"' || t[0] == '\'')) t.erase(0, 1);
    while (!t.empty() && (t[t.size() - 1] == '"' || t[t.size() - 1] == '\'')) t.erase(t.size() - 1);
    for (std::size_t i = 0; i < t.size(); ++i)
        if (t[i] == '/') t[i] = '\\';
    if (t.empty()) return true;
    if (starts_with(t, "\\\\")) return false;
    if (t.size() >= 2 && is_alpha(t[0]) && t[1] == ':') return false;
    return path_reduces_to_root(t);
}

bool is_drive_root_path(const Str& cwd) {
    Str t = trim_copy(cwd);
    while (!t.empty() && (t[t.size() - 1] == '\\' || t[t.size() - 1] == '/')) t.erase(t.size() - 1);
    return t.size() == 2 && is_alpha(t[0]) && t[1] == ':';
}

bool is_shell_word(const Str& w) {
    return w == "cmd" || w == "command" || w == "powershell" || w == "pwsh" || w == "bash" ||
           w == "sh" || w == "wscript" || w == "cscript";
}

bool is_launcher_word(const Str& w) {
    return is_shell_word(w) || w == "call" || w == "start" || w == "for" || w == "if" ||
           w == "do" || w == "wmic" || w == "mshta" || w == "rundll32" || w == "regsvr32" ||
           w == "%comspec%";
}

struct Hit {
    Verdict v = Verdict::Allow;
    Str reason;
    Str rule;
};

Hit worst_of(const Hit& a, const Hit& b) {
    if (b.v > a.v) return b;
    if (a.v > b.v) return a;
    return a;
}

Hit block_hit(const char* reason, const char* rule) {
    Hit h;
    h.v = Verdict::Block;
    h.reason = reason;
    h.rule = rule;
    return h;
}

Hit ask_hit(const Str& reason, const char* rule) {
    Hit h;
    h.v = Verdict::Ask;
    h.reason = reason;
    h.rule = rule;
    return h;
}

// ---------------- Katman A (Block, her modda) ----------------

// NO-02: PowerShell -EncodedCommand için tüm geçerli önekler + -ec takma adı
bool is_encoded_switch(const Str& f) {
    if (f.empty()) return false;
    if (f == "ec") return true;
    static const char kFull[] = "encodedcommand";
    const std::size_t full_len = sizeof(kFull) - 1;
    return f.size() <= full_len && f.compare(0, f.size(), kFull, f.size()) == 0;
}

Hit eval_block_word(const Str& w, std::size_t k, const std::vector<Str>& flat, const Seg& seg,
                    bool cwd_root) {
    if (w.empty()) return Hit();

    const std::vector<Str> fl = flags_from(flat, k);
    const std::vector<Str> ar = args_from(flat, k);

    auto hasf = [&](const char* n) { return has_word(fl, n); };
    auto hasa = [&](const char* n) { return has_word(ar, n); };
    auto any_root = [&]() {
        for (std::size_t i = 0; i < ar.size(); ++i)
            if (is_root_target(ar[i])) return true;
        return false;
    };

    if (w == "format") return block_hit("disk biçimlendirme (format) komutu", "A01");
    if (w == "diskpart") return block_hit("diskpart: disk bölümleme aracı", "A02");
    if (w == "cipher" && hasf("w"))
        return block_hit("cipher /w: diski güvenli silme ile temizler", "A03");
    if (w == "vssadmin" && hasa("delete") && (hasa("shadows") || hasa("shadow")))
        return block_hit("vssadmin: gölge kopyaları siler", "A04");
    if (w == "wmic") {
        Str joined;
        for (std::size_t i = k + 1; i < flat.size(); ++i) {
            if (!joined.empty()) joined.push_back(' ');
            joined += flat[i];
        }
        if (contains(joined, "shadowcopy") && contains(joined, "delete"))
            return block_hit("wmic shadowcopy delete: gölge kopyaları siler", "A05");
    }
    if (w == "wbadmin" && hasa("delete")) return block_hit("wbadmin delete: yedeği siler", "A06");
    if (w == "bcdedit" && (hasf("set") || hasf("delete")))
        return block_hit("bcdedit: önyükleme yapılandırmasını değiştirir", "A07");
    if (w == "shutdown")
        return block_hit("shutdown: makineyi kapatır/yeniden başlatır", "A08");
    if (w == "del" || w == "erase" || w == "rd" || w == "rmdir") {
        if (hasf("s")) {
            bool rel = false;
            for (std::size_t i = 0; i < ar.size(); ++i)
                if (is_relative_root_arg(ar[i])) rel = true;
            if (any_root() || (cwd_root && (rel || ar.empty())))
                return block_hit("sürücü kökünü /s ile silme", "A09");
        }
    }
    if (w == "reg" && hasa("delete")) {
        for (std::size_t i = 0; i < ar.size(); ++i)
            if (is_root_hive(ar[i]))
                return block_hit("kök kayıt defteri kovanını silme (reg delete hklm)", "A10");
    }
    if (w == "takeown" && hasf("f") && hasf("r") && any_root())
        return block_hit("takeown /f <kök> /r: sahiplik devralma", "A11");
    if (w == "icacls" && any_root() && hasf("reset") && hasf("t"))
        return block_hit("icacls: sürücü kökü izinlerini sıfırlar", "A12");
    if (w == "mbr" || w == "bootsect")
        return block_hit("mbr/bootsect: disk önyükleme kaydını yazar", "A13");
    if (w == "fsutil" && hasa("setzerodata"))
        return block_hit("fsutil setzerodata: disk alanını sıfırlar", "A14");
    if (w == "powershell" || w == "pwsh") {
        for (std::size_t i = 0; i < fl.size(); ++i)
            if (is_encoded_switch(fl[i]))
                return block_hit("gizlenmiş powershell komutu (-e/-enc/-encodedcommand)", "A15");
        Str joined;
        for (std::size_t i = k + 1; i < flat.size(); ++i) {
            if (!joined.empty()) joined.push_back(' ');
            joined += flat[i];
        }
        if (contains(joined, "remove-item") || contains(joined, "clear-disk") ||
            contains(joined, "stop-computer") || contains(joined, "invoke-expression") ||
            contains(joined, "iex") || contains(joined, "frombase64string"))
            return block_hit("powershell yıkıcı ifadesi (Remove-Item/Clear-Disk/iex)", "A20");
    }
    if (w == "mshta" || w == "rundll32" || w == "regsvr32")
        return block_hit("LOLBin: mshta/rundll32/regsvr32 ile betik çalıştırma", "A17");
    if (w == "certutil" && (hasf("urlcache") || hasf("decode") || hasf("decodehex") ||
                            hasf("verifyctl")))
        return block_hit("certutil ile indirme/kod çözme (urlcache/decode)", "A18");
    if ((w == "call" || w == "start" || w == "cmd" || w == "command" || w == "for" ||
         w == "if" || w == "set") &&
        seg.has_percent)
        return block_hit("değişken genişletmeli dinamik çalıştırma (%VAR%)", "A19");
    return Hit();
}

// Segmentin tamamı için Katman A taraması (best-effort).
Hit eval_block(const Seg& seg, bool cwd_root) {
    Hit out;
    if (seg.has_bang)
        out = worst_of(out, block_hit("gecikmeli genişletme (!) kullanımı", "A21"));

    const std::vector<Str> flat = flatten(seg);
    for (std::size_t i = 0; i < flat.size(); ++i) {
        if (contains(flat[i], "/v:on") || contains(flat[i], "-v:on"))
            out = worst_of(out, block_hit("cmd /v:on: gecikmeli genişletme etkin", "A22"));
    }

    if (flat.empty()) return out;

    const std::vector<Str> cws0 = cmd_words(flat[0]);
    bool first_is_shell = false;
    bool first_is_launcher = false;
    for (std::size_t i = 0; i < cws0.size(); ++i) {
        if (is_shell_word(cws0[i])) first_is_shell = true;
        if (is_launcher_word(cws0[i])) first_is_launcher = true;
    }

    if (seg.piped_into && first_is_shell)
        out = worst_of(out, block_hit("boru (|) hedefi kabuk: komut enjeksiyonu", "A16"));

    const bool broad = first_is_launcher || seg.escaped_meta || seg.piped_into;
    if (seg.has_bang_any && broad)
        out = worst_of(out, block_hit("launcher bağlamında gecikmeli genişletme (!)", "A21"));
    if (flat[0].find('%') != Str::npos)
        out = worst_of(out, block_hit("komut adında değişken genişletmesi (%VAR%)", "A19"));

    for (std::size_t k = 0; k < flat.size(); ++k) {
        if (k > 0 && !broad) break;
        if (broad && flat[k].find('%') != Str::npos)
            out = worst_of(out, block_hit("değişken genişletmeli dinamik çalıştırma (%VAR%)", "A19"));
        const std::vector<Str> ws = (k == 0) ? cws0 : cmd_words(flat[k]);
        for (std::size_t j = 0; j < ws.size(); ++j)
            out = worst_of(out, eval_block_word(ws[j], k, flat, seg, cwd_root));
        if (broad) {
            const std::vector<Str> sufs = extract_cmd_ck_suffixes(flat[k]);
            for (std::size_t s = 0; s < sufs.size(); ++s) {
                const std::vector<Str> iws = cmd_words(sufs[s]);
                for (std::size_t j = 0; j < iws.size(); ++j)
                    out = worst_of(out, eval_block_word(iws[j], k, flat, seg, cwd_root));
            }
        }
    }
    return out;
}

// ---------------- Güvenli liste (Normal mod Allow) ----------------

inline bool is_slash(char c) { return c == '\\' || c == '/'; }

// NO-01: UNC / ağ paylaşımı yolu denetimi (\\, //, \/, /\, /g:\\..., --f=//...)
bool has_unc_path(const Str& s) {
    std::size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t')) ++b;
    if (b + 1 < s.size() && is_slash(s[b]) && is_slash(s[b + 1])) return true;
    if (s.find("\\\\") != Str::npos) return true;
    for (std::size_t i = b; i + 2 < s.size(); ++i) {
        if ((s[i] == ':' || s[i] == '=') && is_slash(s[i + 1]) && is_slash(s[i + 2])) return true;
    }
    return false;
}

bool in_str_list(const Str& s, const char* const* list, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i)
        if (s == list[i]) return true;
    return false;
}

// NK-02: git için fail-closed salt-okunur alt komut ve bayrak izin listesi.
Hit eval_git_safe(const std::vector<Str>& rest) {
    std::size_t idx = 0;
    while (idx < rest.size() && rest[idx] == "--no-pager") ++idx;
    if (idx >= rest.size()) return ask_hit("git alt komutu yok", "S10");
    const Str& sub = rest[idx];
    if (sub.empty() || sub[0] == '-')
        return ask_hit("git genel bayrağı güvenli listede değil: " + sub, "S10");

    if (sub == "remote") {
        if (idx + 2 == rest.size() && (rest[idx + 1] == "-v" || rest[idx + 1] == "--verbose"))
            return Hit();
        return ask_hit("git remote yalnız -v/--verbose ile izinli", "S10");
    }

    if (sub == "branch") {
        static const char* const kFlags[] = {
            "-a", "--all", "-r", "--remotes", "-v", "-vv", "--verbose", "--show-current",
            "--list", "--no-color"
        };
        bool has_list = false;
        for (std::size_t i = idx + 1; i < rest.size(); ++i) {
            const Str& a = rest[i];
            if (a.empty()) continue;
            if (a[0] == '-') {
                if (!in_str_list(a, kFlags, sizeof(kFlags) / sizeof(kFlags[0])))
                    return ask_hit("git branch bayrağı güvenli listede değil: " + a, "S10");
                if (a == "--list") has_list = true;
            } else if (!has_list) {
                return ask_hit("git branch konum argümanı yeni dal oluşturabilir", "S10");
            }
        }
        return Hit();
    }

    if (sub == "status") {
        static const char* const kFlags[] = {
            "--", "-s", "--short", "-b", "--branch", "--porcelain", "-u", "--untracked-files",
            "-uno", "-unormal", "-uall", "--ignored", "--long", "--no-renames",
            "--no-ahead-behind", "-z", "--show-stash"
        };
        static const char* const kValFlags[] = {"--porcelain", "--untracked-files", "--ignored"};
        for (std::size_t i = idx + 1; i < rest.size(); ++i) {
            const Str& a = rest[i];
            if (a.empty() || a[0] != '-') continue;
            const std::size_t eq = a.find('=');
            const bool ok =
                (eq == Str::npos)
                    ? in_str_list(a, kFlags, sizeof(kFlags) / sizeof(kFlags[0]))
                    : in_str_list(a.substr(0, eq), kValFlags, sizeof(kValFlags) / sizeof(kValFlags[0]));
            if (!ok) return ask_hit("git status bayrağı güvenli listede değil: " + a, "S10");
        }
        return Hit();
    }

    if (sub == "log") {
        static const char* const kFlags[] = {
            "--", "-n", "--max-count", "--oneline", "--stat", "--shortstat", "--numstat",
            "--name-only", "--name-status", "--graph", "--decorate", "--no-decorate", "--all",
            "--branches", "--tags", "--remotes", "--first-parent", "--merges", "--no-merges",
            "--reverse", "--abbrev-commit", "--no-abbrev-commit", "--no-patch", "-s", "-p",
            "--patch", "--raw", "--summary", "--follow", "--parents", "--left-right",
            "--cherry-pick", "--no-color", "--color", "--date", "--format", "--pretty", "--grep",
            "--author", "--committer", "--since", "--after", "--until", "--before", "--skip",
            "--no-ext-diff", "--no-textconv"
        };
        static const char* const kValFlags[] = {
            "--max-count", "--decorate", "--color", "--date", "--format", "--pretty", "--grep",
            "--author", "--committer", "--since", "--after", "--until", "--before", "--skip"
        };
        for (std::size_t i = idx + 1; i < rest.size(); ++i) {
            const Str& a = rest[i];
            if (a.empty() || a[0] != '-') continue;
            if (a.size() >= 2 && all_digits(a.substr(1))) continue;
            const std::size_t eq = a.find('=');
            const bool ok =
                (eq == Str::npos)
                    ? in_str_list(a, kFlags, sizeof(kFlags) / sizeof(kFlags[0]))
                    : in_str_list(a.substr(0, eq), kValFlags, sizeof(kValFlags) / sizeof(kValFlags[0]));
            if (!ok) return ask_hit("git log bayrağı güvenli listede değil: " + a, "S10");
        }
        return Hit();
    }

    if (sub == "diff") {
        static const char* const kFlags[] = {
            "--", "--stat", "--shortstat", "--numstat", "--name-only", "--name-status", "--cached",
            "--staged", "--summary", "--compact-summary", "--raw", "--patch", "-p", "-u",
            "--unified", "-w", "--ignore-all-space", "-b", "--ignore-space-change",
            "--ignore-space-at-eol", "--ignore-blank-lines", "--no-color", "--color",
            "--word-diff", "--check", "--dirstat", "--no-renames", "--no-ext-diff", "--no-textconv"
        };
        static const char* const kValFlags[] = {"--unified", "--color", "--word-diff", "--dirstat"};
        for (std::size_t i = idx + 1; i < rest.size(); ++i) {
            const Str& a = rest[i];
            if (a.empty() || a[0] != '-') continue;
            if (a.size() >= 3 && a[1] == 'u' && all_digits(a.substr(2))) continue;
            const std::size_t eq = a.find('=');
            const bool ok =
                (eq == Str::npos)
                    ? in_str_list(a, kFlags, sizeof(kFlags) / sizeof(kFlags[0]))
                    : in_str_list(a.substr(0, eq), kValFlags, sizeof(kValFlags) / sizeof(kValFlags[0]));
            if (!ok) return ask_hit("git diff bayrağı güvenli listede değil: " + a, "S10");
        }
        return Hit();
    }

    if (sub == "show") {
        static const char* const kFlags[] = {
            "--", "--stat", "--shortstat", "--numstat", "--name-only", "--name-status",
            "--oneline", "--no-patch", "-s", "-p", "--patch", "--raw", "--summary", "--pretty",
            "--format", "--date", "--no-color", "--color", "--abbrev-commit",
            "--no-abbrev-commit", "--no-ext-diff", "--no-textconv", "-q", "--quiet"
        };
        static const char* const kValFlags[] = {"--pretty", "--format", "--date", "--color"};
        for (std::size_t i = idx + 1; i < rest.size(); ++i) {
            const Str& a = rest[i];
            if (a.empty() || a[0] != '-') continue;
            const std::size_t eq = a.find('=');
            const bool ok =
                (eq == Str::npos)
                    ? in_str_list(a, kFlags, sizeof(kFlags) / sizeof(kFlags[0]))
                    : in_str_list(a.substr(0, eq), kValFlags, sizeof(kValFlags) / sizeof(kValFlags[0]));
            if (!ok) return ask_hit("git show bayrağı güvenli listede değil: " + a, "S10");
        }
        return Hit();
    }

    if (sub == "rev-parse") {
        static const char* const kFlags[] = {
            "--", "-q", "--quiet", "--short", "--abbrev-ref", "--verify", "--show-toplevel",
            "--show-prefix", "--show-cdup", "--is-inside-work-tree", "--is-bare-repository",
            "--symbolic", "--symbolic-full-name", "--all", "--branches", "--tags", "--remotes"
        };
        for (std::size_t i = idx + 1; i < rest.size(); ++i) {
            const Str& a = rest[i];
            if (a.empty() || a[0] != '-') continue;
            if (!in_str_list(a, kFlags, sizeof(kFlags) / sizeof(kFlags[0])))
                return ask_hit("git rev-parse bayrağı güvenli listede değil: " + a, "S10");
        }
        return Hit();
    }

    return ask_hit("git alt komutu güvenli listede değil: " + sub, "S10");
}

bool is_plain_command_token(const Tok& t) {
    if (t.quoted) return false;
    if (t.text.empty()) return false;
    for (std::size_t i = 0; i < t.text.size(); ++i) {
        const char c = t.text[i];
        if (!(is_alpha(c) || is_digit(c) || c == '_' || c == '-')) return false;  // yol/uzantı yok
    }
    return true;
}

Hit eval_safe(const Seg& seg) {
    if (seg.file_write) return ask_hit("çıktı dosyaya yönlendiriliyor (> / >>)", "S01");
    if (seg.escaped_meta) return ask_hit("^ kaçışı ile gizlenmiş sözdizimi", "S02");
    if (seg.has_semi) return ask_hit("noktalı virgül (;) güvenli listede izinli değil", "S02");
    if (seg.has_percent) return ask_hit("% değişken genişletme", "S03");
    // R6-O1: tırnak içi !VAR! de genişler (DelayedExpansion kayıt ayarı); % ile aynı: Ask.
    if (seg.has_bang_any) return ask_hit("! gecikmeli genişletme", "S04");

    const Tok* ct = NULL;
    for (std::size_t i = 0; i < seg.toks.size(); ++i) {
        if (!seg.toks[i].redirect) {
            ct = &seg.toks[i];
            break;
        }
    }
    if (ct == NULL) return Hit();
    if (!is_plain_command_token(*ct))
        return ask_hit("komut adı yol/uzantı/tırnak içeriyor", "S05");
    const Str cw = ct->text;

    std::vector<Str> rest;
    bool seen_cmd = false;
    for (std::size_t i = 0; i < seg.toks.size(); ++i) {
        if (seg.toks[i].redirect) continue;
        if (!seen_cmd) {
            seen_cmd = true;
            continue;
        }
        rest.push_back(seg.toks[i].text);
    }

    // NO-01: UNC/ağ paylaşımı yolu içeren her argüman Normal'de Ask.
    for (std::size_t i = 0; i < rest.size(); ++i) {
        if (has_unc_path(rest[i]))
            return ask_hit("UNC/ağ yolu güvenli listede izinli değil", "S13");
    }

    // Argüman kabul eden yerel salt-okunur komutlar.
    if (cw == "dir" || cw == "type" || cw == "more" || cw == "where" || cw == "findstr" ||
        cw == "find" || cw == "ver" || cw == "vol" || cw == "tree" || cw == "hostname" ||
        cw == "whoami")
        return Hit();

    // NK-03: sort /o (veya /output, -o, /t vb.) yönlendirmesiz dosya yazar/sıfırlar.
    if (cw == "sort") {
        for (std::size_t i = 0; i < rest.size(); ++i) {
            const Str& a = rest[i];
            if (a.empty()) continue;
            if (a[0] == '/' || a[0] == '-') {
                const bool ok = (a == "/r" || a == "/reverse" || a == "/unique" ||
                                 (a.size() >= 3 && a[0] == '/' && a[1] == '+' &&
                                  all_digits(a.substr(2))));
                if (!ok) return ask_hit("sort anahtarı güvenli listede değil: " + a, "S14");
            }
        }
        return Hit();
    }

    // NO-01: systeminfo /s uzak makineye RPC/WMI bağlantısı kurar.
    if (cw == "systeminfo") {
        static const char* const kFlags[] = {"/fo", "/nh"};
        for (std::size_t i = 0; i < rest.size(); ++i) {
            const Str& a = rest[i];
            if (!a.empty() && (a[0] == '/' || a[0] == '-')) {
                if (!in_str_list(a, kFlags, sizeof(kFlags) / sizeof(kFlags[0])))
                    return ask_hit("systeminfo bayrağı güvenli listede değil: " + a, "S13");
            }
        }
        return Hit();
    }

    // NO-01: tasklist /s uzak makineye RPC/WMI bağlantısı kurar.
    if (cw == "tasklist") {
        static const char* const kFlags[] = {"/fo", "/nh", "/fi", "/v", "/m", "/svc", "/apps"};
        for (std::size_t i = 0; i < rest.size(); ++i) {
            const Str& a = rest[i];
            if (!a.empty() && (a[0] == '/' || a[0] == '-')) {
                if (!in_str_list(a, kFlags, sizeof(kFlags) / sizeof(kFlags[0])))
                    return ask_hit("tasklist bayrağı güvenli listede değil: " + a, "S13");
            }
        }
        return Hit();
    }

    // Proje kararı (2026-12-06): argümanlı echo yalnız ekrana yazar; yönlendirme (S01),
    // değişken genişletme (S03), !gecikmeli! (A21) ve boru sonrası segment ayrıca
    // denetlenir. Tırnak dışı , = ( ) ayracı varsa yine sorulur.
    if (cw == "echo")
        return !seg.has_nonspace_delim
                   ? Hit()
                   : ask_hit("echo içinde , = ( ) ayracı", "S06");

    if (cw == "cd" || cw == "chdir") {
        if (rest.size() == 1 && !starts_with(rest[0], "/") && !starts_with(rest[0], "-"))
            return Hit();
        return ask_hit("cd/chdir yalnız tek yol argümanı ile izinli", "S07");
    }

    if (cw == "ipconfig") {
        if (rest.empty()) return Hit();
        if (rest.size() == 1 && rest[0] == "/all") return Hit();
        return ask_hit("ipconfig bayraklı (yalnız /all izinli)", "S08");
    }

    if (cw == "date" || cw == "time") {
        if (rest.size() == 1 && rest[0] == "/t") return Hit();
        return ask_hit("date/time yalnız /t ile izinli", "S09");
    }

    if (cw == "path" || cw == "set") {
        if (rest.empty() && !seg.has_nonspace_delim) return Hit();  // argümansız = listeleme
        return ask_hit("set/path argümanlı (yalnız argümansız izinli)", "S06");
    }

    if (cw == "git") return eval_git_safe(rest);

    if (cw == "python" || cw == "py" || cw == "node") {
        if (rest.size() == 1 && rest[0] == "--version") return Hit();
        return ask_hit("python/py/node yalnız --version ile izinli", "S11");
    }

    return ask_hit("güvenli listede değil: " + cw, "S12");
}

// v1-i18n: gerekce metinleri kurallarla Turkce uretilir (testler TR'yi sabitler);
// Ingilizce seciliyse classify_impl cikisinda EN karsiligina cevrilir. Eslesme
// en uzun Turkce onekle yapilir (son ekler - komut/bayrak adi - aynen kalir).
Str localize_reason(const Str& tr_reason) {
    if (current_lang() == Lang::Tr)
        return tr_reason;
    struct ReasonMap {
        const char* tr;
        const char* en;
    };
    const ReasonMap kMap[] = {
        {"bos komut", "empty command"},
        {"kural e\u015fle\u015fmedi (g\u00fcvenli liste)", "no rule matched (safe list)"},
        {"komut ayr\u0131\u015ft\u0131r\u0131lamad\u0131: ", "command could not be parsed: "},
        {"sondaki ^ kacisi", "trailing ^ escape"},
        {"kapanmamis tirnak", "unterminated quote"},
        {"ic hata", "internal error"},
        {"! gecikmeli geni\u015fletme", "! delayed expansion used"},
        {"% de\u011fi\u015fken geni\u015fletme", "% variable expansion"},
        {"LOLBin: mshta/rundll32/regsvr32 ile betik \u00e7al\u0131\u015ft\u0131rma",
         "LOLBin: running a script via mshta/rundll32/regsvr32"},
        {"UNC/a\u011f yolu g\u00fcvenli listede izinli de\u011fil",
         "UNC/network path is not in the safe list"},
        {"^ ka\u00e7\u0131\u015f\u0131 ile gizlenmi\u015f s\u00f6zdizimi", "syntax hidden with ^ escaping"},
        {"bcdedit: \u00f6ny\u00fckleme yap\u0131land\u0131rmas\u0131n\u0131 de\u011fi\u015ftirir",
         "bcdedit: changes the boot configuration"},
        {"boru (|) hedefi kabuk: komut enjeksiyonu", "pipe (|) target is a shell: command injection"},
        {"cd/chdir yaln\u0131z tek yol arg\u00fcman\u0131 ile izinli",
         "cd/chdir is allowed with a single path argument only"},
        {"certutil ile indirme/kod \u00e7\u00f6zme (urlcache/decode)",
         "download/decode with certutil (urlcache/decode)"},
        {"cipher /w: diski g\u00fcvenli silme ile temizler",
         "cipher /w: wipes the disk with secure deletion"},
        {"cmd /v:on: gecikmeli geni\u015fletme etkin", "cmd /v:on: delayed expansion enabled"},
        {"date/time yaln\u0131z /t ile izinli", "date/time is allowed with /t only"},
        {"de\u011fi\u015fken geni\u015fletmeli dinamik \u00e7al\u0131\u015ft\u0131rma (%VAR%)",
         "dynamic execution with variable expansion (%VAR%)"},
        {"disk bi\u00e7imlendirme (format) komutu", "disk formatting (format) command"},
        {"diskpart: disk b\u00f6l\u00fcmleme arac\u0131", "diskpart: disk partitioning tool"},
        {"echo i\u00e7inde , = ( ) ayrac\u0131", "echo contains a , = ( ) separator"},
        {"fsutil setzerodata: disk alan\u0131n\u0131 s\u0131f\u0131rlar",
         "fsutil setzerodata: zeroes disk space"},
        {"gecikmeli geni\u015fletme (!) kullan\u0131m\u0131", "delayed expansion (!) used"},
        {"git alt komutu g\u00fcvenli listede de\u011fil: ", "git subcommand is not in the safe list: "},
        {"git alt komutu yok", "no git subcommand"},
        {"git branch bayra\u011f\u0131 g\u00fcvenli listede de\u011fil: ",
         "git branch flag is not in the safe list: "},
        {"git branch konum arg\u00fcman\u0131 yeni dal olu\u015fturabilir",
         "a git branch positional argument can create a new branch"},
        {"git diff bayra\u011f\u0131 g\u00fcvenli listede de\u011fil: ",
         "git diff flag is not in the safe list: "},
        {"git genel bayra\u011f\u0131 g\u00fcvenli listede de\u011fil: ",
         "git global flag is not in the safe list: "},
        {"git log bayra\u011f\u0131 g\u00fcvenli listede de\u011fil: ",
         "git log flag is not in the safe list: "},
        {"git remote yaln\u0131z -v/--verbose ile izinli",
         "git remote is allowed with -v/--verbose only"},
        {"git rev-parse bayra\u011f\u0131 g\u00fcvenli listede de\u011fil: ",
         "git rev-parse flag is not in the safe list: "},
        {"git show bayra\u011f\u0131 g\u00fcvenli listede de\u011fil: ",
         "git show flag is not in the safe list: "},
        {"git status bayra\u011f\u0131 g\u00fcvenli listede de\u011fil: ",
         "git status flag is not in the safe list: "},
        {"gizlenmi\u015f powershell komutu (-e/-enc/-encodedcommand)",
         "obfuscated powershell command (-e/-enc/-encodedcommand)"},
        {"g\u00fcvenli listede de\u011fil: ", "not in the safe list: "},
        {"icacls: s\u00fcr\u00fcc\u00fc k\u00f6k\u00fc izinlerini s\u0131f\u0131rlar",
         "icacls: resets permissions on the drive root"},
        {"ipconfig bayrakl\u0131 (yaln\u0131z /all izinli)", "ipconfig with flags (only /all is allowed)"},
        {"komut ad\u0131 yol/uzant\u0131/t\u0131rnak i\u00e7eriyor",
         "command name contains a path/extension/quotes"},
        {"komut ad\u0131nda de\u011fi\u015fken geni\u015fletmesi (%VAR%)",
         "variable expansion in the command name (%VAR%)"},
        {"k\u00f6k kay\u0131t defteri kovan\u0131n\u0131 silme (reg delete hklm)",
         "deleting a root registry hive (reg delete hklm)"},
        {"launcher ba\u011flam\u0131nda gecikmeli geni\u015fletme (!)",
         "delayed expansion (!) in a launcher context"},
        {"mbr/bootsect: disk \u00f6ny\u00fckleme kayd\u0131n\u0131 yazar",
         "mbr/bootsect: writes the disk boot record"},
        {"noktal\u0131 virg\u00fcl (;) g\u00fcvenli listede izinli de\u011fil",
         "semicolon (;) is not allowed by the safe list"},
        {"powershell y\u0131k\u0131c\u0131 ifadesi (Remove-Item/Clear-Disk/iex)",
         "destructive powershell expression (Remove-Item/Clear-Disk/iex)"},
        {"python/py/node yaln\u0131z --version ile izinli",
         "python/py/node is allowed with --version only"},
        {"set/path arg\u00fcmanl\u0131 (yaln\u0131z arg\u00fcmans\u0131z izinli)",
         "set/path with arguments (only argument-free is allowed)"},
        {"shutdown: makineyi kapat\u0131r/yeniden ba\u015flat\u0131r",
         "shutdown: shuts down/restarts the machine"},
        {"sort anahtar\u0131 g\u00fcvenli listede de\u011fil: ", "sort switch is not in the safe list: "},
        {"systeminfo bayra\u011f\u0131 g\u00fcvenli listede de\u011fil: ",
         "systeminfo flag is not in the safe list: "},
        {"s\u00fcr\u00fcc\u00fc k\u00f6k\u00fcn\u00fc /s ile silme", "deleting the drive root with /s"},
        {"takeown /f <k\u00f6k> /r: sahiplik devralma", "takeown /f <root> /r: taking ownership"},
        {"tasklist bayra\u011f\u0131 g\u00fcvenli listede de\u011fil: ",
         "tasklist flag is not in the safe list: "},
        {"vssadmin: g\u00f6lge kopyalar\u0131 siler", "vssadmin: deletes shadow copies"},
        {"wbadmin delete: yede\u011fi siler", "wbadmin delete: deletes the backup"},
        {"wmic shadowcopy delete: g\u00f6lge kopyalar\u0131 siler",
         "wmic shadowcopy delete: deletes shadow copies"},
        {"\u00e7\u0131kt\u0131 dosyaya y\u00f6nlendiriliyor (> / >>)", "output is redirected to a file (> / >>)"},
    };
    const ReasonMap* best = 0;
    std::size_t best_len = 0;
    for (std::size_t i = 0; i < sizeof(kMap) / sizeof(kMap[0]); ++i) {
        const std::size_t n = std::char_traits<char>::length(kMap[i].tr);
        if (n > best_len && tr_reason.size() >= n && tr_reason.compare(0, n, kMap[i].tr) == 0) {
            best = &kMap[i];
            best_len = n;
        }
    }
    if (best == 0)
        return tr_reason;
    return Str(best->en) + tr_reason.substr(best_len);
}

// ---------------- Sınıflandırma ----------------

ApprovalResult classify_impl(const Str& cmd, const Str& cwd) {
    ApprovalResult r;
    const Str trimmed = trim_copy(cmd);
    if (trimmed.empty()) {
        r.verdict = Verdict::Allow;
        r.reason = localize_reason("bos komut");
        return r;
    }

    const bool cwd_root = is_drive_root_path(cwd);

    const Parsed p = parse_quoted(trimmed);
    Hit out;
    for (std::size_t i = 0; i < p.segs.size(); ++i) {
        out = worst_of(out, eval_block(p.segs[i], cwd_root));
        out = worst_of(out, eval_safe(p.segs[i]));
    }

    // Agresif geçiş yalnız Block'u yükseltebilir (tırnak içindeki komutlar).
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<Seg> ag = parse_aggressive(trimmed, pass == 0);
        for (std::size_t i = 0; i < ag.size(); ++i)
            out = worst_of(out, eval_block(ag[i], cwd_root));
    }

    // NO-02: ^\r?\n satır devamını birleştirip Katman A taramasını yinele (yalnız Block).
    if (trimmed.find('^') != Str::npos &&
        (trimmed.find('\n') != Str::npos || trimmed.find('\r') != Str::npos)) {
        const Str joined = join_caret_newlines(trimmed);
        if (joined != trimmed) {
            const Parsed pj = parse_quoted(joined);
            for (std::size_t i = 0; i < pj.segs.size(); ++i)
                out = worst_of(out, eval_block(pj.segs[i], cwd_root));
            for (int pass = 0; pass < 2; ++pass) {
                const std::vector<Seg> agj = parse_aggressive(joined, pass == 0);
                for (std::size_t i = 0; i < agj.size(); ++i)
                    out = worst_of(out, eval_block(agj[i], cwd_root));
            }
        }
    }

    if (!p.ok) {
        r.unparsed = true;
        if (out.v != Verdict::Block) {
            out.v = Verdict::Ask;
            out.rule = "X01";
            out.reason = "komut ayrıştırılamadı: ";
            out.reason += p.error;
        }
    }

    r.verdict = out.v;
    r.reason = localize_reason(out.reason);
    r.matched_rule = out.rule;
    if (r.verdict == Verdict::Allow) {
        r.reason = localize_reason("kural eşleşmedi (güvenli liste)");
        r.matched_rule.clear();
    }
    return r;
}

}  // namespace

const char* verdict_name(Verdict v) {
    switch (v) {
        case Verdict::Allow: return "allow";
        case Verdict::Ask: return "ask";
        case Verdict::Block: return "block";
    }
    return "block";  // bilinmeyen değer fail-closed
}

ApprovalInput parse_approval_input(const std::string& line) {
    const Str answer = trim_copy(line);
    // Yalniz ilk bayt ASCII olarak karsilastirilir (Turkce i/I girdisi guvenli).
    if (answer.empty()) return ApprovalInput::Invalid;
    // Yalniz tam kisayol/sozcuk kabul edilir: `exit`, `echo`, `open` gibi ayni harfle
    // baslayan rastgele girisler onay URETMEZ (Invalid -> yeniden sorulur).
    std::string low;
    for (char ch : answer) low += (ch >= 'A' && ch <= 'Z') ? (char)(ch - 'A' + 'a') : ch;
    // v1-i18n: tam girdiler her iki dilde (ayristirici dilden bagimsizdir).
    // Yalniz TAM sozcuk/kisayol: "ye", "sess", "exit" gibi onekler Invalid kalir.
    if (low == "y" || low == "yes" || low == "e" || low == "evet") return ApprovalInput::Yes;
    if (low == "s" || low == "session" || low == "o" || low == "oturum")
        return ApprovalInput::Session;
    if (low == "n" || low == "no" || low == "h" || low == "hayir" || low == "hay\xc4\xb1r" ||
        low == "hay\xc4\xb0r")
        return ApprovalInput::No;
    return ApprovalInput::Invalid;
}

ApprovalResult classify_command(const std::string& utf8_cmd) {
    try {
        return classify_impl(utf8_cmd, Str());
    } catch (...) {
        // Fail-closed: iç hata halinde komut çalıştırılmaz (U-01: atama da korunur).
        ApprovalResult f;
        f.verdict = Verdict::Block;
        try {
            f.reason = localize_reason("ic hata");
            f.matched_rule = "X00";
        } catch (...) {
        }
        return f;
    }
}

ApprovalResult classify_command(const std::string& utf8_cmd, const std::string& cwd_utf8) {
    try {
        return classify_impl(utf8_cmd, cwd_utf8);
    } catch (...) {
        ApprovalResult f;
        f.verdict = Verdict::Block;
        try {
            f.reason = localize_reason("ic hata");
            f.matched_rule = "X00";
        } catch (...) {
        }
        return f;
    }
}

Verdict apply_mode(Verdict v, ApprovalMode m) {
    if (m != ApprovalMode::Normal && m != ApprovalMode::Yolo) return Verdict::Block;
    switch (v) {
        case Verdict::Allow: return Verdict::Allow;
        case Verdict::Ask: return (m == ApprovalMode::Yolo) ? Verdict::Allow : Verdict::Ask;
        case Verdict::Block: return Verdict::Block;
    }
    return Verdict::Block;  // bilinmeyen verdict fail-closed (U-04)
}

Verdict apply_mode(const ApprovalResult& r, ApprovalMode m) {
    if (m != ApprovalMode::Normal && m != ApprovalMode::Yolo) return Verdict::Block;
    // NK-01 / U-04: Block ve bilinmeyen Verdict asla unparsed yüzünden Ask'a düşmez.
    if (r.verdict != Verdict::Allow && r.verdict != Verdict::Ask) return Verdict::Block;
    if (r.unparsed) return Verdict::Ask;  // YOLO ayrıştırılamayan komutu sessizce geçirmez
    return apply_mode(r.verdict, m);
}

}  // namespace rasat
