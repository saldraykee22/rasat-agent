// Rasat Agent — minimal guvenilir config.yaml okuyucu uygulamasi (v0.0.4).
// Platformdan bagimsiz: <windows.h>/<winsock2.h> icermez, <fstream>/std::regex
// veya non-trivial fonksiyon-ici static kullanmaz.
#include "core/yaml_min.h"

#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/i18n.h"
#include "core/text.h"
#include "platform/fs_win32.h"
#include "platform/winenv.h"

namespace rasat {
namespace {

const size_t kMaxNotes = 32;
const size_t kMaxNestDepth = 8;
const size_t kMinMemoryLimit = 100;
const size_t kMaxMemoryLimit = 100000;
const size_t kMinContextMaxChars = 500;
const size_t kMaxContextMaxChars = 500000;

struct IndentFrame {
    int indent;
    std::string key;
    // R12-K01: bu blogun ilk alt anahtarinin girintisi (-1: henuz alt anahtar yok).
    // Kardes anahtarlar bu girintide olmak zorundadir; skaler degerli bir
    // anahtardan sonra daha derin girintili satir alt esleme acamaz.
    int child_indent;
    IndentFrame() : indent(0), child_indent(-1) {}
};

// v1-i18n: config.yaml notlari Turkce uretilir (testler TR metni sabitler);
// secili dil Ingilizce ise notlar buradan cevrilir (add_note hunisi). Eslesme
// en uzun Turkce onekle, ardindan bilinen Turkce parcalarin degistirilmesiyle
// yapilir. "line N: " oneki (varsa) korunur; Turkce modda metin aynen doner.
std::string localize_yaml_note(const std::string &msg) {
    if (current_lang() == Lang::Tr)
        return msg;
    struct YamlNoteMap {
        const char *tr;
        const char *en;
    };
    const YamlNoteMap kPrefixes[] = {
        {"yinelenen anahtar '", "duplicate key '"},
        {"akis haritasinda gecersiz oge atlandi", "invalid item in flow mapping skipped"},
        {"akis haritasinda gecersiz anahtar atlandi", "invalid key in flow mapping skipped"},
        {"akis haritasinda kapanmamis cift tirnak atlandi",
         "unterminated double-quoted value in flow mapping skipped"},
        {"akis haritasinda kapanmamis tek tirnak atlandi",
         "unterminated single-quoted value in flow mapping skipped"},
        {"akis haritasinda anchor/alias atlandi", "anchor/alias in flow mapping skipped"},
        {"akis haritasinda ", "in flow mapping: "},
        {"NUL bayti iceren satir atlandi", "line containing a NUL byte skipped"},
        {"satir ortasinda CR var (YAML satir sonu); belge guvenilmez sayildi",
         "CR in the middle of a line (YAML line break); document treated as untrusted"},
        {"tab girintisi desteklenmiyor; satir atlandi",
         "tab indentation is not supported; line skipped"},
        {"belge baslangic isaretinden ('---') sonra ayni satirda icerik var; belge guvenilmez "
         "sayildi",
         "content after the document-start marker ('---') on the same line; document treated as "
         "untrusted"},
        {"coklu YAML belgesi desteklenmiyor; ilk belge kullanildi",
         "multiple YAML documents are not supported; first document used"},
        {"belge sonu isareti ('...') desteklenmiyor; belge guvenilmez sayildi",
         "document-end marker ('...') is not supported; document treated as untrusted"},
        {"blok dizisi ('-') desteklenmiyor; atlandi",
         "block sequence ('-') is not supported; skipped"},
        {"tutarsiz girinti (kok seviyede ", "inconsistent indentation ("},
        {"tutarsiz/gecersiz girinti ('", "inconsistent/invalid indentation ('"},
        {"anahtar: deger biciminde olmayan satir atlandi",
         "line that is not in key: value form skipped"},
        {"gecersiz anahtar atlandi", "invalid key skipped"},
        {"YAML merge ('<<') desteklenmiyor; atlandi",
         "YAML merge ('<<') is not supported; skipped"},
        {"ic ice derinlik siniri asildi; alt blok atlandi",
         "nesting depth limit exceeded; sub-block skipped"},
        {"YAML anchor ('&') desteklenmiyor; atlandi",
         "YAML anchor ('&') is not supported; skipped"},
        {"YAML alias ('*') desteklenmiyor; atlandi",
         "YAML alias ('*') is not supported; skipped"},
        {"YAML etiketi ('!') desteklenmiyor; atlandi",
         "YAML tag ('!') is not supported; skipped"},
        {"cok satirli YAML blogu desteklenmiyor; atlandi",
         "multiline YAML block is not supported; skipped"},
        {"akis dizisi ('[...] ') desteklenmiyor; atlandi",
         "flow sequence ('[...]') is not supported; skipped"},
        {"kapanmamis akis dizisi; dosyanin geri kalani guvenilmez sayildi",
         "unterminated flow sequence; the rest of the file was treated as untrusted"},
        {"dengesiz akis dizisi kapanisi; belge guvenilmez sayildi",
         "unbalanced flow sequence closing; document treated as untrusted"},
        {"karmasik/cok satirli akis haritasi desteklenmiyor; atlandi",
         "complex/multiline flow mapping is not supported; skipped"},
        {"kapanmamis akis haritasi; dosyanin geri kalani guvenilmez sayildi",
         "unterminated flow mapping; the rest of the file was treated as untrusted"},
        {"dengesiz akis haritasi kapanisi; belge guvenilmez sayildi",
         "unbalanced flow mapping closing; document treated as untrusted"},
        {"cok satirli tirnakli skaler tek satira katlandi",
         "multiline quoted scalar folded into one line"},
        {"kapanmamis cift tirnakli deger; dosyanin geri kalani guvenilmez sayildi",
         "unterminated double-quoted value; the rest of the file was treated as untrusted"},
        {"kapanmamis tek tirnakli deger; dosyanin geri kalani guvenilmez sayildi",
         "unterminated single-quoted value; the rest of the file was treated as untrusted"},
        {"bozuk cift tirnakli deger atlandi", "malformed double-quoted value skipped"},
        {"bozuk tek tirnakli deger atlandi", "malformed single-quoted value skipped"},
        {"config.yaml: model degeri kontrol karakteri iceriyor; yok sayildi",
         "config.yaml: model value contains control characters; ignored"},
        {"config.yaml: provider degeri kontrol karakteri iceriyor; yok sayildi",
         "config.yaml: provider value contains control characters; ignored"},
        {"config.yaml: base_url yalniz guvenli https:// ASCII URL olabilir; yok sayildi",
         "config.yaml: base_url must be a safe https:// ASCII URL; ignored"},
        {"config.yaml: sozdizimi/yapi hatasi; guvenlik icin approvals.mode config.yaml'dan "
         "uygulanmadi (normal mod)",
         "config.yaml: syntax/structure error; approvals.mode was not applied from config.yaml "
         "for security (normal mode)"},
        {"config.yaml: belge basit/temiz YAML degil (anchor/alias, akis, blok skaler, cok "
         "satirli skaler, yinelenen anahtar veya taninmayan satir); guvenlik icin "
         "approvals.mode config.yaml'dan uygulanmadi (normal mod)",
         "config.yaml: document is not simple/clean YAML (anchor/alias, flow, block scalar, "
         "multiline scalar, duplicate key or unrecognized line); approvals.mode was not applied "
         "from config.yaml for security (normal mode)"},
        {"config.yaml: approvals.mode eksik/bos (null, ~, bos deger veya yalniz alt anahtarlar); "
         "guvenlik icin normal mod korundu",
         "config.yaml: approvals.mode is missing/empty (null, ~, empty value or subkeys only); "
         "normal mode was kept for security"},
        {"config.yaml: bilinmeyen approvals.mode degeri; varsayilan normal mod korundu",
         "config.yaml: unknown approvals.mode value; default normal mode kept"},
        {"config.yaml: approval_mode bos/null; varsayilan normal mod korundu",
         "config.yaml: approval_mode is empty/null; default normal mode kept"},
        {"config.yaml: memory.memory_enabled gecersiz boolean; yok sayildi",
         "config.yaml: memory.memory_enabled is not a valid boolean; ignored"},
        {"config.yaml: memory.user_profile_enabled gecersiz boolean; yok sayildi",
         "config.yaml: memory.user_profile_enabled is not a valid boolean; ignored"},
        {"config.yaml: memory.memory_char_limit gecersiz aralik (100..100000); varsayilan korundu",
         "config.yaml: memory.memory_char_limit is out of range (100..100000); default kept"},
        {"config.yaml: memory.user_char_limit gecersiz aralik (100..100000); varsayilan korundu",
         "config.yaml: memory.user_char_limit is out of range (100..100000); default kept"},
        {"config.yaml: context_file_max_chars gecersiz aralik (500..500000); varsayilan korundu",
         "config.yaml: context_file_max_chars is out of range (500..500000); default kept"},
        {"config.yaml: api_key alani guvenlik geregi yok sayildi (.env veya ortam kullanin)",
         "config.yaml: api_key field ignored for security (use .env or the environment)"},
        {"config.yaml: ikili/NUL bayti iceriyor; okunmadi",
         "config.yaml: contains binary/NUL bytes; not read"},
        {"RASAT_APPROVAL_MODE ortam degiskeni gecersiz; fail-closed normal mod kullanildi",
         "RASAT_APPROVAL_MODE environment variable is invalid; fail-closed normal mode used"},
        {"config.yaml acilamadi", "config.yaml could not be opened"},
        {"config.yaml boyut sinirini asiyor (> 1 MiB)",
         "config.yaml exceeds the size limit (> 1 MiB)"},
        {"config.yaml okunamadi: ", "config.yaml could not be read: "},
        {"config.yaml okunurken G/C hatasi olustu", "I/O error while reading config.yaml"},
        {"belge kanonik satir dilbilgisine uymuyor",
         "document does not conform to the canonical line grammar"},
        {"iki ayristirici approvals.mode varligi konusunda uzlasmadi",
         "the two parsers disagreed on whether approvals.mode is present"},
        {"iki ayristirici approval_mode varligi konusunda uzlasmadi",
         "the two parsers disagreed on whether approval_mode is present"},
        {"approvals.mode degerleri iki ayristiricida farkli",
         "approvals.mode values differ between the two parsers"},
        {"approval_mode degerleri iki ayristiricida farkli",
         "approval_mode values differ between the two parsers"},
        {"approvals.mode tirnak turleri iki ayristiricida farkli",
         "approvals.mode quote kinds differ between the two parsers"},
        {"approval_mode tirnak turleri iki ayristiricida farkli",
         "approval_mode quote kinds differ between the two parsers"},
        {"approvals.mode ve approval_mode birbiriyle celisiyor",
         "approvals.mode and approval_mode conflict"},
        {"girinti 2'nin kati degil", "indentation is not a multiple of 2"},
        {"girinti izin verilenden derin", "indentation too deep"},
        {"'---' belge isareti girintili olamaz", "'---' document marker cannot be indented"},
        {"'---' sonrasinda beklenmeyen icerik", "unexpected content after '---'"},
        {"ikinci '---' (coklu belge)", "second '---' (multiple documents)"},
        {"beklenmeyen girinti artisi (degerli anahtardan sonra alt satir)",
         "unexpected indentation increase (sub-line after a valued key)"},
        {"alt seviye tam +2 girintili degil", "child level is not indented exactly +2"},
        {"girinti acik bir seviyeye donmuyor", "indentation does not return to an open level"},
        {"alt esleme acan anahtardan sonra ilk icerik +2 girintili olmali",
         "first content after a sub-mapping key must be indented +2"},
        {"liste seviyesinde anahtar olamaz", "a key cannot appear at list level"},
        {"esleme seviyesinde liste ogesi olamaz", "a list item cannot appear at mapping level"},
        {"degerde kontrol karakteri", "control character in value"},
        {"degerde gecersiz UTF-8", "invalid UTF-8 in value"},
        {"degerde gorunmez/kontrol Unicode karakteri",
         "invisible/control Unicode character in value"},
        {"bos deger", "empty value"},
        {"duz deger yasak bir gosterge ile basliyor",
         "plain value starts with a forbidden indicator"},
        {"duz deger '-' tek basina veya ardindan bosluk",
         "plain value '-' alone or followed by a space"},
        {"duz degerde ikili bosluk", "double space in plain value"},
        {"duz deger ':' ile bitiyor", "plain value ends with ':'"},
        {"duz degerde ': ' dizisi", "': ' sequence in plain value"},
        {"duz degerde ' #' dizisi", "' #' sequence in plain value"},
        {"anahtar/deger arasinda bosluk yok", "no space between key and value"},
        {"deger yok", "no value"},
        {"tirnakli degerde kacis (ters bolu)", "escape (backslash) in quoted value"},
        {"kapanmamis tirnak", "unterminated quote"},
        {"tirnak sonrasi beklenmeyen metin", "unexpected text after closing quote"},
        {"tirnak sonrasi bosluk yok", "no space after closing quote"},
        {"tirnak sonrasi bosluk", "space after closing quote"},
        {"duz deger sonda bosluk", "plain value with trailing space"},
        {"anahtar adi gecersiz karakterle basliyor",
         "key name starts with an invalid character"},
        {"anahtar ':' ile ayrilmamis (tirnaksiz, [A-Za-z_][A-Za-z0-9_-]*)",
         "key is not separated by ':' (unquoted, [A-Za-z_][A-Za-z0-9_-]*)"},
        {"liste ogesi degeri gecersiz", "invalid list item value"},
        {"metin icinde U+FEFF (BOM) var", "U+FEFF (BOM) inside the text"},
        {"dosyada sekme (TAB) var", "tab (TAB) in the file"},
        {"tek basina CR satir sonu", "lone CR line ending"},
        {"karisik LF/CRLF satir sonu", "mixed LF/CRLF line endings"},
        {"kontrol karakteri (yorum dahil)", "control character (comments included)"},
        {"gecersiz UTF-8 (yorum dahil)", "invalid UTF-8 (comments included)"},
        {"satir sonu/gorunmez/kontrol Unicode karakteri (yorum dahil)",
         "line-break/invisible/control Unicode character (comments included)"},
        {"anahtar adi '.' iceriyor (nokta-ayrimli anahtar yolu ile cakisir)",
         "key name contains '.' (conflicts with the dotted key path)"},
        {"anahtar adi ASCII [A-Za-z0-9_-] disinda karakter iceriyor",
         "key name contains a character outside ASCII [A-Za-z0-9_-]"},
    };
    const YamlNoteMap kFragments[] = {
        {"; oge atlandi", "; item skipped"},
        {"'; belge guvenilmez sayildi", "'; document treated as untrusted"},
        {"; guvenlik icin approvals.mode config.yaml'dan uygulanmadi (normal mod)",
         "; approvals.mode was not applied from config.yaml for security (normal mode)"},
        {"guvenlik icin approvals.mode config.yaml'dan uygulanmadi (normal mod)",
         "approvals.mode was not applied from config.yaml for security (normal mode)"},
        {"guvenlik icin normal mod korundu", "normal mode was kept for security"},
        {"; belge guvenilmez sayildi", "; document treated as untrusted"},
        {"belge guvenilmez sayildi", "document treated as untrusted"},
        {"dosyanin geri kalani guvenilmez sayildi", "the rest of the file was treated as untrusted"},
        {" bosluk bekleniyordu", " spaces expected"},
        {"' blogunda ", "' block, "},
        {"; alt blok atlandi", "; sub-block skipped"},
        {"; satir atlandi", "; line skipped"},
        {"desteklenmiyor", "not supported"},
        {"atlandi", "skipped"},
        {"guvenilmez", "untrusted"},
        {"yok sayildi", "ignored"},
        {"korundu", "kept"},
        {"kullanildi", "used"},
    };
    std::string prefix;
    std::string rest = msg;
    if (rest.compare(0, 5, "line ") == 0) {
        std::size_t i = 5;
        while (i < rest.size() && rest[i] >= '0' && rest[i] <= '9')
            ++i;
        if (i > 5 && i + 1 < rest.size() && rest[i] == ':' && rest[i + 1] == ' ') {
            prefix = rest.substr(0, i + 2);
            rest = rest.substr(i + 2);
        }
    }
    const YamlNoteMap *best = 0;
    std::size_t best_len = 0;
    for (std::size_t i = 0; i < sizeof(kPrefixes) / sizeof(kPrefixes[0]); ++i) {
        const std::size_t n = std::char_traits<char>::length(kPrefixes[i].tr);
        if (n > best_len && rest.size() >= n && rest.compare(0, n, kPrefixes[i].tr) == 0) {
            best = &kPrefixes[i];
            best_len = n;
        }
    }
    if (best != 0)
        rest = std::string(best->en) + rest.substr(best_len);
    for (std::size_t i = 0; i < sizeof(kFragments) / sizeof(kFragments[0]); ++i) {
        const std::string from = kFragments[i].tr;
        std::size_t at = 0;
        while ((at = rest.find(from, at)) != std::string::npos) {
            rest.replace(at, from.size(), kFragments[i].en);
            at += std::char_traits<char>::length(kFragments[i].en);
        }
    }
    return prefix + rest;
}

void add_note(std::vector<std::string> &notes, const std::string &msg) {
    if (notes.size() < kMaxNotes) {
        notes.push_back(localize_yaml_note(msg));
    } else if (notes.size() == kMaxNotes) {
        notes.push_back(L("config.yaml: further notes truncated due to the limit",
                          "config.yaml: ek notlar sinir nedeniyle kisaltildi"));
    }
}

std::string int_str(int v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%d", v);
    return std::string(buf);
}

std::string line_prefix(size_t line_no) {
    char buf[32];
    std::snprintf(buf, sizeof buf, L("line %u: ", "satir %u: "), (unsigned)line_no);
    return std::string(buf);
}

// R11-K01: guvenlik-kritik alanlarin uygulanabilmesi icin belge "basit ve temiz"
// olmali. Uyumsuz her yapi hem notes'a yazilir hem security_clean bayragini
// dusurur; boylece gelecekte eklenecek benzer bir ayristirma boslugu da onay
// modunu sessizce YOLO'ya ceviremez (yapisal fail-closed).
void note_untrusted(YamlMinDoc &doc, const std::string &msg) {
    add_note(doc.notes, msg);
    doc.security_clean = false;
}

std::string shorten_key(const std::string &key) {
    if (key.size() <= 60)
        return key;
    return key.substr(0, 60) + "...";
}

// R11-U03: yinelenen anahtar sessizce ezilmez; her durumda uyari dusulur ve
// belge "basit ve temiz" sayilmaz (approvals.mode yinelenirse fail-closed
// Normal). Son deger mevcut ayristirma davranisini korur.
// R12-K01: anahtar yolu, degeri null/~ olan satirlarda da kaydedilir (bkz.
// note_key_seen); yinelenmede true doner.
bool note_key_seen(YamlMinDoc &doc, std::set<std::string> &seen, size_t line_no,
                   const std::string &key) {
    if (seen.find(key) != seen.end()) {
        note_untrusted(doc, line_prefix(line_no) + "yinelenen anahtar '" +
                                 shorten_key(key) + "'; belge guvenilmez sayildi");
        return true;
    }
    seen.insert(key);
    doc.keys_seen.push_back(key);
    return false;
}

void set_value(YamlMinDoc &doc, std::set<std::string> &seen, size_t line_no,
               const std::string &key, const std::string &val, char quote = 0) {
    note_key_seen(doc, seen, line_no, key);
    doc.values[key] = val;
    // R15-O01: degerin tirnak turu kapiyla uzlasma ve anlam cozumlemesi icin saklanir.
    doc.value_quotes[key] = quote;
}

bool has_nul(const std::string &s) {
    return s.find('\0') != std::string::npos;
}

bool has_control_char(const std::string &s) {
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7F)
            return true;
    }
    return false;
}

