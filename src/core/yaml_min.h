// Rasat Agent — minimal guvenilir config.yaml okuyucu (v0.0.4).
// Hermes Agent config.yaml alt kumesiyle uyumludur.
// Platformdan bagimsiz: <windows.h>/<winsock2.h> icermez, istisna firlatmaz.
// Guven siniri (Dev-Plan §3.5 madde 6): config.yaml YALNIZ RASAT_HOME kokunden
// okunur; proje/cwd yolu kabul edilmez.
#ifndef RASAT_CORE_YAML_MIN_H
#define RASAT_CORE_YAML_MIN_H

#include <cstddef>
#include <map>
#include <string>
#include <vector>

#include "core/approval.h"
#include "core/i18n.h"
#include "core/text.h" // detail::trusted_home_dir_check icin utf8_decode

namespace rasat {

// Guvenilir varsayilan butceler (Hermes v0.23.6 ile uyumlu).
// R10-U01: memory_store.h ayni degerleri kDefaultMemoryCharLimit/kDefaultUserCharLimit
// adlariyla tanimlar; iki baslik ayni ceviri biriminde derlenebilsin diye YAML'e
// ozgu adlar kullanilir (degerler ayni kalmalidir).
static const size_t kYamlDefaultMemoryCharLimit = 2200;
static const size_t kYamlDefaultUserCharLimit = 1375;
static const size_t kDefaultContextFileMaxChars = 20000;
static const size_t kMaxConfigYamlBytes = 1024 * 1024; // 1 MiB dosya ust siniri

// R13-K01: onay modu icin kanonik satir dilbilgisi kapisi sonucu.
// Bu tarayici yaml_min ayristiricisindan BAGIMSIZDIR (kendi yol yigini, kendi
// deger cozumlemesi). Guvenlik-kritik approvals.mode YALNIZ bu kapi gectiginde
// ve iki ayristiricinin cikardigi deger karakter karakter ayni oldugunda uygulanir.
struct ApprovalGateResult {
    // Belgenin HER satiri dar dilbilgisine uyuyor mu? (false -> fail-closed)
    bool ok = false;
    // Kapinin kendi yol yiginiyla cikardigi approvals -> mode degeri (tirnaklar
    // soyulmus). Yalniz kok "approvals:" blogunun 2 girintili "mode:" anahtarindan.
    bool has_approvals_mode = false;
    std::string approvals_mode;
    // R15-O01: degerin tirnak turu (0 = duz skaler, '"' veya '\'' = tirnakli).
    // Anlam cozumlemesi tirnak turune baglidir: PyYAML tirnaksiz false/off/... -> bool,
    // tirnakli -> str. Uzlasma bu alan da karsilastirilarak yapilir.
    char approvals_mode_quote = 0;
    // Kok seviyede "approval_mode:" degeri (tirnaklar soyulmus).
    bool has_root_approval_mode = false;
    std::string root_approval_mode;
    char root_approval_mode_quote = 0;
    // ok=false ise ilk ihlalin aciklamasi (Turkce, satir numarasi dahil).
    std::string error;
    size_t error_line = 0;
};

struct YamlMinDoc {
    // Nokta-ayrimli anahtar yolu -> UTF-8 skaler deger (orn. "model.default", "approvals.mode").
    std::map<std::string, std::string> values;
    // R12-K01: ayristiricinin gordugu TUM anahtar yollari (degeri null/~ veya bos
    // olanlar da dahil). values yalniz dolu skalerleri tutar; bu liste "anahtar
    // belgede var mi" sorusunu yanitlar (orn. approvals blogu var ama mode eksik).
    std::vector<std::string> keys_seen;
    // Desteklenmeyen YAML yapilari veya atlanan bozuk satirlar icin notlar.
    std::vector<std::string> notes;
    // R10-O01: kapanmamis tirnak, dengesiz akis parantezi ({}/[]) veya sekme
    // girintisi gibi yapisal hata goruldu. Bu durumda belge guvenilmezdir:
    // extract_trusted_yaml_config guvenlik-kritik approvals.mode alanini uygulamaz.
    bool syntax_error = false;
    // R11-K01: belge "basit ve temiz" mi? Guvenlik-kritik onay modu YALNIZ bu
    // bayrak true ise config.yaml'dan uygulanir. Asagidakilerden biri goruldugunde
    // false olur: anchor/alias ('&', '*'), etiket ('!'), merge ('<<'), herhangi bir
    // akis koleksiyonu ('{' / '['), blok skaler ('|' / '>'), cok satirli tirnakli
    // skaler, sekme girintisi, yinelenen anahtar, taninmayan/bozuk satir veya
    // herhangi bir sozdizimi hatasi. Diger (guvenlik-disi) alanlar mevcut
    // ayristirmayla okunmaya devam eder.
    // R12-K01: buna ek olarak '---' belge isaretinden sonra ayni satirda icerik,
    // '...' belge sonu, ikinci '---', degeri null/~ olan yinelenen anahtar,
    // tutarsiz/gecersiz girinti ve anahtar adinda '.' veya ASCII disi karakter
    // belgeyi "temiz degil" yapar (bilinen-iyi beyaz listesi).
    bool security_clean = true;
    // R15-O01: anahtar yolu -> degerin tirnak turu (0 = duz skaler, '"' / '\'').
    // Kapinin cikardigi tirnak turuyle uzlasma ve deger anlami cozumlemesi icin.
    std::map<std::string, char> value_quotes;
    // R13-K01: yukaridaki bulussal bayraklardan BAGIMSIZ kanonik dilbilgisi
    // kapisinin sonucu. parse_yaml_min doldurur; elle olusturulan belgelerde
    // ok=false kalir (fail-closed).
    ApprovalGateResult approval_gate;
};

struct TrustedYamlConfig {
    bool file_found = false; // RASAT_HOME\config.yaml diskte bulundu
    bool loaded = false;     // Dosya basariyla okundu ve ayristirildi

