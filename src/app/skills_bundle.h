#ifndef RASAT_APP_SKILLS_BUNDLE_H
#define RASAT_APP_SKILLS_BUNDLE_H

// Rasat Agent — hazir (bundled) becerilerin senkronu (v0.1).
//
// Kaynak: exe'nin yanindaki `skills\` klasoru (surum paketi bu agaci tasir; icerik
// Hermes Agent v0.23.6'dan degistirilmeden kopyalanmistir, bkz. skills/BUNDLED.md).
// Hedef : RASAT_HOME\skills\ — Rasat'in beceri okuyucusunun (skills_tools.cpp)
//         baktigi yer.
//
// Hermes Agent `tools/skills_sync.py` mantigi ornek alindi: manifest tabanli
// (`.bundled_manifest`, "ad:hash" satirlari) ve icerik hash'i karsilastirmali:
//   - yeni beceri kopyalanir ve hash'i manifest'e yazilir;
//   - paket degismediyse (manifest hash == paket hash) KOPYA YOK (hizli yol);
//   - paket degisti + kullanici kopyasi bozulmamis -> guncellenir;
//   - kullanici dosyayi degistirdiyse UZERINE YAZILMAZ;
//   - kullanicinin kendi becerileri (ayni adli olanlar dahil) asla silinmez/degismez;
//   - kullanicinin SILDIGI beceri manifest kaydi durdukca geri eklenmez.
//
// Guvenlik: yazma yollari mevcut fs yardimcilariyla denetlenir
// (fs_check_reparse_between + fs_write_file_atomic): junction/symlink/reparse
// hedeflerine ve '..' kacislarina yazilmaz; hard link'li (nNumberOfLinks > 1)
// dosyalar okunamaz -> o beceri "kullanici degistirmis" sayilir ve korunur.
// Sinirlar: tek dosya 1 MB, toplam 20 MB.
//
// Bu baslik <windows.h> icermez; disk erisimi src/platform/fs_win32.cpp uzerindendir.
// src/core/skills.cpp'ye DOKUNULMAZ: SKILL.md on yuzu oradan okunur.

#include <string>
#include <vector>

namespace rasat {

// Beceri basina sonuc durumu.
enum SkillsBundleState {
    SB_STATE_UNKNOWN = 0,
    SB_STATE_INSTALLED,     // ilk kurulumda kopyalandi (dry-run: kurulacak)
    SB_STATE_UPDATED,       // paket guncellendi, kullanici kopyasi bozulmamisti
    SB_STATE_CURRENT,       // paket ve kopya ayni (kopya yok)
    SB_STATE_KEPT_MODIFIED, // kullanici duzenledi: korundu
    SB_STATE_KEPT_USER,     // ayni adli kullanici becerisi: korundu, ezilmedi
    SB_STATE_USER_DELETED,  // kullanici sildi: geri eklenmedi
    SB_STATE_ERROR          // kurulmadi/guncellenmedi (note nedeni tasir)
};

// state_text(dry_run=true) yalniz yazma olacak durumlari "kurulacak/guncellenecek"
// olarak adlandirir: dry-run hicbir dosya yazmaz.
const char *skills_bundle_state_text(SkillsBundleState state, bool dry_run);

struct SkillsBundleItem {
    std::string rel;   // beceri kokune goreli: "creative/humanizer"
    std::string name;  // SKILL.md "name" alani; bossa klasor adi
    SkillsBundleState state = SB_STATE_UNKNOWN;
    std::string note;  // hata/uyari nedeni (bos olabilir)
};

struct SkillsBundleResult {
    bool bundle_found = false;
    bool dry_run = false;
    bool same_dir = false;  // kaynak == hedef (release yerlesimi): kopya gerekmez
    std::string bundle_dir; // denetlenen kaynak (UTF-8)
    std::string skills_dir; // hedef <RASAT_HOME>\skills (UTF-8)
    std::string error;      // bos = islem hatasi yok (beceri hatasi -> failed)
    std::vector<SkillsBundleItem> items;
    std::vector<std::string> notes; // baslangicta gosterilecek kisa satirlar (ASCII)
    size_t copied = 0;
    size_t updated = 0;
    size_t unchanged = 0;
    size_t kept = 0;    // korundu (degistirilmis) + korundu (kullanici becerisi)
    size_t deleted = 0; // kullanici sildi, geri eklenmedi
    size_t failed = 0;
    bool manifest_written = false;
};

// RASAT_HOME (exe klasoru) icin: kaynak = exe yanindaki skills\.
SkillsBundleResult skills_bundle_sync(const std::string &home_utf8, bool dry_run);

// Test/CLI icin acik kaynak: bundle_dir -> <home_utf8>\skills.
// bundle_dir bos ise islem yapilmaz (bundle_found=false).
SkillsBundleResult skills_bundle_sync_from(const std::string &bundle_dir_utf8,
                                           const std::string &home_utf8, bool dry_run);

} // namespace rasat

#endif