bool is_ascii_https_url_safe(const std::string &url) {
    if (!starts_with(url, "https://"))
        return false;
    if (url.size() <= 8)
        return false;
    for (size_t i = 0; i < url.size(); ++i) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c >= 0x7F)
            return false;
        if (c == '@' || c == '?' || c == '#')
            return false;
    }
    // Host bos olmamali (https:///... reddi).
    if (url[8] == '/' || url[8] == ':')
        return false;
    return true;
}

bool is_yaml_null_literal(const std::string &s) {
    return s == "~" || iequals(s, "null");
}

// Satirda tirnak disi inline '#' yorumunu keser.
// YAML kurali: '#' yalniz bastaysa veya oncesinde bosluk/tab varsa yorum baslatir.
// R15-U01: plain_scalar=true ise tirnaklar siradan karakterdir (YAML duz skaler
// kurali: `foo: a"b # c` -> deger `a"b`, `# c` yorum). Akis baglaminda (varsayilan)
// tirnak icindeki '#' yorum baslatmaz.
std::string strip_unquoted_comment(const std::string &s, bool plain_scalar = false) {
    if (plain_scalar) {
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t'))
                return s.substr(0, i);
        }
        return s;
    }
    bool in_single = false;
    bool in_double = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (in_double) {
            if (c == '\\' && i + 1 < s.size()) {
                ++i;
                continue;
            }
            if (c == '"')
                in_double = false;
            continue;
        }
        if (in_single) {
            if (c == '\'') {
                if (i + 1 < s.size() && s[i + 1] == '\'') {
                    ++i;
                    continue;
                }
                in_single = false;
            }
            continue;
        }
        if (c == '"') {
            in_double = true;
        } else if (c == '\'') {
            in_single = true;
        } else if (c == '#') {
            if (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')
                return s.substr(0, i);
        }
    }
    return s;
}

// Anahtar-deger ayirici ':' konumunu bulur (tirnak disinda, sonunda bosluk/tab/EOL).
size_t find_mapping_colon(const std::string &s) {
    bool in_single = false;
    bool in_double = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (in_double) {
            if (c == '\\' && i + 1 < s.size()) {
                ++i;
                continue;
            }
            if (c == '"')
                in_double = false;
            continue;
        }
        if (in_single) {
            if (c == '\'') {
                if (i + 1 < s.size() && s[i + 1] == '\'') {
                    ++i;
                    continue;
                }
                in_single = false;
            }
            continue;
        }
        if (c == '"') {
            in_double = true;
        } else if (c == '\'') {
            in_single = true;
        } else if (c == ':') {
            if (i + 1 == s.size() || s[i + 1] == ' ' || s[i + 1] == '\t')
                return i;
        }
    }
    return std::string::npos;
}

bool parse_double_quoted(const std::string &raw, std::string &out) {
    out.clear();
    if (raw.empty() || raw[0] != '"')
        return false;
    size_t i = 1;
    bool closed = false;
    while (i < raw.size()) {
        char c = raw[i++];
        if (c == '"') {
            closed = true;
            break;
        }
        if (c == '\\') {
            if (i >= raw.size())
                return false;
            char esc = raw[i++];
            switch (esc) {
            case '"':  out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/':  out.push_back('/'); break;
            case 'n':  out.push_back('\n'); break;
            case 'r':  out.push_back('\r'); break;
            case 't':  out.push_back('\t'); break;
            default:
                // Bilinmeyen kacis: karakteri koru (cokme yok).
                out.push_back('\\');
                out.push_back(esc);
                break;
            }
        } else {
            out.push_back(c);
        }
    }
    if (!closed)
        return false;
    // Kapanan tirnaktan sonra yalniz bosluk veya '#' yorum olabilir.
    std::string rest = trim(raw.substr(i));
    if (!rest.empty() && rest[0] != '#')
        return false;
    return true;
}

