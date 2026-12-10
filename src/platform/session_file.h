// Rasat Agent — oturum dosyası (JSONL) platform katmanı (v0.0.4).
// FAT32 güvenli ekleme: satır 64 KiB parçalarla WriteFile + FlushFileBuffers.
// Windows XP SP3 / 2000 SP4 uyumlu; bu başlık <windows.h> içermez (pimpl).
//
// Güvenlik (r10-K05 + r11-O03):
//  - UNC/ağ yolları, \\?\ / \\.\ ad alanı yolları ve göreli yollar reddedilir.
//  - Hedef MUTLAK olmalı ve '.'/'..' bileşeni içermemelidir (sözcüksel daraltma
//    yapılmaz; böyle bir yol doğrudan reddedilir).
//  - Hedef, açıkça verilen taban klasörün (RASAT_HOME) ALTINDA olmalıdır; değilse
//    fail-closed reddedilir. Taban ile hedef arasındaki her bileşen reparse point
//    (junction/symlink) ise yazım reddedilir; tabanın kendisi ve üstü denetlenmez
//    (meşru reparse'lı kurulumlar yanlış pozitif üretmez).
//  - Dosya FILE_FLAG_OPEN_REPARSE_POINT ile açılır: hedefin kendisi bir reparse
//    noktasıysa (dosya symlink'i dahil) takip edilmez ve reddedilir. Aynı handle
//    denetimi yeni oluşturulan dosya için de geçerlidir.
//  - `sessions` klasörü ve `.jsonl` dosyası, Rasat ONLARI O AN OLUŞTURURKEN
//    sahibi-yalnız DACL (geçerli kullanıcı + SYSTEM) ile doğar. ÖNCEDEN VAR OLAN
//    klasör/dosyanın DACL'ine DOKUNULMAZ (SetFileSecurity/SetSecurityInfo yok);
//    DACL kurulamazsa (FAT32 vb.) yazım yine çalışır ve notes'a uyarı eklenir.
//  - Satır boyutu sınırı session_log.h'deki kSessionMaxLineBytes ile AYNIdir
//    (yazma/okuma simetrisi); sınırı aşan satır yazılmaz.
#ifndef RASAT_PLATFORM_SESSION_FILE_H
#define RASAT_PLATFORM_SESSION_FILE_H

#include <string>
#include <vector>

namespace rasat {

// Tek klasör bileşeni oluşturur; CreateDirectoryW başarısız olsa da yol zaten
// klasörse devam eder. XP/2000 sürücü kökünde ("C:\") CreateDirectoryW
// ERROR_ACCESS_DENIED (5), Win11'de ERROR_ALREADY_EXISTS (183) döner; iki durumda
// da var olan klasör kabul edilir. ÖNCEDEN VAR OLAN klasöre DOKUNMAZ (DACL'i
// değiştirmez). security_attributes (SECURITY_ATTRIBUTES*, 0 olabilir) yalnız bu
// çağrıda gerçekten yeni oluşturulan klasöre uygulanır. Test edilebilir yardımcı.
bool ensure_dir_component_w(const std::wstring &abs_path, const void *security_attributes,
                            std::string &error);

// `RASAT_HOME\sessions\<16-hex-id>.jsonl` dosyasını açar/ekler/okur.
// - Yol mutlak UTF-8'dir; ara klasörler yoksa oluşturulur, uzun yollarda \\?\ öneki
//   (winenv long_path_w) kullanılır.
// - Dosya yalnız FILE_SHARE_READ ile paylaşılır (biz yazarken başkası yazamaz).
// - Açılışta dosya '\n' ile bitmiyorsa (yarım kuyruk) DİSKE HİÇBİR BAYT yazılmaz
//   (R27-U5: çağıranın dup/doğrulama reddi dosyayı değiştirmez). Kuyruk, ilk
//   append_line'da yeni satırın önüne '\n' eklenerek kapatılır; yükleyici yarım
//   satırı WARN ile atlar.
// - notes (varsa) güvenlik uyarılarını alır (DACL kurulamadı vb.); önceki içerik
//   korunur, yalnız ekleme yapılır. Reddedilen yolda çağıran taraf oturum kaydını
//   kapatmalıdır (uygulama çalışmaya devam eder).
class SessionFile {
public:
    SessionFile();
    ~SessionFile();

    SessionFile(const SessionFile &) = delete;
    SessionFile &operator=(const SessionFile &) = delete;

    // Var olan dosyayı ekleme konumunda açar; yoksa oluşturur. Dosya yoksa sahibi-yalnız
    // DACL ile yaratılır; var olan dosyanın DACL'i değiştirilmez.
    // base_dir_utf8: güvenilen taban klasör (RASAT_HOME; üretimde exe klasörü). Hedef
    // bu klasörün ALTINDA olmalıdır. Boş/göreli taban, taban dışı hedef, '.'/'..'
    // bileşeni ve aradaki her reparse noktası fail-closed reddedilir.
    // Başarısızlıkta error Türkçe metin taşır (UNC/reparse/taban reddi dahil).
    bool open(const std::string &base_dir_utf8, const std::string &abs_path_utf8,
              std::string &error, std::vector<std::string> *notes = 0);
    bool is_open() const;
    void close();

    // Satırı (sonunda '\n' OLMADAN) 64 KiB parçalarla ekler ve FlushFileBuffers
    // çağırır. Boş satır, ham '\n'/'\r', NUL ya da kSessionMaxLineBytes üstü satır
    // reddedilir; dosya kSessionMaxFileBytes sınırını aşacaksa satır yazılmaz.
    // Yazma yarıda kalırsa dosya '\n'siz biter; yükleyici yarım kuyruğu atar.
    bool append_line(const std::string &line_utf8, std::string &error);

    // Dosyanın tamamını okur (en çok kSessionMaxFileBytes). Okuma sonrası konum dosya
    // sonuna döner (ekleme kaldığı yerden sürer).
    bool read_all(std::string &out, std::string &error);

    // Dosyadaki bayt sayısı (ilk eklemede kapatılan yarım kuyruğun '\n'i dahil).
    unsigned long long size() const;

private:
    struct Impl;
    Impl *impl_;
};

// v0.1: oturum arşivi listesi için güvenli BAŞ okuma. Dosya, open() ile AYNI yol
// güvenlik kurallarından geçer (mutlak yol, taban altı, '.'/'..' yok, ADS yok,
// taban ile hedef arasında reparse yok). Handle FILE_FLAG_OPEN_REPARSE_POINT ile
// açılır: hedef dosya symlink'i, klasör, disk olmayan nesne ve sert bağ (hard link)
// reddedilir. kSessionMaxFileBytes'tan büyük dosya okunamaz (reddedilir).
// En çok max_bytes bayt okunur (head); total_size gerçek boyut, modified_unix son
// yazım zamanıdır (UTC saniye). Hata Türkçe metin taşır; çağıran dosyayı atlar.
bool read_session_head(const std::string &base_dir_utf8, const std::string &abs_path_utf8,
                       size_t max_bytes, std::string &head, unsigned long long &total_size,
                       unsigned long long &modified_unix, std::string &error);

// Yeni oturum kimliği: 16 küçük hex (dosya adı `<id>.jsonl`).
std::string new_session_id();
// Yeni mesaj kimliği: 32 küçük hex (message_uid; ileride state.db import anahtarı).
std::string new_message_uid();

} // namespace rasat

#endif
