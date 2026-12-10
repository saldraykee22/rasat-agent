#ifndef RASAT_CORE_TEXT_H
#define RASAT_CORE_TEXT_H

#include <string>

namespace rasat {

// Bas/son ASCII bosluklarini atar.
std::string trim(const std::string &s);
// Sondaki '\r' ve '\n' karakterlerini atar.
std::string chomp(const std::string &s);
// Yalniz ASCII A-Z -> a-z.
std::string lower_ascii(const std::string &s);
// Kontrol karakterlerini temizler (\n ve \t korunur). ESC dahil < 0x20 silinir,
// 0x7F silinir; 8-bit C1 (U+0080..U+009F) ve ESC [ ... (CSI, son bayt 0x40..0x7E)
// dizileri tamamen silinir. Gecerli cok baytli UTF-8 dizileri korunur.
std::string sanitize_output(const std::string &s);

// R10-K02: kayipsiz ekran kacisi. Kontrol/gizleyici karakterleri SILMEZ, gorunur
// kacisa cevirir: C0 (0x00..0x1F, '\n' haric) -> "\xNN", '\t' -> "\t",
// DEL (0x7F) -> "\x7F", C1 (U+0080..U+009F) -> "\u00NN", gorunmez/bidi
// (U+00AD, U+034F, U+061C, U+115F..U+1160, U+180E, U+200B..U+200F,
// U+2028..U+202E, U+2060..U+206F, U+3164, U+FE00..U+FE0F, U+FEFF, U+FFA0,
// U+FFF9..U+FFFB, U+E0000..U+E007F, U+E0100..U+E01EF) -> "\uNNNN",
// gecersiz UTF-8 bayti -> "\xNN". '\n' aynen korunur. Cikti gecerli UTF-8'dir ve
// terminal dizisi uretmez.
std::string escape_for_display(const std::string &s);

// R11-U01: onay ekrani icin tek mantiksal satir. escape_for_display ciktisindaki
// ham '\n' gorunur "\\n" kacisina cevrilir; boylece onay ozetindeki yeni satir
// sahte transcript satiri uretemez. Diger kacislar escape_for_display ile aynidir.
std::string escape_for_approval(const std::string &s);

// escape_for_display ciktisini en fazla width baytlik satirlara boler; hicbir
// bayt atilmaz, '\n' korunur ve cok baytli UTF-8 karakteri bolunmez. Mumkunse
// son ASCII bosluktan kesilir (satir sonu boslukta kalabilir).
std::string wrap_display_lines(const std::string &s, size_t width);

// Tek satirlik onizleme: '\n'/'\r' bosluga cevrilir; max_bytes'i asarsa
// UTF-8 sinirinda kesilip sonuna " (+N bayt daha)" eklenir (N = gosterilmeyen
// bayt sayisi). Kesilmemisse metin aynen doner.
std::string display_preview(const std::string &s, size_t max_bytes);

// Ekran icin yol ayraci duzeltmesi: ardisik ters boluleri tekiller.
// "C:\a\\b\c.md" -> "C:\a\b\c.md". Basdaki iki ters bolu (UNC "\\sunucu\pay")
// korunur; ileri bolu ('/') degistirilmez. Yalniz GOSTERIM icindir: araca giden
// yol/arguman degismez (C:\a\\b zaten C:\a\b'ye cozulur).
std::string collapse_display_backslashes(const std::string &s);
bool starts_with(const std::string &s, const char *prefix);
bool iequals(const std::string &a, const char *b);
// Gizli metni bellekte sifirlar (volatile yazim) ve dizeyi bosaltir.
// Kapasite kopyalari icin garanti degildir; yalniz s'nin kendi tamponunu hedefler.
void secure_clear(std::string &s);

// s[i]'de gecerli bir UTF-8 dizisi varsa bayt uzunlugunu (>0) ve kod noktasini
// dondurur. Gecersiz bayt, bozuk devam bayti, asiri uzun (overlong), vekil
// (surrogate) veya > U+10FFFF icin 0 doner.
size_t utf8_decode(const std::string &s, size_t i, unsigned &cp);
// Basdan itibaren tam UTF-8 karakterlerinden olusan bayt sayisi. Sondaki
// yarim kalmis dizi (ornegin "\xC3") dahil edilmez; gecersiz baytlar tek tek
// "tamam" sayilir (kayipsiz ilerleme icin).
size_t utf8_complete_len(const std::string &s);
// s'yi en fazla max_bytes bayta kirpar; cok baytli karakteri ortadan bolmez.
std::string utf8_truncate(const std::string &s, size_t max_bytes);
// UTF-8 -> UTF-16 (wchar_t) cevirimi; bozuk baytlar '?' olur. Bos girdide bos.
std::wstring utf8_to_utf16(const std::string &s);
// [off, off+max_len) araliginda yazilacak UTF-16 parcasinin uzunlugu. Parca sonu
// yuksek vekil (0xD800..0xDBFF) ise bir eksiltilir; vekil cifti bolunmez.
size_t utf16_chunk_len(const std::wstring &w, size_t off, size_t max_len);
// w[cut] noktasindan kesmek icin cut'i ileri alir: dusuk vekil ortasi veya \r\n
// ortasi ise bir ilerletir (kesim sonrasi bas karakter bozuk olmaz). 0 ve |w|
// sinirlari degismez.
size_t utf16_safe_cut(const std::wstring &w, size_t cut);

// UTF-8 akis tamponu: console_write_stream'in parcalama mantigi tek yerde ve
// sinir sinirlari test edilebilir. feed() yalniz tam UTF-8 dizilerini dondurur,
// yarim kalan baytlari bir sonraki parca gelene kadar tutar.
class Utf8StreamBuffer {
public:
    // Parcayi ekler; yazilmaya hazir (tam karakterlerden olusan) oneki dondurur.
    std::string feed(const std::string &chunk);
    // Akis sonu: tamponda kalan yarim/bozuk baytlari (yedek olarak) dondurur ve temizler.
    std::string flush();
    void clear() { pending_.clear(); }
    size_t pending_size() const { return pending_.size(); }

private:
    std::string pending_;
};

// Durumlu akis temizleyici: parca sinirinda bolunmus UTF-8 karakterlerini ve
// ESC/CSI/OSC/DCS/PM/APC dizilerini parca sinirlari boyunca dogru temizler.
// Yarim kalan dizi tamponu kMaxPendingBytes ile sinirlidir.
class StreamSanitizer {
public:
    static constexpr size_t kMaxPendingBytes = 64;
    // R7-O6: sonlandirilmamis OSC/DCS/PM/APC dizisi bu kadar bayttan sonra biter;
    // kalan metin gorunur kalir (ust sinir asilinca kNormal'a donulur).
    static constexpr size_t kMaxStrSeqBytes = 4096;

    StreamSanitizer();
    std::string feed(const std::string &chunk);
    std::string flush();
    void clear();
    size_t pending_size() const { return pending_.size(); }

private:
    enum State { kNormal = 0, kCsi = 1, kStr = 2 };
    size_t process(const std::string &buf, bool eof, std::string &out);
    // kStr durumunda bir birim tuketir; tuketilen bayt sayisini dondurur
    // (0: parca sinirinda yarim, daha fazla girdi gerekli).
    size_t str_unit(const std::string &buf, size_t i, bool eof);

    State state_;
    size_t str_len_; // kStr'de tuketilen birim sayisi (R7-O6 tavani)
    std::string pending_;
};

// Dosyayi ikili okur (C stdio; <fstream> XP'de locale_init -> CONDITION_VARIABLE zinciri cekiyor).
// Windows'ta yol UTF-16'ya cevrilip _wfopen ile acilir (Turkce/uzun yol); UTF-8'e
// cevrilemeyen yol reddedilir (ANSI yedegine sessiz dusus yok).
bool read_file(const std::string &path, std::string &data, std::string &err);

} // namespace rasat

#endif