bool parse_single_quoted(const std::string &raw, std::string &out) {
    out.clear();
    if (raw.empty() || raw[0] != '\'')
        return false;
    size_t i = 1;
    bool closed = false;
    while (i < raw.size()) {
        char c = raw[i++];
        if (c == '\'') {
            if (i < raw.size() && raw[i] == '\'') {
                out.push_back('\'');
                ++i;
                continue;
            }
            closed = true;
            break;
        }
        out.push_back(c);
    }
    if (!closed)
        return false;
    std::string rest = trim(raw.substr(i));
    if (!rest.empty() && rest[0] != '#')
        return false;
    return true;
}

// Anahtar adini ayristirir (tirnakli ya da tirnaksiz). Bos, kontrol karakterli veya
// anchor/alias/merge iceren anahtar reddedilir.
bool parse_key_name(const std::string &raw_key, std::string &key_out) {
    std::string k = trim(raw_key);
    if (k.empty())
        return false;
    if (k[0] == '"') {
        if (!parse_double_quoted(k, key_out))
            return false;
    } else if (k[0] == '\'') {
        if (!parse_single_quoted(k, key_out))
            return false;
    } else {
        key_out = k;
    }
    if (key_out.empty() || has_control_char(key_out))
        return false;
    if (key_out[0] == '?' || key_out[0] == '&' || key_out[0] == '*' || key_out[0] == '!')
        return false;
    return true;
}

// R12-K01: anahtar adinda '.' (nokta-ayrimli anahtar yolu ile cakisir) veya
// ASCII [A-Za-z0-9_-] disinda karakter (Unicode benzeri harf, tirnak ici bosluk,
// vb.) varsa belge "bilinen-iyi" beyaz listesinin disindadir.
bool key_name_trusted(const std::string &key, std::string &why) {
    for (size_t i = 0; i < key.size(); ++i) {
        unsigned char c = (unsigned char)key[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (ok)
            continue;
        if (c == '.')
            why = "anahtar adi '.' iceriyor (nokta-ayrimli anahtar yolu ile cakisir)";
        else
            why = "anahtar adi ASCII [A-Za-z0-9_-] disinda karakter iceriyor";
        return false;
    }
    return true;
}

bool is_block_scalar_header(const std::string &val) {
    if (val.empty())
        return false;
    if (val[0] != '|' && val[0] != '>')
        return false;
    for (size_t i = 1; i < val.size(); ++i) {
        char c = val[i];
        if (c == '+' || c == '-' || (c >= '1' && c <= '9'))
            continue;
        if (c == ' ' || c == '\t') {
            std::string rest = trim(val.substr(i));
            return rest.empty() || rest[0] == '#';
        }
        return false;
    }
    return true;
}

std::string build_dotted_key(const std::vector<IndentFrame> &stack, const std::string &leaf) {
    std::string out;
    for (size_t i = 0; i < stack.size(); ++i) {
        if (!out.empty())
            out.push_back('.');
        out += stack[i].key;
    }
    if (!out.empty())
        out.push_back('.');
    out += leaf;
    return out;
}

// R11-K01: tirnak disinda akis gostergesi ('{' veya '[') var mi? Herhangi bir
// degerde akis koleksiyonu gostergesi goruldugunde belge basit YAML sayilmaz.
bool has_flow_indicator_outside_quotes(const std::string &s) {
    bool in_single = false;
    bool in_double = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (in_double) {
            if (c == '\\' && i + 1 < s.size()) {
                ++i;
                continue;
            }
            if (c == '"')
                in_double = false;
            continue;
        }
        if (in_single) {
            if (c == '\'') {
                if (i + 1 < s.size() && s[i + 1] == '\'') {
                    ++i;
                    continue;
                }
                in_single = false;
            }
            continue;
        }
        if (c == '"') {
            in_double = true;
        } else if (c == '\'') {
            in_single = true;
        } else if (c == '{' || c == '[') {
            return true;
        }
    }
    return false;
}

// Tek satirlik basit flow mapping: {default: "x", base_url: "y", provider: auto}
// Ic ice '{' veya '[' iceriyorsa ya da kapanmamissa false doner (desteklenmeyen).
bool parse_simple_inline_map(const std::string &raw_val,
                             const std::string &prefix,
                             size_t line_no,
                             YamlMinDoc &doc,
                             std::set<std::string> &seen) {
    std::string cleaned = trim(strip_unquoted_comment(raw_val));
    if (cleaned.size() < 2 || cleaned[0] != '{' || cleaned[cleaned.size() - 1] != '}')
        return false;
    // R11-K01: akis koleksiyonu kullanimi belgeyi "basit ve temiz" olmaktan
    // cikarir (onay modu config.yaml'dan uygulanmaz); diger alanlar okunur.
    doc.security_clean = false;

    std::string inner = trim(cleaned.substr(1, cleaned.size() - 2));
    if (inner.empty())
        return true; // bos {} zararsiz

    // Virgul ile parcalara ayir (tirnak icindekileri atla, ic ice {/}/[/] reddet).
    std::vector<std::string> items;
    size_t start = 0;
    bool in_single = false;
    bool in_double = false;
    for (size_t i = 0; i < inner.size(); ++i) {
        char c = inner[i];
        if (in_double) {
            if (c == '\\' && i + 1 < inner.size()) {
                ++i;
                continue;
            }
            if (c == '"')
                in_double = false;
            continue;
        }
        if (in_single) {
            if (c == '\'') {
                if (i + 1 < inner.size() && inner[i + 1] == '\'') {
                    ++i;
                    continue;
                }
                in_single = false;
            }
            continue;
        }
        if (c == '"') {
            in_double = true;
        } else if (c == '\'') {
            in_single = true;
        } else if (c == '{' || c == '}' || c == '[' || c == ']') {
            return false; // ic ice akis yapisi desteklenmez
        } else if (c == ',') {
            items.push_back(inner.substr(start, i - start));
            start = i + 1;
        }
    }
    if (in_single || in_double)
        return false;
    items.push_back(inner.substr(start));

    for (size_t idx = 0; idx < items.size(); ++idx) {
        std::string part = trim(items[idx]);
        if (part.empty())
            continue; // sondaki virgul toleransi
        size_t colon = find_mapping_colon(part);
        if (colon == std::string::npos) {
            note_untrusted(doc, line_prefix(line_no) + "akis haritasinda gecersiz oge atlandi");
            continue;
        }
        std::string sub_key;
        if (!parse_key_name(part.substr(0, colon), sub_key) || sub_key == "<<") {
            note_untrusted(doc, line_prefix(line_no) + "akis haritasinda gecersiz anahtar atlandi");
            continue;
        }
        {
            std::string why;
            if (!key_name_trusted(sub_key, why)) {
                note_untrusted(doc, line_prefix(line_no) + "akis haritasinda " + why +
                                        "; oge atlandi");
                continue;
            }
        }
        std::string val_raw = trim(part.substr(colon + 1));
        if (val_raw.empty())
            continue; // {default:} gibi bos deger
        if (val_raw[0] == '&' || val_raw[0] == '*' || val_raw[0] == '!') {
            note_untrusted(doc, line_prefix(line_no) + "akis haritasinda anchor/alias atlandi");
            continue;
        }
        std::string parsed;
        if (val_raw[0] == '"') {
            if (!parse_double_quoted(val_raw, parsed)) {
                note_untrusted(doc, line_prefix(line_no) + "akis haritasinda kapanmamis cift tirnak atlandi");
                continue;
            }
        } else if (val_raw[0] == '\'') {
            if (!parse_single_quoted(val_raw, parsed)) {
                note_untrusted(doc, line_prefix(line_no) + "akis haritasinda kapanmamis tek tirnak atlandi");
                continue;
            }
        } else {
            if (is_yaml_null_literal(val_raw))
                continue;
            parsed = val_raw;
        }
        set_value(doc, seen, line_no, prefix + "." + sub_key, parsed);
    }
    return true;
}

// R10-O01/R10-U04: Sonraki ham satiri (LF/CRLF) content'ten okur; pos ilerletilir.
bool next_content_line(const std::string &content, size_t &pos, std::string &line) {
    if (pos >= content.size())
        return false;
    size_t nl = content.find('\n', pos);
    if (nl == std::string::npos) {
        line = content.substr(pos);
        pos = content.size();
    } else {
        line = content.substr(pos, nl - pos);
        pos = nl + 1;
    }
    if (!line.empty() && line[line.size() - 1] == '\r')
        line.erase(line.size() - 1);
    return true;
}

// R10-O01/R10-U04: Ayni satirda kapanmayan tirnakli skaler, YAML'deki gibi
// kapanis tirnagina kadar devam satirlarini tuketir. Devam satirlarinin girintisi
// kirpilir ve satirlar tek boslukla katlanir (satir sonu ters bolu katlanmaz).
enum QuotedScanResult { kQuoteOk = 0, kQuoteMalformed = 1, kQuoteUnterminated = 2 };

QuotedScanResult scan_quoted_scalar(char quote, const std::string &frag,
                                    const std::string &content, size_t &pos,
                                    size_t &line_no, std::string &out) {
    out.clear();
    std::string buf = frag;
    size_t i = 1; // acilis tirnagini atla
    bool pending_space = false;

    for (;;) {
        bool no_space_on_next = false;
        while (i < buf.size()) {
            char c = buf[i];
            if (quote == '"' && c == '\\') {
                if (i + 1 >= buf.size()) {
                    // Satir sonu ters bolu: satir devam eder; bosluk katlanmaz.
                    no_space_on_next = true;
                    break;
                }
                char esc = buf[i + 1];
                i += 2;
                if (pending_space) {
                    out.push_back(' ');
                    pending_space = false;
                }
                switch (esc) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                default:
                    // Bilinmeyen kacis: karakteri koru (cokme yok).
                    out.push_back('\\');
                    out.push_back(esc);
                    break;
                }
                continue;
            }
            if (c == quote) {
                if (quote == '\'' && i + 1 < buf.size() && buf[i + 1] == '\'') {
                    // Tek tirnak icinde '' kacisi.
                    if (pending_space) {
                        out.push_back(' ');
                        pending_space = false;
                    }
                    out.push_back('\'');
                    i += 2;
                    continue;
                }
                ++i;
                // Kapanan tirnaktan sonra yalniz bosluk veya '#' yorum olabilir.
                std::string rest = trim(buf.substr(i));
                if (!rest.empty() && rest[0] != '#')
                    return kQuoteMalformed;
                return kQuoteOk;
            }
            if (pending_space) {
                out.push_back(' ');
                pending_space = false;
            }
            out.push_back(c);
            ++i;
        }

        // Kapanis bu satirda yok: devam satirini tuket.
        std::string line;
        if (!next_content_line(content, pos, line))
            return kQuoteUnterminated;
        ++line_no;
        if (has_nul(line))
            return kQuoteMalformed;
        buf = trim(line);
        i = 0;
        if (buf.empty())
            continue; // YAML'de bos satir deger icine newline katar; desteklenmiyor
        if (!no_space_on_next)
            pending_space = true;
    }
}

// R10-O01: Akis haritasi/dizisi parantez dengesi (tirnak disinda). Dengeli tek
// satirlik yapi 0 doner; cok satirli yapi pozitif kalir.
int flow_depth_of_line(const std::string &s) {
    int depth = 0;
    bool in_single = false;
    bool in_double = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (in_double) {
            if (c == '\\' && i + 1 < s.size()) {
                ++i;
                continue;
            }
            if (c == '"')
                in_double = false;
            continue;
        }
        if (in_single) {
            if (c == '\'') {
                if (i + 1 < s.size() && s[i + 1] == '\'') {
                    ++i;
                    continue;
                }
                in_single = false;
            }
            continue;
        }
        if (c == '"') {
            in_double = true;
        } else if (c == '\'') {
            in_single = true;
        } else if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            --depth;
        }
    }
    return depth;
}