    bool has_model = false;
    std::string model;       // model.default > model.model > model.name > model
    bool has_provider = false;
    std::string provider;    // model.provider > provider
    bool has_base_url = false;
    std::string base_url;    // model.base_url > model.api_base > base_url > api_base

    // Onay modu (Hermes: approvals.mode = manual | smart | off; Rasat: Normal | Yolo).
    bool has_approval_mode = false;
    std::string approval_mode_raw;
    ApprovalMode approval_mode = ApprovalMode::Normal;

    // Hafiza butceleri (Hermes: memory.*).
    bool has_memory_enabled = false;
    bool memory_enabled = true;
    bool has_user_profile_enabled = false;
    bool user_profile_enabled = true;
    bool has_memory_char_limit = false;
    size_t memory_char_limit = kYamlDefaultMemoryCharLimit;
    bool has_user_char_limit = false;
    size_t user_char_limit = kYamlDefaultUserCharLimit;

    // Arayuz dili (v1-i18n): kok "language" anahtari, ham deger. Dogrulama ve
    // oncelik cozumu core/config.cpp + core/i18n'dedir (burada ham tutulur).
    bool has_language = false;
    std::string language;

    // SOUL/baglam dosyasi karakter siniri (Hermes: context_file_max_chars).
    bool has_context_file_max_chars = false;
    size_t context_file_max_chars = kDefaultContextFileMaxChars;

