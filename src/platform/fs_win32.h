#ifndef RASAT_PLATFORM_FS_WIN32_H
#define RASAT_PLATFORM_FS_WIN32_H

// Rasat Agent — Win32 dosya sistemi katmani (XP/2000 uyumlu).
// Tum yollar UTF-8 alinir, iceride UTF-16 (W API) kullanilir.
// Bu baslik <windows.h> icermez; pimpl ile CRITICAL_SECTION gizlenir.

#include <string>
#include <vector>

namespace rasat {

enum FsEncoding {
    FS_ENC_UTF8 = 0,
    FS_ENC_UTF16LE,
    FS_ENC_ANSI
};

// UTF-8 <-> UTF-16 donusumleri (gecersiz girdide bos string).
std::string fs_utf8_from_wide(const std::wstring &w);
std::wstring fs_wide_from_utf8(const std::string &u);

// Kullanici yolunu mutlak UTF-16 yola cevirir (tek dogrulama noktasi).
// Reddedilenler: bos yol, gecersiz UTF-8, NUL, ayraclar normalize edildikten
// sonra "\\\\" ile baslayan her yol (\\?\ , \\.\ ve UNC dahil), surucu-goreli
// "C:foo", surucu harfi disinda ':' (ADS), bilesen sonunda nokta/bosluk,
// aygit adlari (CON, PRN, AUX, NUL, CLOCK$, CONIN$, CONOUT$, COM0-9, LPT0-9,
// COM/LPT ust indis 1-3; uzantili ve bosluklu varyantlar dahil), kontrol karakterleri ve < > " | ? *.
// Tek "\" ile baslayan yol ctx.cwd'nin surucu kokune cozulur.
// cwd_utf8 bos ise surec CWD'si kullanilir.
bool fs_resolve_path(const std::string &cwd_utf8, const std::string &user_path_utf8,
                     std::wstring &abs_out, std::string &error);

// Ev klasoru (RASAT_HOME) icin TEK cozumleyici: --home > RASAT_HOME > exe yani.
//  - explicit_home bos degilse (CLI --home) o kullanilir; degilse RASAT_HOME
//    ortam degiskeni, o da bossa exe klasoru (exe_dir()).
//  - Secilen deger mutlak yerel surucu yolu (X:\...) olmali; goreli, UNC, cihaz
//    onekli ve '.'/'..' iceren yollar fs_resolve_path kapisindan gecer (proje/cwd
//    veya ag paylasimi sessizce ev sayilmaz).
//  - Basarida home_out mutlak, sonda ayirici YOK (surucu koku "C:\" haric).
//  - Basarisizsa false + error; cagiran fail-closed davranmalidir.
bool fs_resolve_home(const std::string &explicit_home, std::string &home_out, std::string &error);

// R27-U9: tek ev adayi dogrulamasi (fs_resolve_home'in tum kaynaklari — --home,
// RASAT_HOME ve exe-yani varsayilan — buradan gecer). Aday mutlak yerel surucu
// yolu olmali; UNC/ag ve \\?\ \\.\ ad alani yollari ayrica, anlasilir hatayla
// reddedilir. Basarida home_out mutlak, sonda ayirici YOK (surucu koku haric).
bool fs_validate_home_candidate(const std::string &candidate_utf8, std::string &home_out,
                                std::string &error);

// Kanonik yol kimligi: GetFullPathNameW + GetLongPathNameW (8.3 acilimi) +
// Unicode buyuk harf (LCMapStringW; Turkce dahil). Once-oku kaydinin anahtari.
bool fs_canonical_path(const std::wstring &abs_path, std::wstring &canonical, std::string &error);

// Yol var mi? exists=false ise hata degildir.
// Yol, fs_read_file_checked ile ayni uzun yol normalizasyonundan (long_path_w)
// gecer; 248+ yolda \\?\ oneki uretilemezse, ERROR_INVALID_NAME /
// ERROR_FILENAME_EXCED_RANGE gorulurse veya yol iki bagimsiz yoklamayla
// dogrulanamazsa false + error doner (fail-closed).
bool fs_path_exists(const std::wstring &abs_path, bool &exists, bool &is_dir, std::string &error);

// R17-U01: tek bir yol bileseninin ozniteligi — fs_check_reparse / fs_path_exists
// ile AYNI politika (tek kaynak). Donus false -> denetlenemedi (fail-closed).
// present=false yalnizca iki bagimsiz yoklama da "bulunamadi" dediginde doner;
// ERROR_INVALID_NAME / ERROR_FILENAME_EXCED_RANGE ve diger erisim hatalari hatadir
// ("yok" sayilmaz). attr, FILE_ATTRIBUTE_* bitleridir (windows.h gerekmez) ve
// yalnizca present=true iken anlamlidir; aksi halde 0'dir.
bool fs_query_component(const std::wstring &abs_path, unsigned long &attr, bool &present,
                        std::string &error);

// Junction / sembolik baglanti (FILE_ATTRIBUTE_REPARSE_POINT) denetimi.
// Yazma: reparse hedef veya ara bilesen ise reddedilir (cagiran karar verir).
// Okuma: izinli; sonuc "reparse": true ile isaretlenir.
struct FsPathFlags {
    bool target_reparse = false;    // yolun kendisi reparse point
    bool ancestor_reparse = false;  // ara bilesenlerden biri reparse point
};

// Mutlak surucu yolu (X:\...) disindaki yollarda (\\?\, UNC, goreli) fail-closed false doner.
// Her bilesen long_path_w normalizasyonuyla denetlenir (MAX_PATH ustu yollarda
// reparse denetimi atlanamaz). Bilesen yoklugu iki bagimsiz yoklamayla
// dogrulanir; ERROR_INVALID_NAME / ERROR_FILENAME_EXCED_RANGE ve diger
// erisim hatalari fail-closed false + error'dur.
bool fs_check_reparse(const std::wstring &abs_path, FsPathFlags &flags, std::string &error);

// base_dir -> target araliginda (ikisi de dahil) reparse noktasi arar.
// Yalniz bu aralik denetlenir: base_dir'in USTUNDEKI mesru reparse noktalari
// (kullanici profili junction'i, mount point) sonucu etkilemez, ama base_dir'in
// kendisi ve altindaki kategori/beceri klasoru, dosya gibi tum bilesenlerdeki
// her reparse noktasi yakalanir.
// On kosul: iki yol da mutlak surucu yolu ve target, base_dir'in bilesen
// sinirindaki alti olmali; degilse fail-closed false + error doner.
// base_dir surucu koku (C:\) ise altindaki her hedef kabul edilir (koku ayirici
// ile biten taban olarak ele alinir). Iki yoldan birinde '.' / '..' bileseni
// varsa sozcuksel olarak gecirilmez: fail-closed false + error (R17-O03).
// Bilesen (henuz) yoksa reparse=false ile true doner (altinda bir sey olamaz);
// bilesen yoklugu ancak iki bagimsiz yoklama da "bulunamadi" derse kabul edilir;
// diger erisim hatalarinda (ve uzun yol normalizasyonu basarisizsa) fail-closed false.
// Bilesen denetimi long_path_w normalizasyonuyla yapilir.
bool fs_check_reparse_between(const std::wstring &base_dir, const std::wstring &target,
                              bool &reparse, std::string &error);

// Ham baytlari metne cevirir: UTF-8 BOM atilir, UTF-16 LE BOM cevrilir,
// gecersiz UTF-8 GetACP() ile cozulur (enc=FS_ENC_ANSI).
// UTF-32 BOM'leri reddedilir. BOM dallari da ikili denetimden gecer:
// cozulmus metinde herhangi bir NUL (UTF-16'da NUL kod birimi) -> ikili dosya
// hatasi (cJSON C-string sinirinda sessiz kesme olmaz).
bool fs_decode_text(const std::string &raw, std::string &utf8, FsEncoding &enc, std::string &error);

struct FsReadText {
    std::string content;             // "<satirno>|<satir>" satirlari, '\n' ile birlesik
    FsEncoding encoding = FS_ENC_UTF8;
    long long total_lines = 0;
    long long first_line = 0;        // 0 = hic satir donmedi
    long long last_line = 0;
    bool truncated = false;          // limit veya bayt butcesi nedeniyle kesildi
};

// Dosya kimligi: boyut + son yazma zamani + FNV-1a 32 hash + (volume serial,
// file index) cifti. Kimlik cifti ayni yolda dosya degistirilmesini yakalar.
struct FsFileStamp {
    unsigned long long size = 0;
    unsigned long long mtime = 0;   // FILETIME (100ns, 1601'den)
    unsigned long long hash = 0;    // FNV-1a 32 (0..2^32-1)
    unsigned long volume_serial = 0;
    unsigned long long file_index = 0;
    bool valid = false;
};

// Bir kez okunan tam metin (bellek ici). read_file butcesi diskten yeniden
// okumadan ayarlanabilsin diye fs_format_slice ile ayrilir.
struct FsTextFile {
    std::string text;                // cozulmus UTF-8 metin
    FsEncoding encoding = FS_ENC_UTF8;
    FsFileStamp stamp;               // okuma oncesi kimlik
    bool stamp_valid = false;
};

// Dosyayi tek seferde okur (64 MB sinir), kodlamayi cozer ve kimligi cikarir.
bool fs_read_text_all(const std::wstring &abs_path, FsTextFile &out, std::string &error,
                      volatile long *cancel = 0);

// Metnin [offset, offset+limit) satirlarini bicimler (offset 1 tabanli).
// max_bytes: content icin bayt butcesi; 0 = sinirsiz. Disk erisimi yok.
void fs_format_slice(const std::string &text, long long offset, long long limit,
                     size_t max_bytes, FsReadText &out);

// fs_read_text_all + fs_format_slice kisayolu.
bool fs_read_text_file(const std::wstring &abs_path, long long offset, long long limit,
                       size_t max_bytes, FsReadText &out, std::string &error,
                       FsFileStamp *stamp_out = 0, volatile long *cancel = 0);

// Guvenli tek-handle okuma (v0.0.5; okuma TOCTOU penceresi daraltmasi):
// dosya CreateFileW ile BIR KEZ acilir, nesne kimligi ayni handle uzerinden
// dogrulanir ve icerik yine ayni handle'dan okunur (yol ikinci kez cozulmez).
// Reddedilenler:
//  - reparse point (FILE_FLAG_OPEN_REPARSE_POINT ile acilir; handle
//    FILE_ATTRIBUTE_REPARSE_POINT tasiyorsa junction/symlink),
//  - klasor (FILE_FLAG_BACKUP_SEMANTICS verilmez) ve disk olmayan nesneler,
//  - sert bag: nNumberOfLinks > 1 (ayni icerik baska bir ad altinda da erisilebilir),
//  - max_bytes'tan buyuk dosya ve okuma sirasinda max_bytes'i asan dosya
//    (buyumekte olan dosya), max_bytes == 0 (gecersiz tavan).
// Ham baytlar doner; kodlama cozumu cagirana aittir (fs_decode_text).
// too_large != 0 ise yalniz boyut asiminda true yapilir.
// XP SP3 / 2000 SP4'te var olan API'ler kullanilir.
bool fs_read_file_checked(const std::wstring &abs_path, size_t max_bytes, std::string &data,
                          std::string &error, bool *too_large = 0);

struct FsDirEntry {
    std::string name;   // UTF-8
    std::string type;   // "file" | "dir"
    unsigned long long size = 0;
};

// Klasor icerigini listeler: klasorler once, sonra ad (buyuk/kucuk harf duyarsiz,
// Win2000'de de gecerli CompareStringW(LOCALE_SYSTEM_DEFAULT)). En cok max_entries
// girdi tutulur; fazlasi truncated=true. Arena adlari O(N log N) siralanir.
bool fs_list_directory(const std::wstring &abs_path, size_t max_entries,
                       std::vector<FsDirEntry> &out, bool &truncated, std::string &error,
                       volatile long *cancel = 0);

bool fs_stamp_file(const std::wstring &abs_path, FsFileStamp &out, std::string &error,
                   volatile long *cancel = 0);

// UTF-8 metni atomik yazar: ayni klasorde kisa adli gecici dosya
// (<dir>\.r<pid^tick>_<seq>.tmp, en fazla 19 bayt) + MoveFileExW(REPLACE_EXISTING).
// Ara klasorleri olusturur. BOM yazmaz. Sondaki ayracli yol reddedilir.
// Junction/reparse point iceren yola yazmaz (hem baslangicta hem tasima oncesi).
// FlushFileBuffers basarisizsa yazma basarisiz sayilir ve gecici dosya silinir.
bool fs_write_file_atomic(const std::wstring &abs_path, const std::string &utf8,
                          unsigned long long &written, std::string &error);

// Oturum ici okuma kaydi (surec omru, thread-safe, en fazla 512 anahtar).
// Anahtar = fs_canonical_path; eslesme ayrica dosya kimligini (volume serial +
// file index) karsilastirir. write_file basarisindan sonra kayit tazelenir.
class FileReadRegistry {
public:
    FileReadRegistry();
    ~FileReadRegistry();

    void remember(const std::wstring &abs_path, const FsFileStamp &stamp);
    bool matches(const std::wstring &abs_path, const FsFileStamp &stamp) const;
    void erase(const std::wstring &abs_path);
    void clear();

private:
    FileReadRegistry(const FileReadRegistry &);
    FileReadRegistry &operator=(const FileReadRegistry &);

    struct Impl;
    Impl *impl_;
};

} // namespace rasat

#endif