// Cok satirli akis blogunun kalanini parantez dengesi kapanana kadar tuketir.
// Girinti yerine parantez dengesi izlenir. false: dosya sonunda denge kapanmadi.
bool consume_flow_block(const std::string &content, size_t &pos, size_t &line_no, int depth) {
    while (depth > 0) {
        std::string line;
        if (!next_content_line(content, pos, line))
            return false;
        ++line_no;
        depth += flow_depth_of_line(line);
    }
    return true;
}

bool parse_bool_scalar(const std::string &raw, bool &out) {
    std::string s = lower_ascii(trim(raw));
    if (s == "true" || s == "yes" || s == "on" || s == "1") {
        out = true;
        return true;
    }
    if (s == "false" || s == "no" || s == "off" || s == "0") {
        out = false;
        return true;
    }
    return false;
}

bool parse_size_scalar(const std::string &raw, size_t min_v, size_t max_v, size_t &out) {
    std::string s = trim(raw);
    if (s.empty())
        return false;
    unsigned long long acc = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c < '0' || c > '9')
            return false;
        acc = acc * 10 + (unsigned long long)(c - '0');
        if (acc > (unsigned long long)max_v)
            return false;
    }
    if (acc < (unsigned long long)min_v)
        return false;
    out = (size_t)acc;
    return true;
}

// PyYAML (YAML 1.1) bool kumesi: yalniz bu TAM dizeler bool'a cozulur.
// 'fAlSe'/'oFf' gibi karma harfler bool degil str'dir (bkz. normalize asagida).
bool is_yaml_bool_true_word(const std::string &s) {
    return s == "true" || s == "True" || s == "TRUE" || s == "yes" || s == "Yes" ||
           s == "YES" || s == "on" || s == "On" || s == "ON";
}

bool is_yaml_bool_false_word(const std::string &s) {
    return s == "false" || s == "False" || s == "FALSE" || s == "no" || s == "No" ||
           s == "NO" || s == "off" || s == "Off" || s == "OFF";
}

// Hermes approval/context.py::_normalize_approval_mode (v0.23.6) ile uyumlu:
//   bool False -> "off";  bool True -> "manual";
//   str.strip().lower() in {manual, smart, off} -> o deger; diger dize -> "manual".
// PyYAML tirnaksiz degeri once bool'a cozer (off/Off/OFF/no/No/NO/false/False/FALSE
// -> bool False; true/True/TRUE/yes/Yes/YES/on/On/ON -> bool True). Tirnakli deger
// HER ZAMAN str'dir: "false"/'FALSE'/"  false  " -> bilinmeyen dize -> Normal.
// Karma harf (fAlSe) bool degil str'dir; lower() sonucu gecerli mod degil -> Normal.
// Rasat ekleri: "normal" = manual, "yolo" = off (her iki tirnak turunde de).
// quote: 0 = YAML duz skaler, '"' / '\'' = YAML tirnakli skaler, 'e' = ortam
// degiskeni (YAML degil; eski davranis korunur).
bool normalize_approval_mode_value(const std::string &raw, char quote,
                                   std::string &canon_out,
                                   ApprovalMode &mode_out) {
    if (quote == 'e') {
        // Ortam degiskeni YAML degildir: eski (v0.0.4) davranis aynen korunur.
        std::string e = lower_ascii(trim(raw));
        if (e == "manual" || e == "normal" || e == "true") {
            canon_out = "manual";
            mode_out = ApprovalMode::Normal;
            return true;
        }
        if (e == "smart") {
            canon_out = "smart";
            mode_out = ApprovalMode::Normal;
            return true;
        }
        if (e == "off" || e == "false" || e == "yolo") {
            canon_out = "off";
            mode_out = ApprovalMode::Yolo;
            return true;
        }
        return false;
    }

    const std::string s = trim(raw);
    if (quote == 0) {
        // Duz skaler: once YAML 1.1 bool cozumlemesi (Hermes bool dali).
        if (is_yaml_bool_true_word(s)) {
            canon_out = "manual";
            mode_out = ApprovalMode::Normal;
            return true;
        }
        if (is_yaml_bool_false_word(s)) {
            canon_out = "off";
            mode_out = ApprovalMode::Yolo;
            return true;
        }
    }
    // Dize dali (Hermes str dali + Rasat ekleri). "false" BILEREK yoktur: tirnakli
    // veya karma harfli false Hermes'te "manual" olur.
    const std::string lower = lower_ascii(s);
    if (lower == "manual" || lower == "normal" || lower == "true") {
        canon_out = "manual";
        mode_out = ApprovalMode::Normal;
        return true;
    }
    if (lower == "smart") {
        canon_out = "smart";
        // Rasat'ta yardimci LLM siniflandirici yok: fail-closed Normal mod.
        mode_out = ApprovalMode::Normal;
        return true;
    }
    if (lower == "off" || lower == "yolo") {
        canon_out = "off";
        mode_out = ApprovalMode::Yolo;
        return true;
    }
    return false;
}

bool find_first_non_empty(const std::map<std::string, std::string> &m,
                          const char *const *keys,
                          size_t key_count,
                          std::string &val_out) {
    for (size_t i = 0; i < key_count; ++i) {
        std::map<std::string, std::string>::const_iterator it = m.find(keys[i]);
        if (it != m.end() && !it->second.empty()) {
            val_out = it->second;
            return true;
        }
    }
    return false;
}

// R15-O01: bir anahtar yolunun deger tirnak turu (0 = duz skaler, '"' / '\'').
char value_quote_of(const YamlMinDoc &doc, const std::string &key) {
    std::map<std::string, char>::const_iterator it = doc.value_quotes.find(key);
    return it == doc.value_quotes.end() ? (char)0 : it->second;
}

// R12-K01: anahtar yolu belgede goruldu mu (degeri null/~ veya bos olsa da)?
bool key_path_seen(const YamlMinDoc &doc, const std::string &key) {
    for (size_t i = 0; i < doc.keys_seen.size(); ++i) {
        if (doc.keys_seen[i] == key)
            return true;
    }
    return false;
}

// R12-K01: "key" eslemesi veya "key.*" alt yolu belgede goruldu mu?
bool key_path_block_seen(const YamlMinDoc &doc, const std::string &key) {
    const std::string prefix = key + ".";
    for (size_t i = 0; i < doc.keys_seen.size(); ++i) {
        const std::string &k = doc.keys_seen[i];
        if (k == key)
            return true;
        if (k.size() > prefix.size() && k.compare(0, prefix.size(), prefix) == 0)
            return true;
    }
    return false;
}

bool read_file_capped(const std::string &path, size_t max_bytes, std::string &data,
                      bool &too_large, std::string &err) {
    data.clear();
    too_large = false;
    err.clear();
#if defined(_WIN32)
    // v0.0.5: reparse denetimi (home_path_free_of_reparse) ile okuma arasindaki
    // TOCTOU penceresi daraltilir. Dosya tek handle uzerinden dogrulanip okunur:
    // arada config.yaml reparse noktasina/sert baga cevrilse bile reddedilir.
    const std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty()) {
        err = "config.yaml acilamadi";
        return false;
    }
    std::string rerr;
    if (!fs_read_file_checked(wpath, max_bytes, data, rerr, &too_large)) {
        if (too_large)
            err = "config.yaml boyut sinirini asiyor (> 1 MiB)";
        else
            err = "config.yaml okunamadi: " + rerr;
        return false;
    }
    return true;
#else
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (f == 0) {
        err = "config.yaml acilamadi";
        return false;
    }
    char buf[4096];
    for (;;) {
        size_t n = std::fread(buf, 1, sizeof buf, f);
        if (n > 0) {
            if (data.size() + n > max_bytes) {
                too_large = true;
                std::fclose(f);
                data.clear();
                err = "config.yaml boyut sinirini asiyor (> 1 MiB)";
                return false;
            }
            data.append(buf, n);
        }
        if (n < sizeof buf) {
            if (std::ferror(f)) {
                std::fclose(f);
                data.clear();
                err = "config.yaml okunurken G/C hatasi olustu";
                return false;
            }
            break;
        }
    }
    std::fclose(f);
    return true;
#endif
}

std::string join_home_file(const std::string &home_dir, const char *filename) {
    if (home_dir.empty())
        return std::string();
    char last = home_dir[home_dir.size() - 1];
    if (last == '\\' || last == '/')
        return home_dir + filename;
    return home_dir + "\\" + filename;
}

bool is_drive_root_path(const std::string &p) {
    // "X:\" veya "X:/" (tek basina surucu koku)
    return p.size() == 3 && p[1] == ':' && (p[2] == '\\' || p[2] == '/');
}

// ---------------------------------------------------------------------------
// R13-K01: onay modu icin kanonik satir dilbilgisi kapisi.
// yaml_min ayristiricisini yamalamak yerine, ondan BAGIMSIZ, satir satir elle
// yazilmis dar bir tarayicidir (regex yok). Tarayici kendi yol yiginiyla
// approvals -> mode ve kok approval_mode degerlerini de cikarir; extract
// asamasinda yaml_min'in urettigi degerlerle birebir karsilastirilir.
// Amac: ayristiricinin "temiz" karari ile guvenlik kararini birbirinden ayirmak.
// ---------------------------------------------------------------------------

const int kGateMaxIndentSpaces = 32; // en fazla 16 seviye

// Gorunmez/bicim degistiren/birlesen kod noktalari (degerlerde kabul edilmez).
bool gate_invisible_cp(unsigned cp) {
    if (cp == 0x00A0 || cp == 0x00AD)
        return true;
    if (cp >= 0x0300 && cp <= 0x036F)
        return true;
    if (cp >= 0x0483 && cp <= 0x0489)
        return true;
    if (cp >= 0x061C && cp <= 0x061C)
        return true;
    if (cp >= 0x115F && cp <= 0x1160)
        return true;
    if (cp >= 0x17B4 && cp <= 0x17B5)
        return true;
    if (cp >= 0x180B && cp <= 0x180E)
        return true;
    if (cp >= 0x2000 && cp <= 0x200F)
        return true;
    if (cp >= 0x2028 && cp <= 0x202F)
        return true;
    if (cp >= 0x205F && cp <= 0x206F)
        return true;
    if (cp == 0x3000 || cp == 0x3164)
        return true;
    if (cp >= 0xFE00 && cp <= 0xFE0F)
        return true;
    if (cp == 0xFEFF)
        return true;
    if (cp >= 0xFFF9 && cp <= 0xFFFB)
        return true;
    if (cp >= 0x1AB0 && cp <= 0x1AFF)
        return true;
    if (cp >= 0x1DC0 && cp <= 0x1DFF)
        return true;
    if (cp >= 0x20D0 && cp <= 0x20FF)
        return true;
    if (cp >= 0xFE20 && cp <= 0xFE2F)
        return true;
    if (cp >= 0xE0000 && cp <= 0xE01EF)
        return true;
    return false;
}

// Yazdirilabilir karakter kumesi: ASCII 0x20..0x7E (bosluk izinliyse) ya da
// gecerli UTF-8 >= U+00A0 ve gorunmez/bidi/birlesen olmayan kod noktasi.
bool gate_value_chars_ok(const std::string &s, std::string &why) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0x20) {
            ++i;
            continue;
        }
        if (c < 0x20 || c == 0x7F) {
            why = "degerde kontrol karakteri";
            return false;
        }
        if (c < 0x80) {
            ++i;
            continue;
        }
        unsigned cp = 0;
        size_t n = utf8_decode(s, i, cp);
        if (n == 0) {
            why = "degerde gecersiz UTF-8";
            return false;
        }
        if (cp < 0xA0 || gate_invisible_cp(cp)) {
            why = "degerde gorunmez/kontrol Unicode karakteri";
            return false;
        }
        i += n;
    }
    return true;
}