    std::vector<std::string> notes;
};

// Guvenilir RASAT_HOME yolu denetimi (Dev-Plan §3.5 madde 6):
// Yalniz mutlak yerel surucu yolu (X:\...) kabul edilir; bos, goreli, '.', '..',
// UNC (\\server\...), cihaz oneki (\\.\ / \\?\) ve gomulu NUL/CR/LF reddedilir.
bool is_trusted_home_dir(const std::string &home_dir, std::string &reason_out);

namespace detail {

// R15 ortak kural: RASAT_HOME guven denetiminin TEK uygulamasi. Yaml tarafindaki
// is_trusted_home_dir ve tools/memory_tool.cpp::is_trusted_memory_home bu islevi
// cagirir; iki kopya ayrisamaz. Platformdan bagimsizdir (<windows.h> yok) ve
// yalniz core/text.h::utf8_decode kullanir. Header'da inline tanimli: test
// ikilileri (t_mem, t_loop) yaml_min.cpp'yi linklemeden de tek uygulamayi kullanir.
// Reddetme kumesi: bos yol, NUL/kontrol/C1/gecersiz UTF-8, goreli/'.'/'..', UNC
// ve cihaz oneki, surucu harfinden sonra ':' (ADS), bosluk/nokta ile biten bilesen.
inline bool trusted_home_dir_check(const std::string &home_dir, std::string &reason_out) {
    reason_out.clear();
    if (home_dir.empty()) {
        reason_out = L("RASAT_HOME is empty; config.yaml/SOUL.md was not read", "RASAT_HOME bos; config.yaml/SOUL.md okunmadi");
        return false;
    }
    if (home_dir.find('\0') != std::string::npos) {
        reason_out = L("RASAT_HOME contains a NUL byte; rejected", "RASAT_HOME NUL bayti iceriyor; reddedildi");
        return false;
    }
    {
        size_t i = 0;
        while (i < home_dir.size()) {
            unsigned cp = 0;
            size_t len = utf8_decode(home_dir, i, cp);
            if (len == 0) {
                reason_out = L("RASAT_HOME is not valid UTF-8; rejected", "RASAT_HOME gecerli UTF-8 degil; reddedildi");
                return false;
            }
            if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F)) {
                reason_out = L("RASAT_HOME contains control characters; rejected", "RASAT_HOME kontrol karakteri iceriyor; reddedildi");
                return false;
            }
            i += len;
        }
    }
    // Yalniz mutlak yerel surucu yolu (X:\... veya X:/...) kabul edilir.
    // Goreli yol (., .., proje), UNC (\\srv\share) ve cihaz oneki (\\.\, \\?\) reddedilir.
    if (home_dir.size() < 3) {
        reason_out = L("RASAT_HOME is not an absolute local drive path; rejected", "RASAT_HOME mutlak yerel surucu yolu degil; reddedildi");
        return false;
    }
    char drive = home_dir[0];
    bool is_alpha = (drive >= 'A' && drive <= 'Z') || (drive >= 'a' && drive <= 'z');
    bool is_sep = (home_dir[2] == '\\' || home_dir[2] == '/');
    if (!is_alpha || home_dir[1] != ':' || !is_sep) {
        reason_out = L("RASAT_HOME is not an absolute local drive path (project/cwd or UNC is not accepted)", "RASAT_HOME mutlak yerel surucu yolu degil (proje/cwd veya UNC kabul edilmez)");
        return false;
    }
    // Surucu harfinden sonraki herhangi bir ':' (NTFS ADS) reddedilir.
    if (home_dir.find(':', 2) != std::string::npos) {
        reason_out = L("RASAT_HOME contains ':' (ADS) after the drive letter; rejected", "RASAT_HOME surucu harfinden sonra ':' (ADS) iceriyor; reddedildi");
        return false;
    }
    // Bilesenlerde '..' veya '.' reddedilir; sondaki bosluk veya nokta iceren
    // bilesen de reddedilir (Windows ad normalizasyonu baska klasore isaret eder).
    size_t pos = 3;
    while (pos <= home_dir.size()) {
        size_t next = home_dir.find_first_of("\\/", pos);
        std::string comp = (next == std::string::npos) ? home_dir.substr(pos)
                                                       : home_dir.substr(pos, next - pos);
        if (comp == ".." || comp == ".") {
            reason_out = L("RASAT_HOME cannot contain '..' or '.' components; rejected", "RASAT_HOME '..' veya '.' bileseni iceremez; reddedildi");
            return false;
        }
        if (!comp.empty()) {
            char last = comp[comp.size() - 1];
            if (last == ' ' || last == '.') {
                reason_out = L("RASAT_HOME components cannot end with a space or dot; rejected", "RASAT_HOME bileseni bosluk veya nokta ile bitemez; reddedildi");
                return false;
            }
        }
        if (next == std::string::npos)
            break;
        pos = next + 1;
    }
    return true;
}

} // namespace detail

