#ifndef RASAT_CORE_SKILLS_H
#define RASAT_CORE_SKILLS_H

// Rasat Agent — beceri (skill) metadata'si: SKILL.md on yuzu (frontmatter)
// ayristirma ve sistem istemi icin kisa dizin metni.
//
// Hermes uyumu: beceri klasoru = <kok>/<kategori?>/<ad>/SKILL.md, on yuz
// "---" ile baslayan YAML blogu. Burada YALNIZ basit "anahtar: deger" ve
// tirnakli degerler desteklenir; ic ice bloklar (orn. "metadata:\n  hermes:")
// ve YAML listeleri atlanir. Bozuk on yuz beceriyi listeden DUSURMEZ:
// aciklama bos kalir ve note doldurulur.
//
// Bu baslik ve skills.cpp platformdan bagimsizdir: <windows.h>, dosya
// sistemi erisimi ve ag yok. Disk taramasi src/tools/skills_tools.cpp'de.

#include <string>
#include <vector>

namespace rasat {

// SKILL.md on yuzunden cikarilan alanlar.
struct SkillMeta {
    std::string name;         // frontmatter "name"; bos ise cagiran klasor adini kullanir
    std::string description;  // "description"; yoksa govdenin ilk basliksiz satiri
    bool frontmatter = false; // "---" blogu bulundu ve kapandi
    bool broken = false;      // ust duzey satir "anahtar: deger" degil / tirnak kapanmamis
    std::string note;         // insan okunur uyari (bos = sorun yok)
};

// content: SKILL.md metni (UTF-8; BOM ve CRLF kabul edilir).
SkillMeta skills_parse_skill_md(const std::string &content);

// Bir beceri satiri: skills_list ciktisi ve dizin metni ayni kaynaktan uretir.
struct SkillEntry {
    std::string name;
    std::string description;
    std::string category; // bos = kategori yok (dizin metninde "general")
    std::string path;     // beceri kokune gore goreli, '/' ayirici ("apple/apple-notes")
};

// Sistem istemi icin kisa beceri dizini. Kategoriler alfabetik; her satir
// "    - ad: aciklama". Aciklama max_desc_chars'da kelime sinirinda kirpilir,
// toplam max_bytes'i asan satirlar listelenmez ve sona "(+N more skills not
// listed)" notu eklenir. Bos listede bos dize doner.
// Enjeksiyon korumasi: category/name/description tek satira indirilir
// (\r \n \t -> bosluk), C0/C1 ve gorunmez/bidi Unicode temizlenir, '<' / '>'
// kaldirilir; frontmatter'daki "\n" kacisi dizinde satir sonu uretemez.
std::string skills_index_text(const std::vector<SkillEntry> &entries, size_t max_bytes = 4096,
                              size_t max_desc_chars = 100);

// Metni en fazla max_bytes bayta kirpar: once kelime sinirinda keser, tek
// kelime bile sigmiyorsa sert keser; her durumda UTF-8 dizisini bolmez ve
// kesilen metne "..." ekler. Sigiyorsa aynen doner.
std::string skills_clip_text(const std::string &text, size_t max_bytes);

} // namespace rasat

#endif