// Duz (tirnaksiz) skaler deger dilbilgisi.
bool gate_plain_value_ok(const std::string &v, std::string &why) {
    if (v.empty()) {
        why = "bos deger";
        return false;
    }
    const unsigned char c0 = (unsigned char)v[0];
    bool first_ok = (c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') ||
                    (c0 >= '0' && c0 <= '9') || c0 == '_' || c0 == '.' || c0 == '/' ||
                    c0 == '~' || c0 == '+' || c0 == '-';
    if (!first_ok) {
        why = "duz deger yasak bir gosterge ile basliyor";
        return false;
    }
    if (c0 == '-' && (v.size() == 1 || v[1] == ' ')) {
        why = "duz deger '-' tek basina veya ardindan bosluk";
        return false;
    }
    if (!gate_value_chars_ok(v, why))
        return false;
    if (v.find("  ") != std::string::npos) {
        why = "duz degerde ikili bosluk";
        return false;
    }
    if (v[v.size() - 1] == ':') {
        why = "duz deger ':' ile bitiyor";
        return false;
    }
    if (v.find(": ") != std::string::npos) {
        why = "duz degerde ': ' dizisi";
        return false;
    }
    if (v.find(" #") != std::string::npos) {
        why = "duz degerde ' #' dizisi";
        return false;
    }
    return true;
}

enum GateScalarResult {
    kGateScalarNone, // deger yok (yalniz yorum veya bosluk; anahtar alt esleme acar)
    kGateScalarOk,
    kGateScalarBad
};

// ":" ya da "-" sonrasindaki ham metni cozer. raw, ayiricidan SONRAKI metindir
// ve anahtar icin en az bir boslukla baslamalidir. quote_out: R15-O01, degerin
// tirnak turu (0 = duz skaler, '"' / '\'' = tirnakli).
GateScalarResult gate_parse_scalar(const std::string &raw, std::string &out, std::string &why,
                                   char &quote_out) {
    out.clear();
    quote_out = 0;
    if (raw.empty())
        return kGateScalarNone;
    if (raw[0] != ' ') {
        why = "anahtar/deger arasinda bosluk yok";
        return kGateScalarBad;
    }
    size_t i = 0;
    while (i < raw.size() && raw[i] == ' ')
        ++i;
    if (i >= raw.size()) {
        why = "deger yok";
        return kGateScalarBad;
    }
    if (raw[i] == '#')
        return kGateScalarNone;

    if (raw[i] == '"' || raw[i] == '\'') {
        const char q = raw[i];
        const size_t start = ++i;
        while (i < raw.size() && raw[i] != q) {
            if (raw[i] == '\\') {
                why = "tirnakli degerde kacis (ters bolu)";
                return kGateScalarBad;
            }
            ++i;
        }
        if (i >= raw.size()) {
            why = "kapanmamis tirnak";
            return kGateScalarBad;
        }
        std::string inner = raw.substr(start, i - start);
        if (!gate_value_chars_ok(inner, why))
            return kGateScalarBad;
        ++i; // kapanis tirnagi
        if (i < raw.size()) {
            if (raw[i] != ' ') {
                why = "tirnak sonrasi bosluk yok";
                return kGateScalarBad;
            }
            while (i < raw.size() && raw[i] == ' ')
                ++i;
            if (i >= raw.size()) {
                why = "tirnak sonrasi bosluk";
                return kGateScalarBad;
            }
            if (raw[i] != '#') {
                why = "tirnak sonrasi beklenmeyen metin";
                return kGateScalarBad;
            }
        }
        out = inner;
        quote_out = q;
        return kGateScalarOk;
    }

    // Duz skaler: ilk " #" dizisine kadar deger, kalani yorum.
    size_t end = raw.size();
    for (size_t j = i; j + 1 < raw.size(); ++j) {
        if (raw[j] == ' ' && raw[j + 1] == '#') {
            end = j;
            break;
        }
    }
    std::string v = raw.substr(i, end - i);
    if (end == raw.size() && !v.empty() && v[v.size() - 1] == ' ') {
        why = "duz deger sonda bosluk";
        return kGateScalarBad;
    }
    while (!v.empty() && v[v.size() - 1] == ' ')
        v.erase(v.size() - 1);
    if (!gate_plain_value_ok(v, why))
        return kGateScalarBad;
    out = v;
    return kGateScalarOk;
}

// Tirnaksiz, [A-Za-z_][A-Za-z0-9_-]* anahtar + ':' ayirici.
bool gate_parse_key(const std::string &r, std::string &key, std::string &tail, std::string &why) {
    const unsigned char c0 = (unsigned char)r[0];
    if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') || c0 == '_')) {
        why = "anahtar adi gecersiz karakterle basliyor";
        return false;
    }
    size_t i = 1;
    while (i < r.size()) {
        const char c = r[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                  c == '_' || c == '-';
        if (!ok)
            break;
        ++i;
    }
    if (i >= r.size() || r[i] != ':') {
        why = "anahtar ':' ile ayrilmamis (tirnaksiz, [A-Za-z_][A-Za-z0-9_-]*)";
        return false;
    }
    key = r.substr(0, i);
    tail = r.substr(i + 1);
    return true;
}

struct GateFrame {
    int indent;
    bool seq;     // bu seviye blok listesi mi
    bool pending; // bu seviyede alt icerik bekleniyor (blok acan anahtar)
    // R14-U02: liste, anahtarla AYNI girintide basladi (items:\n- a). PyYAML'da bu
    // gecici bir durumdur: ayni girintide gelen anahtar listeyi bitirip eslemeyi
    // surdurur; cerceve kalici olarak "seq" kalmaz.
    bool same_indent_seq;
    GateFrame() : indent(0), seq(false), pending(false), same_indent_seq(false) {}
};

struct GateState {
    std::vector<GateFrame> frames;
    std::vector<std::string> keys;
    std::set<std::string> paths;
    bool content_seen;
    bool doc_start_seen;
    bool has_approvals_mode;
    std::string approvals_mode;
    char approvals_mode_quote;
    bool has_root_approval_mode;
    std::string root_approval_mode;
    char root_approval_mode_quote;
    GateState() : content_seen(false), doc_start_seen(false), has_approvals_mode(false),
                  approvals_mode_quote(0), has_root_approval_mode(false),
                  root_approval_mode_quote(0) {
        GateFrame root;
        frames.push_back(root);
        keys.push_back(std::string());
    }
};

bool gate_fail(std::string &err, const std::string &msg) {
    err = msg;
    return false;
}

bool gate_feed_line(GateState &st, const std::string &line, std::string &err) {
    size_t sp = 0;
    while (sp < line.size() && line[sp] == ' ')
        ++sp;
    if (sp == line.size())
        return true; // bos satir (yalniz bosluk)
    const std::string r = line.substr(sp);
    if (r[0] == '#')
        return true; // yorum satiri

    if (sp % 2 != 0)
        return gate_fail(err, "girinti 2'nin kati degil");
    if (sp > (size_t)kGateMaxIndentSpaces)
        return gate_fail(err, "girinti izin verilenden derin");
    const int indent = (int)sp;

    // Belge baslangic isareti: yalniz ilk icerikten once ve tekil.
    if (r.size() >= 3 && r[0] == '-' && r[1] == '-' && r[2] == '-') {
        if (indent != 0)
            return gate_fail(err, "'---' belge isareti girintili olamaz");
        const std::string rest = r.substr(3);
        bool marker_ok = false;
        if (rest.empty()) {
            marker_ok = true;
        } else if (rest[0] == ' ') {
            size_t k = 0;
            while (k < rest.size() && rest[k] == ' ')
                ++k;
            if (k == rest.size() || rest[k] == '#')
                marker_ok = true;
        }
        if (!marker_ok)
            return gate_fail(err, "'---' sonrasinda beklenmeyen icerik");
        if (st.doc_start_seen || st.content_seen)
            return gate_fail(err, "ikinci '---' (coklu belge)");
        st.doc_start_seen = true;
        return true;
    }

    const bool is_list = (r[0] == '-' && (r.size() == 1 || r[1] == ' '));
    std::string key;
    std::string value;
    char value_quote = 0;
    bool is_block = false;
    {
        std::string why;
        if (is_list) {
            if (gate_parse_scalar(" " + r.substr(1), value, why, value_quote) != kGateScalarOk) {
                if (why.empty())
                    why = "liste ogesi degeri gecersiz";
                return gate_fail(err, why);
            }
        } else {
            std::string tail;
            if (!gate_parse_key(r, key, tail, why))
                return gate_fail(err, why);
            const GateScalarResult vr = gate_parse_scalar(tail, value, why, value_quote);
            if (vr == kGateScalarBad)
                return gate_fail(err, why);
            is_block = (vr == kGateScalarNone);
        }
    }

    st.content_seen = true;

    // --- yapi: seviye ac/kapat ---
    bool opened_child = false;
    while (st.frames.size() > 1 && st.frames.back().indent > indent)
        st.frames.pop_back();
    if (st.frames.back().indent < indent) {
        if (!st.frames.back().pending)
            return gate_fail(err, "beklenmeyen girinti artisi (degerli anahtardan sonra alt satir)");
        if (indent != st.frames.back().indent + 2)
            return gate_fail(err, "alt seviye tam +2 girintili degil");
        st.frames.back().pending = false;
        GateFrame child;
        child.indent = indent;
        st.frames.push_back(child);
        opened_child = true;
    } else if (st.frames.back().indent != indent) {
        return gate_fail(err, "girinti acik bir seviyeye donmuyor");
    }

    GateFrame &cur = st.frames.back();
    if (cur.pending) {
        if (!is_list)
            return gate_fail(err, "alt esleme acan anahtardan sonra ilk icerik +2 girintili olmali");
        cur.pending = false;
        cur.seq = true;
        // R14-U02: liste anahtarla AYNI girintide basladiysa (PyYAML'in izin verdigi
        // `items:\n- a` bicimi) bu gecici bir durumdur; ayni girintide gelen anahtar
        // listeyi bitirir ve esleme surer. Kalici "seq" yalniz +2 girintili
        // (alt cerceve) liste icin gecerlidir.
        cur.same_indent_seq = true;
    } else if (cur.seq) {
        if (!is_list) {
            if (!cur.same_indent_seq)
                return gate_fail(err, "liste seviyesinde anahtar olamaz");
            cur.seq = false;
            cur.same_indent_seq = false;
        }
    } else if (is_list && !opened_child) {
        return gate_fail(err, "esleme seviyesinde liste ogesi olamaz");
    }
    if (opened_child && is_list)
        cur.seq = true;

    if (is_list)
        return true;

    // --- anahtar: yol yigini, yinelenme ve deger cikarimi ---
    const int depth = indent / 2;
    if ((int)st.keys.size() <= depth)
        st.keys.resize((size_t)depth + 1);
    st.keys[(size_t)depth] = key;
    std::string path;
    for (int i = 0; i <= depth; ++i) {
        if (i != 0)
            path += '.';
        path += st.keys[(size_t)i];
    }
    if (!st.paths.insert(path).second)
        return gate_fail(err, "yinelenen anahtar '" + shorten_key(path) + "'");
    if (!is_block) {
        if (path == "approvals.mode") {
            st.has_approvals_mode = true;
            st.approvals_mode = value;
            st.approvals_mode_quote = value_quote;
        } else if (path == "approval_mode") {
            st.has_root_approval_mode = true;
            st.root_approval_mode = value;
            st.root_approval_mode_quote = value_quote;
        }
    } else {
        cur.pending = true;
    }
    return true;
}

} // namespace