// Minimal YAML alt kumesini (ust duzey skalerler, ic ice map, basit tek satirlik
// {k: v} haritasi, yorumlar, tirnakli/tirnaksiz deger, UTF-8 BOM, CRLF) ayristirir.
// Cok satirli tirnakli skaler kapanis tirnagina kadar tek satira katlanir; cok
// satirli akis yapilarinda ({}/[]) parantez dengesi izlenir.
// Kapanmamis tirnak/dengesiz akis/sekme girintisi gibi yapisal hatalarda
// out.syntax_error isaretlenir ve approvals.mode uygulanmaz (fail-closed).
// R11-K01: out.security_clean yalniz belge "basit ve temiz" ise true kalir;
// anchor/alias/etiket/merge/akis koleksiyonu/blok skaler/cok satirli tirnakli
// skaler/sekme girintisi/yinelenen anahtar/taninmayan satir goruldugunde false
// olur ve guvenlik-kritik onay modu uygulanmaz.
// Desteklenmeyen YAML (anchor/alias, cok satirli blok |/>, akis dizisi [...],
// blok dizisi - ...) hatasiz atlanir ve out.notes'a not dusulur.
void parse_yaml_min(const std::string &content, YamlMinDoc &out);

// R13-K01: onay modu icin kanonik satir dilbilgisi kapisi. yaml_min'den
// BAGIMSIZ, satir satir elle yazilmis dar bir tarayicidir (regex yok).
// Kurallar (hepsi birden saglanmali, aksi halde ok=false):
//   - Bastaki tek UTF-8 BOM atilir; baska yerde U+FEFF yok. Satir sonlari ya
//     tamamen LF ya tamamen CRLF; tek basina CR yok. Dosyada sekme yok.
//   - Bos satir yalniz bosluk; yorum satiri "^ *#.*$"; anahtar satiri
//     "^(  )*KEY:( +#.*)?$" veya "^(  )*KEY: +VALUE( +#.*)?$" (KEY tirnaksiz,
//     [A-Za-z_][A-Za-z0-9_-]*; girinti 2'nin kati); liste ogesi
//     "^(  )*- +VALUE( +#.*)?$" (yalniz skaler).
//   - VALUE: kacissiz cift tirnakli, icinde ' olmayan tek tirnakli ya da dar
//     karakter kumeli duz skaler (icinde ': ' / ' #' yok, ':' ile bitmez).
//   - Yapi: alt esleme acan anahtardan sonra ilk icerik tam +2 girintili (ya da
//     ayni/+2 girintide liste ogesi); degerli anahtardan sonra girinti artmaz;
//     girinti yalniz acik bir seviyeye doner; ayni yolda yinelenen anahtar yok.
//   - '---' yalniz belge basinda (ikinci '---' coklu belge -> kapanir).
ApprovalGateResult scan_approval_gate(const std::string &content);

// Ayristirilmis belgeden Rasat'in guvenilir ayarlarini cikarir (dosya G/C yok).
TrustedYamlConfig extract_trusted_yaml_config(const YamlMinDoc &doc);

// YALNIZ <rasat_home>\config.yaml dosyasini okur (proje/cwd yolu kabul edilmez).
// rasat_home guvenilir degilse dosya acilmadan fail-closed doner.
// R11-O04: rasat_home ile dosya arasindaki herhangi bir bilesen (rasat_home
// dahil) junction/symlink (reparse point) ise dosya okunmaz (fail-closed).
// Dosya yoksa hata degildir (file_found=false, loaded=false).
TrustedYamlConfig load_trusted_config_yaml(const std::string &rasat_home);

// R11-O04: home_dir ile path arasindaki (ikisi dahil) herhangi bir bilesen
// reparse point (junction/symlink) ise false + reason doner (fail-closed).
// Iki yol da mutlak yerel surucu yolu olmali; aksi halde false.
// Platform ayrintisi cagiranda kalmasi icin windows.h icermez.
bool home_path_free_of_reparse(const std::string &home_dir, const std::string &path,
                               std::string &reason);

// Oncelik yardimcisi: ortam degiskeni > .env > config.yaml > varsayilan.
std::string resolve_string_precedence(const std::string &env_val,
                                      const std::string &dotenv_val,
                                      const std::string &yaml_val,
                                      bool has_yaml,
                                      const std::string &default_val);

// Onay modu oncelik yardimcisi: ortam degiskeni (RASAT_APPROVAL_MODE) >
// config.yaml (approvals.mode) > varsayilan. Bilinmeyen deger fail-closed Normal.
ApprovalMode resolve_approval_precedence(const std::string &env_val,
                                         const TrustedYamlConfig &yaml_cfg,
                                         ApprovalMode default_mode,
                                         std::vector<std::string> &notes_out);

} // namespace rasat

#endif