ApprovalGateResult scan_approval_gate(const std::string &content) {
    ApprovalGateResult res;
    res.ok = false;
    std::string s = content;

    // Bastaki tek UTF-8 BOM atilir; baska yerde U+FEFF yok.
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
        (unsigned char)s[2] == 0xBF) {
        s.erase(0, 3);
    }
    if (s.find("\xEF\xBB\xBF") != std::string::npos) {
        res.error = "metin icinde U+FEFF (BOM) var";
        return res;
    }
    // Dosyanin hicbir yerinde sekme yok.
    if (s.find('\t') != std::string::npos) {
        res.error = "dosyada sekme (TAB) var";
        return res;
    }
    // Satir sonlari ya tamamen LF ya tamamen CRLF; tek basina CR yok.
    bool seen_crlf = false;
    bool seen_lf = false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') {
                seen_crlf = true;
                ++i;
            } else {
                res.error = "tek basina CR satir sonu";
                return res;
            }
        } else if (s[i] == '\n') {
            seen_lf = true;
        }
    }
    if (seen_crlf && seen_lf) {
        res.error = "karisik LF/CRLF satir sonu";
        return res;
    }
    // r14-K01: BELGENIN TAMAMI (yorumlar dahil) tek karakter taramasindan gecer.
    // PyYAML U+0085 NEL, U+2028 LS ve U+2029 PS'yi satir sonu sayar; kapi ve
    // yaml_min yalniz '\n' ile boldugu icin bunlar yorumun "icinde" kalip gercek
    // YAML satirlarini gizleyebilir. Ayrica PyYAML'in reddettigi kontrol
    // karakterleri ve gecersiz UTF-8 de kapiyi kapatir. '\r' / '\n' yukarida
    // dogrulandi; diger her <0x20, 0x7F, C1 (U+0080..U+009F), gorunmez/bidi
    // kod noktasi ve U+FFFE/U+FFFF reddedilir.
    {
        size_t line_no = 1;
        size_t i = 0;
        while (i < s.size()) {
            const unsigned char c = (unsigned char)s[i];
            if (c == '\n') {
                ++line_no;
                ++i;
                continue;
            }
            if (c == '\r') {
                ++i;
                continue;
            }
            if (c < 0x20 || c == 0x7F) {
                res.error_line = line_no;
                res.error = line_prefix(line_no) + "kontrol karakteri (yorum dahil)";
                return res;
            }
            if (c < 0x80) {
                ++i;
                continue;
            }
            unsigned cp = 0;
            const size_t n = utf8_decode(s, i, cp);
            if (n == 0) {
                res.error_line = line_no;
                res.error = line_prefix(line_no) + "gecersiz UTF-8 (yorum dahil)";
                return res;
            }
            if (cp < 0xA0 || gate_invisible_cp(cp) || cp == 0xFFFE || cp == 0xFFFF) {
                res.error_line = line_no;
                res.error = line_prefix(line_no) +
                            "satir sonu/gorunmez/kontrol Unicode karakteri (yorum dahil)";
                return res;
            }
            i += n;
        }
    }

    GateState st;
    std::string err;
    size_t line_no = 0;
    size_t pos = 0;
    for (;;) {
        const size_t nl = s.find('\n', pos);
        std::string line = (nl == std::string::npos) ? s.substr(pos) : s.substr(pos, nl - pos);
        if (!line.empty() && line[line.size() - 1] == '\r')
            line.erase(line.size() - 1);
        ++line_no;
        if (!gate_feed_line(st, line, err)) {
            res.error_line = line_no;
            res.error = line_prefix(line_no) + err;
            return res;
        }
        if (nl == std::string::npos)
            break;
        pos = nl + 1;
    }

    res.ok = true;
    res.has_approvals_mode = st.has_approvals_mode;
    res.approvals_mode = st.approvals_mode;
    res.approvals_mode_quote = st.approvals_mode_quote;
    res.has_root_approval_mode = st.has_root_approval_mode;
    res.root_approval_mode = st.root_approval_mode;
    res.root_approval_mode_quote = st.root_approval_mode_quote;
    return res;
}

bool home_path_free_of_reparse(const std::string &home_dir, const std::string &path,
                               std::string &reason) {
    reason.clear();
    if (home_dir.empty() || path.empty()) {
        reason = L("path is empty for the reparse check", "reparse denetimi icin yol bos");
        return false;
    }
    std::wstring home_w = wide_from_utf8(home_dir);
    std::wstring path_w = wide_from_utf8(path);
    if (home_w.empty() || path_w.empty()) {
        reason = L("path could not be converted to UTF-16 for the reparse check", "reparse denetimi icin yol UTF-16'ya cevrilemedi");
        return false;
    }
    bool reparse = false;
    std::string ferr;
    if (is_drive_root_path(home_dir)) {
        // Surucu kokunde "aradaki bilesen" kavrami yok: dosyanin kendisi denetlenir.
        FsPathFlags flags;
        if (!fs_check_reparse(path_w, flags, ferr)) {
            reason = ferr.empty() ? std::string(L("reparse check could not be performed", L("reparse check could not be performed", "reparse denetimi yapilamadi"))) : ferr;
            return false;
        }
        reparse = flags.target_reparse || flags.ancestor_reparse;
    } else if (!fs_check_reparse_between(home_w, path_w, reparse, ferr)) {
        reason = ferr.empty() ? std::string(L("reparse check could not be performed", L("reparse check could not be performed", "reparse denetimi yapilamadi"))) : ferr;
        return false;
    }
    if (reparse) {
        reason = L("path contains a reparse point (junction/symlink); not read (fail-closed)", "yol uzerinde reparse noktasi (junction/symlink) var; okunmadi (fail-closed)");
        return false;
    }
    return true;
}

bool is_trusted_home_dir(const std::string &home_dir, std::string &reason_out) {
    // R15: tek uygulama yaml_min.h::detail::trusted_home_dir_check'tedir;
    // memory_tool.cpp::is_trusted_memory_home de ayni islevi cagirir.
    return detail::trusted_home_dir_check(home_dir, reason_out);
}

void parse_yaml_min(const std::string &content, YamlMinDoc &out) {
    out.values.clear();
    out.keys_seen.clear();
    out.notes.clear();
    out.value_quotes.clear();
    out.syntax_error = false;
    out.security_clean = true;
    // R13-K01: kanonik satir dilbilgisi kapisi (ayristirmadan bagimsiz).
    out.approval_gate = scan_approval_gate(content);

    size_t pos = 0;
    if (content.size() >= 3 && (unsigned char)content[0] == 0xEF &&
        (unsigned char)content[1] == 0xBB && (unsigned char)content[2] == 0xBF) {
        pos = 3;
    }

    std::vector<IndentFrame> stack;
    std::set<std::string> seen_keys; // R11-U03: yinelenen anahtar denetimi (tam anahtar yolu)
    int skip_block_indent = -1;
    int root_indent = -1; // R12-K01: kok seviye esleme girintisi (ilk icerikle sabitlenir)
    size_t line_no = 0;
    bool seen_content = false;

    while (pos < content.size()) {
        ++line_no;
        size_t nl = content.find('\n', pos);
        std::string raw_line;
        if (nl == std::string::npos) {
            raw_line = content.substr(pos);
            pos = content.size();
        } else {
            raw_line = content.substr(pos, nl - pos);
            pos = nl + 1;
        }
        if (!raw_line.empty() && raw_line[raw_line.size() - 1] == '\r')
            raw_line.erase(raw_line.size() - 1);

        // Tek basina CR ile ayrilmis nadir satirlar veya satir ici NUL:
        if (has_nul(raw_line)) {
            note_untrusted(out, line_prefix(line_no) + "NUL bayti iceren satir atlandi");
            continue;
        }
        // R12-K01: satir ortasinda CR (YAML'de satir sonu sayilir) varsa satirin
        // gercek anlami ayristiricinin gordugu metinden farklidir; fail-closed.
        if (raw_line.find('\r') != std::string::npos) {
            note_untrusted(out, line_prefix(line_no) +
                                    "satir ortasinda CR var (YAML satir sonu); belge guvenilmez sayildi");
            out.syntax_error = true;
            continue;
        }

        // Girinti sayimi (yalniz bosluk).
        int indent = 0;
        bool tab_indent = false;
        while ((size_t)indent < raw_line.size()) {
            char c = raw_line[(size_t)indent];
            if (c == ' ') {
                ++indent;
            } else if (c == '\t') {
                tab_indent = true;
                break;
            } else {
                break;
            }
        }

        std::string rest = raw_line.substr((size_t)indent);
        std::string trimmed = trim(rest);

        // Bos satir veya tam satir yorum:
        if (trimmed.empty() || trimmed[0] == '#')
            continue;

        if (tab_indent) {
            if (skip_block_indent >= 0)
                continue;
            note_untrusted(out, line_prefix(line_no) + "tab girintisi desteklenmiyor; satir atlandi");
            // R10-O01: sekme girintisi YAML'de yapisal hatadir; belge guvenilmez sayilir.
            out.syntax_error = true;
            continue;
        }

        // Aktif atlama blogu (cok satirli skaler |/> veya desteklenmeyen blok alt satirlari):
        if (skip_block_indent >= 0) {
            if (indent > skip_block_indent)
                continue;
            skip_block_indent = -1;
        }

        // Belge ayiricilari (--- / ...):
        // R12-K01: '---' isaretinden sonra ayni satirda bosluk/yorum disinda
        // herhangi bir icerik (|, >, &a, !str, skaler, {, [) varsa belge temiz
        // degildir; boyle bir satir kok blok skaleri/skaleri baslatir ve gercek
        // YAML'da alt satirlar esleme olarak okunmaz.
        if (indent == 0 && (trimmed == "---" || starts_with(trimmed, "--- ") ||
                            starts_with(trimmed, "---\t"))) {
            const std::string after_marker = trim(trimmed.substr(3));
            if (!after_marker.empty() && after_marker[0] != '#') {
                note_untrusted(out, line_prefix(line_no) +
                                        "belge baslangic isaretinden ('---') sonra ayni satirda "
                                        "icerik var; belge guvenilmez sayildi");
                out.syntax_error = true;
                break;
            }
            if (seen_content) {
                note_untrusted(out, line_prefix(line_no) +
                                        "coklu YAML belgesi desteklenmiyor; ilk belge kullanildi");
                break;
            }
            continue;
        }
        if (indent == 0 && (trimmed == "..." || starts_with(trimmed, "... ") ||
                            starts_with(trimmed, "...\t"))) {
            note_untrusted(out, line_prefix(line_no) +
                                    "belge sonu isareti ('...') desteklenmiyor; belge guvenilmez sayildi");
            out.syntax_error = true;
            break;
        }

        seen_content = true;

        // Blok dizisi ogesi (- ...): desteklenmeyen YAML -> alt satirlariyla atla.
        if (rest == "-" || starts_with(rest, "- ") || starts_with(rest, "-\t")) {
            note_untrusted(out, line_prefix(line_no) + "blok dizisi ('-') desteklenmiyor; atlandi");
            skip_block_indent = indent;
            continue;
        }

        // Yigini mevcut girintiye indir.
        while (!stack.empty() && stack.back().indent >= indent)
            stack.pop_back();

        // R12-K01: her esleme duzeyi icin beklenen girinti izlenir. Skaler degerli
        // bir anahtardan sonra DAHA derin girintili satir alt esleme acamaz ve
        // kardesler arasi tutarsiz girinti gecersiz YAML'dir (PyYAML
        // ScannerError: "mapping values are not allowed here"). Ikisi de fail-closed.
        if (stack.empty()) {
            if (root_indent < 0) {
                root_indent = indent;
            } else if (indent != root_indent) {
                note_untrusted(out, line_prefix(line_no) + "tutarsiz girinti (kok seviyede " +
                                        int_str(root_indent) + " bosluk bekleniyordu); satir atlandi");
                out.syntax_error = true;
                skip_block_indent = indent;
                continue;
            }
        } else {
            IndentFrame &parent = stack.back();
            if (parent.child_indent < 0) {
                parent.child_indent = indent;
            } else if (indent != parent.child_indent) {
                note_untrusted(out, line_prefix(line_no) + "tutarsiz/gecersiz girinti ('" +
                                        shorten_key(parent.key) + "' blogunda " +
                                        int_str(parent.child_indent) +
                                        " bosluk bekleniyordu); satir atlandi");
                out.syntax_error = true;
                skip_block_indent = indent;
                continue;
            }
        }

        size_t colon = find_mapping_colon(rest);
        if (colon == std::string::npos) {
            note_untrusted(out, line_prefix(line_no) + "anahtar: deger biciminde olmayan satir atlandi");
            continue;
        }

        std::string key;
        if (!parse_key_name(rest.substr(0, colon), key)) {
            note_untrusted(out, line_prefix(line_no) + "gecersiz anahtar atlandi");
            continue;
        }
        if (key == "<<") {
            note_untrusted(out, line_prefix(line_no) + "YAML merge ('<<') desteklenmiyor; atlandi");
            continue;
        }
        {
            // R12-K01: anahtar adi bilinen-iyi kumesinde degilse belge guvenilmez.
            std::string why;
            if (!key_name_trusted(key, why)) {
                note_untrusted(out, line_prefix(line_no) + why + "; satir atlandi");
                skip_block_indent = indent;
                continue;
            }
        }

        std::string after_colon = trim(rest.substr(colon + 1));

        // Deger yoksa veya yalniz yorumsa -> ic ice map baslangici.
        if (after_colon.empty() || after_colon[0] == '#') {
            if (stack.size() >= kMaxNestDepth) {
                note_untrusted(out, line_prefix(line_no) + "ic ice derinlik siniri asildi; alt blok atlandi");
                skip_block_indent = indent;
                continue;
            }
            const std::string block_key = build_dotted_key(stack, key);
            note_key_seen(out, seen_keys, line_no, block_key);
            IndentFrame f;
            f.indent = indent;
            f.key = key;
            stack.push_back(f);
            continue;
        }

        std::string full_key = build_dotted_key(stack, key);

        // Anchor (&name), alias (*name), tag (!tag): desteklenmiyor.
        if (after_colon[0] == '&') {
            note_untrusted(out, line_prefix(line_no) + "YAML anchor ('&') desteklenmiyor; atlandi");
            skip_block_indent = indent;
            continue;
        }
        if (after_colon[0] == '*') {
            note_untrusted(out, line_prefix(line_no) + "YAML alias ('*') desteklenmiyor; atlandi");
            continue;
        }
        if (after_colon[0] == '!') {
            note_untrusted(out, line_prefix(line_no) + "YAML etiketi ('!') desteklenmiyor; atlandi");
            continue;
        }

        // Cok satirli blok skaler (|, |-, |+, >, >-, >+):
        if (is_block_scalar_header(after_colon)) {
            note_untrusted(out, line_prefix(line_no) + "cok satirli YAML blogu desteklenmiyor; atlandi");
            skip_block_indent = indent;
            continue;
        }

        // R11-K01: degerin herhangi bir yerinde (tirnak disinda) akis koleksiyonu
        // gostergesi varsa belge "basit ve temiz" sayilmaz. Not burada degil,
        // extract_trusted_yaml_config ozetinde dusulur (Hermes uyumlu tek
        // satirlik {k: v} haritalari gurultu uretmesin).
        if (has_flow_indicator_outside_quotes(trim(strip_unquoted_comment(after_colon))))
            out.security_clean = false;

        // Akis dizisi ([...]): desteklenmiyor. Cok satirli akista parantez dengesi
        // kapanana kadar devam satirlari tuketilir (girinti yerine denge izlenir).
        if (after_colon[0] == '[') {
            note_untrusted(out, line_prefix(line_no) + "akis dizisi ('[...] ') desteklenmiyor; atlandi");
            std::string cleaned = trim(strip_unquoted_comment(after_colon));
            int depth = flow_depth_of_line(cleaned);
            if (depth > 0) {
                if (!consume_flow_block(content, pos, line_no, depth)) {
                    note_untrusted(out, line_prefix(line_no) +
                                            "kapanmamis akis dizisi; dosyanin geri kalani guvenilmez sayildi");
                    out.syntax_error = true;
                    break;
                }
            } else if (depth < 0) {
                note_untrusted(out, line_prefix(line_no) + "dengesiz akis dizisi kapanisi; belge guvenilmez sayildi");
                out.syntax_error = true;
            }
            continue;
        }

        // Akis haritasi ({...}): tek satirlik basit {k: v} desteklenir, karmasik olan atlanir.
        // Cok satirli akis haritasinda ic satirlar anahtar olarak OKUNMAZ; parantez
        // dengesi kapanana kadar atlanir.
        if (after_colon[0] == '{') {
            if (!parse_simple_inline_map(after_colon, full_key, line_no, out, seen_keys)) {
                note_untrusted(out, line_prefix(line_no) + "karmasik/cok satirli akis haritasi desteklenmiyor; atlandi");
                std::string cleaned = trim(strip_unquoted_comment(after_colon));
                int depth = flow_depth_of_line(cleaned);
                if (depth > 0) {
                    if (!consume_flow_block(content, pos, line_no, depth)) {
                        note_untrusted(out, line_prefix(line_no) +
                                                "kapanmamis akis haritasi; dosyanin geri kalani guvenilmez sayildi");
                        out.syntax_error = true;
                        break;
                    }
                } else if (depth < 0) {
                    note_untrusted(out, line_prefix(line_no) + "dengesiz akis haritasi kapanisi; belge guvenilmez sayildi");
                    out.syntax_error = true;
                }
            }
            continue;
        }

        // Tirnakli skalerler: ayni satirda kapanmiyorsa kapanis tirnagina kadar devam
        // satirlari tuketilir; kapanis yoksa dosyanin geri kalani guvenilmez sayilir.
        if (after_colon[0] == '"' || after_colon[0] == '\'') {
            const char quote = after_colon[0];
            const char *unterminated_msg =
                (quote == '"') ? "kapanmamis cift tirnakli deger; dosyanin geri kalani guvenilmez sayildi"
                               : "kapanmamis tek tirnakli deger; dosyanin geri kalani guvenilmez sayildi";
            const char *malformed_msg =
                (quote == '"') ? "bozuk cift tirnakli deger atlandi" : "bozuk tek tirnakli deger atlandi";
            std::string parsed;
            bool same_line = (quote == '"') ? parse_double_quoted(after_colon, parsed)
                                            : parse_single_quoted(after_colon, parsed);
            if (same_line) {
                set_value(out, seen_keys, line_no, full_key, parsed, quote);
                continue;
            }
            const size_t scan_start_line = line_no;
            QuotedScanResult scan = scan_quoted_scalar(quote, after_colon, content, pos, line_no, parsed);
            if (scan == kQuoteOk) {
                if (line_no != scan_start_line) {
                    // R11-K01: cok satirli tirnakli skaler belgeyi basit YAML
                    // olmaktan cikarir (onay modu config.yaml'dan uygulanmaz).
                    note_untrusted(out, line_prefix(scan_start_line) +
                                            "cok satirli tirnakli skaler tek satira katlandi");
                }
                set_value(out, seen_keys, line_no, full_key, parsed, quote);
                continue;
            }
            note_untrusted(out, line_prefix(line_no) +
                                    ((scan == kQuoteUnterminated) ? unterminated_msg : malformed_msg));
            out.syntax_error = true;
            if (scan == kQuoteUnterminated)
                break; // kalan satirlar guvenilmez: ayristirma durur
            continue;
        }

        // Tirnaksiz skaler: satir ici yorumu kes ve trim et.
        // R12-K01: degeri null/~ olan anahtar da seen_keys'e kaydedilir; ayni
        // anahtar daha once gorulduyse yinelenme notu dusulur (onceki deger
        // silinir; gercek YAML'da son deger null kazanir) ve belge guvenilmez olur.
        std::string unquoted = trim(strip_unquoted_comment(after_colon, true));
        if (unquoted.empty() || is_yaml_null_literal(unquoted)) {
            if (note_key_seen(out, seen_keys, line_no, full_key)) {
                out.values.erase(full_key);
                out.value_quotes.erase(full_key);
            }
            continue;
        }
        set_value(out, seen_keys, line_no, full_key, unquoted);
    }

    // R11-K01 yapisal emniyet kemeri: ayristirma sirasinda herhangi bir not
    // dusulduyse belge "basit ve temiz" sayilmaz. Gelecekte eklenecek yeni bir
    // desteklenmeyen yapi yalniz not dusse bile onay modu otomatik kapanir.
    if (!out.notes.empty())
        out.security_clean = false;
}

TrustedYamlConfig extract_trusted_yaml_config(const YamlMinDoc &doc) {
    TrustedYamlConfig cfg;
    cfg.notes = doc.notes;

    // 1. Model adi: model.default > model.model > model.name > model
    {
        static const char *const kModelKeys[] = {"model.default", "model.model", "model.name", "model"};
        std::string v;
        if (find_first_non_empty(doc.values, kModelKeys, 4, v)) {
            if (has_control_char(v) || has_nul(v)) {
                add_note(cfg.notes, "config.yaml: model degeri kontrol karakteri iceriyor; yok sayildi");
            } else {
                cfg.has_model = true;
                cfg.model = v;
            }
        }
    }

    // 2. Saglayici: model.provider > provider
    {
        static const char *const kProviderKeys[] = {"model.provider", "provider"};
        std::string v;
        if (find_first_non_empty(doc.values, kProviderKeys, 2, v)) {
            if (has_control_char(v) || has_nul(v)) {
                add_note(cfg.notes, "config.yaml: provider degeri kontrol karakteri iceriyor; yok sayildi");
            } else {
                cfg.has_provider = true;
                cfg.provider = v;
            }
        }
    }

    // 3. Base URL: model.base_url > model.api_base > base_url > api_base
    {
        static const char *const kBaseUrlKeys[] = {"model.base_url", "model.api_base", "base_url", "api_base"};
        std::string v;
        if (find_first_non_empty(doc.values, kBaseUrlKeys, 4, v)) {
            if (!is_ascii_https_url_safe(v)) {
                add_note(cfg.notes, "config.yaml: base_url yalniz guvenli https:// ASCII URL olabilir; yok sayildi");
            } else {
                cfg.has_base_url = true;
                cfg.base_url = v;
            }
        }
    }

    // 4. Onay modu: approvals.mode > approval_mode (fail-closed)
    // R10-O01: Ayristirmada herhangi bir yapisal/sozdizimi hatasi (kapanmamis tirnak,
    // dengesiz akis parantezi, sekme girintisi) varsa belge guvenilmezdir ve
    // guvenlik-kritik onay modu config.yaml'dan UYGULANMAZ (Normal kalir).
    // R11-K01: ayni sekilde belge "basit ve temiz" degilse (anchor/alias, etiket,
    // merge, herhangi bir akis koleksiyonu, blok skaler, cok satirli tirnakli
    // skaler, sekme girintisi, yinelenen anahtar veya taninmayan satir) onay modu
    // config.yaml'dan uygulanmaz. Bu beyaz liste, bilinen 5 bypass'i ve benzeri
    // gelecek ayristirma bosluklarini yapisal olarak kapatir.
    // Ortam/.env onceligi resolve_approval_precedence icinde aynen surer.
    if (doc.syntax_error) {
        cfg.has_approval_mode = false;
        cfg.approval_mode_raw.clear();
        cfg.approval_mode = ApprovalMode::Normal;
        add_note(cfg.notes,
                 "config.yaml: sozdizimi/yapi hatasi; guvenlik icin approvals.mode "
                 "config.yaml'dan uygulanmadi (normal mod)");
    } else if (!doc.security_clean) {
        cfg.has_approval_mode = false;
        cfg.approval_mode_raw.clear();
        cfg.approval_mode = ApprovalMode::Normal;
        add_note(cfg.notes,
                 "config.yaml: belge basit/temiz YAML degil (anchor/alias, akis, blok "
                 "skaler, cok satirli skaler, yinelenen anahtar veya taninmayan satir); "
                 "guvenlik icin approvals.mode config.yaml'dan uygulanmadi (normal mod)");
    } else {
        // R13-K01: Onay modu icin A ve B ZORUNLUDUR.
        //  A) BELGE KAPISI: kanonik satir dilbilgisi (scan_approval_gate) gecmeli.
        //  B) IKI AYRISTIRICI UZLASISI: kapinin kendi yol yiginiyla cikardigi
        //     approvals.mode / approval_mode degerleri yaml_min'in urettigi
        //     degerlerle karakter karakter ayni olmali. Bir tarafta olup digerinde
        //     olmamasi da uzlasmamadir. Ikisi birden varsa ve farkliysa uygulanmaz.
        // Bu iki kosul, security_clean bulussal beyaz listesinden BAGIMSIZDIR;
        // security_clean ek savunma katmani olarak yukarida aynen korunur.
        std::map<std::string, std::string>::const_iterator am_it = doc.values.find("approvals.mode");
        std::map<std::string, std::string>::const_iterator root_it = doc.values.find("approval_mode");
        const bool ym_has_am = (am_it != doc.values.end() && !am_it->second.empty());
        const bool ym_has_root = (root_it != doc.values.end() && !root_it->second.empty());
        const bool approval_candidate =
            ym_has_am || ym_has_root || key_path_block_seen(doc, "approvals") ||
            key_path_seen(doc, "approval_mode");

        std::string gate_err;
        if (approval_candidate) {
            const ApprovalGateResult &gate = doc.approval_gate;
            if (!gate.ok) {
                gate_err = gate.error.empty() ? std::string("belge kanonik satir dilbilgisine uymuyor")
                                              : gate.error;
            } else if (gate.has_approvals_mode != ym_has_am) {
                gate_err = "iki ayristirici approvals.mode varligi konusunda uzlasmadi";
            } else if (gate.has_root_approval_mode != ym_has_root) {
                gate_err = "iki ayristirici approval_mode varligi konusunda uzlasmadi";
            } else if (ym_has_am && gate.approvals_mode != am_it->second) {
                gate_err = "approvals.mode degerleri iki ayristiricida farkli";
            } else if (ym_has_root && gate.root_approval_mode != root_it->second) {
                gate_err = "approval_mode degerleri iki ayristiricida farkli";
            } else if (ym_has_am && gate.approvals_mode_quote != value_quote_of(doc, "approvals.mode")) {
                gate_err = "approvals.mode tirnak turleri iki ayristiricida farkli";
            } else if (ym_has_root &&
                       gate.root_approval_mode_quote != value_quote_of(doc, "approval_mode")) {
                gate_err = "approval_mode tirnak turleri iki ayristiricida farkli";
            } else if (ym_has_am && ym_has_root &&
                       (am_it->second != root_it->second ||
                        value_quote_of(doc, "approvals.mode") != value_quote_of(doc, "approval_mode"))) {
                // r16-U01: ayni metin farkli tirnak turuyle farkli anlam tasir
                // (tirnaksiz false = off, "false" = manual): celiski sayilir.
                gate_err = "approvals.mode ve approval_mode birbiriyle celisiyor";
            }
        }

        // R12-K01: "approvals" bloğu belgede varsa YALNIZ approvals.mode gecerlidir.
        // Gercek YAML/Hermes'te blok varsa mode eksik/bos oldugunda "manual" (Normal)
        // gecerlidir; Rasat'a ozgu "approval_mode" alanina DUSULMEZ (aksi halde
        // `approvals:\n  mode: ""\napproval_mode: off` sessizce YOLO acardi).
        static const char *const kApprovalKeys[] = {"approvals.mode", "approval_mode"};
        std::string v;

        if (!gate_err.empty()) {
            cfg.has_approval_mode = false;
            cfg.approval_mode_raw.clear();
            cfg.approval_mode = ApprovalMode::Normal;
            gate_err = localize_yaml_note(gate_err);
            add_note(cfg.notes, "config.yaml: " + gate_err +
                                    "; guvenlik icin approvals.mode config.yaml'dan "
                                    "uygulanmadi (normal mod)");
        } else if (key_path_block_seen(doc, "approvals")) {
            // R12-K01: "approvals" bloğu belgede varsa YALNIZ approvals.mode gecerlidir.
            std::map<std::string, std::string>::const_iterator it = doc.values.find("approvals.mode");
            if (it == doc.values.end() || it->second.empty()) {
                cfg.approval_mode = ApprovalMode::Normal;
                add_note(cfg.notes,
                         "config.yaml: approvals.mode eksik/bos (null, ~, bos deger veya yalniz "
                         "alt anahtarlar); guvenlik icin normal mod korundu");
            } else if (normalize_approval_mode_value(it->second,
                                                      value_quote_of(doc, "approvals.mode"), v,
                                                      cfg.approval_mode)) {
                cfg.has_approval_mode = true;
                cfg.approval_mode_raw = v;
            } else {
                cfg.approval_mode = ApprovalMode::Normal;
                add_note(cfg.notes, "config.yaml: bilinmeyen approvals.mode degeri; varsayilan normal mod korundu");
            }
        } else if (find_first_non_empty(doc.values, kApprovalKeys, 2, v)) {
            std::string canon;
            ApprovalMode mode = ApprovalMode::Normal;
            const char vq = (doc.values.find("approvals.mode") != doc.values.end())
                                ? value_quote_of(doc, "approvals.mode")
                                : value_quote_of(doc, "approval_mode");
            if (normalize_approval_mode_value(v, vq, canon, mode)) {
                cfg.has_approval_mode = true;
                cfg.approval_mode_raw = canon;
                cfg.approval_mode = mode;
            } else {
                cfg.approval_mode = ApprovalMode::Normal;
                add_note(cfg.notes, "config.yaml: bilinmeyen approvals.mode degeri; varsayilan normal mod korundu");
            }
        } else if (key_path_seen(doc, "approval_mode")) {
            // R12-K01: anahtar var ama degeri null/~ -> gecersiz; varsayilan Normal.
            cfg.approval_mode = ApprovalMode::Normal;
            add_note(cfg.notes, "config.yaml: approval_mode bos/null; varsayilan normal mod korundu");
        }
    }

    // 5. Hafiza ayarlari ve butceleri (memory.*)
    {
        std::map<std::string, std::string>::const_iterator it = doc.values.find("memory.memory_enabled");
        if (it != doc.values.end()) {
            bool b = true;
            if (parse_bool_scalar(it->second, b)) {
                cfg.has_memory_enabled = true;
                cfg.memory_enabled = b;
            } else {
                add_note(cfg.notes, "config.yaml: memory.memory_enabled gecersiz boolean; yok sayildi");
            }
        }
        it = doc.values.find("memory.user_profile_enabled");
        if (it != doc.values.end()) {
            bool b = true;
            if (parse_bool_scalar(it->second, b)) {
                cfg.has_user_profile_enabled = true;
                cfg.user_profile_enabled = b;
            } else {
                add_note(cfg.notes, "config.yaml: memory.user_profile_enabled gecersiz boolean; yok sayildi");
            }
        }
        it = doc.values.find("memory.memory_char_limit");
        if (it != doc.values.end()) {
            size_t lim = 0;
            if (parse_size_scalar(it->second, kMinMemoryLimit, kMaxMemoryLimit, lim)) {
                cfg.has_memory_char_limit = true;
                cfg.memory_char_limit = lim;
            } else {
                add_note(cfg.notes, "config.yaml: memory.memory_char_limit gecersiz aralik (100..100000); varsayilan korundu");
            }
        }
        it = doc.values.find("memory.user_char_limit");
        if (it != doc.values.end()) {
            size_t lim = 0;
            if (parse_size_scalar(it->second, kMinMemoryLimit, kMaxMemoryLimit, lim)) {
                cfg.has_user_char_limit = true;
                cfg.user_char_limit = lim;
            } else {
                add_note(cfg.notes, "config.yaml: memory.user_char_limit gecersiz aralik (100..100000); varsayilan korundu");
            }
        }
    }

    // 6. Baglam/SOUL boyut siniri: context_file_max_chars
    {
        std::map<std::string, std::string>::const_iterator it = doc.values.find("context_file_max_chars");
        if (it != doc.values.end()) {
            size_t lim = 0;
            if (parse_size_scalar(it->second, kMinContextMaxChars, kMaxContextMaxChars, lim)) {
                cfg.has_context_file_max_chars = true;
                cfg.context_file_max_chars = lim;
            } else {
                add_note(cfg.notes, "config.yaml: context_file_max_chars gecersiz aralik (500..500000); varsayilan korundu");
            }
        }
    }

    // 7. Arayuz dili (v1-i18n): kok "language" ham degeri. Gecersiz deger burada
    // elenmez; config/i18n oncelik zinciri gecersizde dusup uyari uretir.
    {
        std::map<std::string, std::string>::const_iterator it = doc.values.find("language");
        if (it != doc.values.end() && !trim(it->second).empty() &&
            !has_control_char(it->second) && !has_nul(it->second)) {
            cfg.has_language = true;
            cfg.language = trim(it->second);
        }
    }

    // Not: model.api_key / api_key bilincli olarak okunmaz (gizli anahtar yalniz ortam/.env).
    if (doc.values.find("model.api_key") != doc.values.end() ||
        doc.values.find("api_key") != doc.values.end()) {
        add_note(cfg.notes, "config.yaml: api_key alani guvenlik geregi yok sayildi (.env veya ortam kullanin)");
    }

    return cfg;
}

TrustedYamlConfig load_trusted_config_yaml(const std::string &rasat_home) {
    TrustedYamlConfig cfg;
    std::string home_reason;
    if (!is_trusted_home_dir(rasat_home, home_reason)) {
        add_note(cfg.notes, home_reason);
        return cfg;
    }

    const std::string cfg_path = join_home_file(rasat_home, "config.yaml");

    // R11-O04: RASAT_HOME ile config.yaml arasindaki herhangi bir bilesen
    // (RASAT_HOME dahil) junction/symlink ise dosya okunmaz (fail-closed).
    {
        std::string reparse_reason;
        if (!home_path_free_of_reparse(rasat_home, cfg_path, reparse_reason)) {
            add_note(cfg.notes, "config.yaml: " + reparse_reason);
            return cfg;
        }
    }

    if (!path_exists(cfg_path))
        return cfg;

    cfg.file_found = true;
    std::string raw;
    bool too_large = false;
    std::string err;
    if (!read_file_capped(cfg_path, kMaxConfigYamlBytes, raw, too_large, err)) {
        add_note(cfg.notes, err);
        return cfg;
    }
    if (has_nul(raw)) {
        add_note(cfg.notes, "config.yaml: ikili/NUL bayti iceriyor; okunmadi");
        return cfg;
    }

    YamlMinDoc doc;
    parse_yaml_min(raw, doc);
    cfg = extract_trusted_yaml_config(doc);
    cfg.file_found = true;
    cfg.loaded = true;
    return cfg;
}

std::string resolve_string_precedence(const std::string &env_val,
                                      const std::string &dotenv_val,
                                      const std::string &yaml_val,
                                      bool has_yaml,
                                      const std::string &default_val) {
    if (!env_val.empty())
        return env_val;
    if (!dotenv_val.empty())
        return dotenv_val;
    if (has_yaml && !yaml_val.empty())
        return yaml_val;
    return default_val;
}

ApprovalMode resolve_approval_precedence(const std::string &env_val,
                                         const TrustedYamlConfig &yaml_cfg,
                                         ApprovalMode default_mode,
                                         std::vector<std::string> &notes_out) {
    std::string env_trimmed = trim(env_val);
    if (!env_trimmed.empty()) {
        std::string canon;
        ApprovalMode m = ApprovalMode::Normal;
        if (normalize_approval_mode_value(env_trimmed, 'e', canon, m))
            return m;
        add_note(notes_out, "RASAT_APPROVAL_MODE ortam degiskeni gecersiz; fail-closed normal mod kullanildi");
        return ApprovalMode::Normal;
    }
    if (yaml_cfg.has_approval_mode)
        return yaml_cfg.approval_mode;
    return default_mode;
}

} // namespace rasat
