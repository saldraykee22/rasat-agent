// Rasat Agent — SOUL.md yukleyici ve sistem istemi derleyici (v0.0.4).
// Hermes Agent agent/prompt_builder.py ve agent/system_prompt.py duzeniyle uyumlu.
// Platformdan bagimsiz: <windows.h>/<winsock2.h> icermez, istisna firlatmaz.
#ifndef RASAT_CORE_PROMPT_BUILDER_H
#define RASAT_CORE_PROMPT_BUILDER_H

#include <cstddef>
#include <string>
#include <vector>

namespace rasat {

// Hermes CONTEXT_FILE_MAX_CHARS = 20_000 (Unicode kod noktasi).
static const size_t kDefaultSoulMaxChars = 20000;
// Sistem istemi toplam ust siniri (Unicode kod noktasi).
static const size_t kDefaultMaxSystemPromptChars = 32000;
// Diskten SOUL.md okuma ham bayt tavani (1 MiB).
static const size_t kMaxSoulFileBytes = 1024 * 1024;

struct SoulLoadResult {
    bool found = false;     // RASAT_HOME\SOUL.md diskte bulundu
    bool loaded = false;    // Bos olmayan gecerli kimlik metni yuklendi
    bool truncated = false; // max_chars siniri nedeniyle head+tail kirpildi
    std::string content;    // UTF-8, BOM'suz, LF normalize (yuklenmediyse bos)
    std::vector<std::string> notes;
};

struct PromptParts {
    std::string soul;              // SOUL.md icerigi; bos ise default_rasat_identity()
    std::string windows_info;      // Orn. "Windows XP SP3 (cmd.exe)" — bos olabilir
    std::string cwd;               // Calisma klasoru (UTF-8) — bos olabilir
    std::string tool_guidance;     // Arac kullanim notu — bos ise baslik basilmaz
    std::string skills_index;      // Beceri dizini metni — bos ise baslik basilmaz
    std::string memory_text;       // MEMORY.md snapshot metni — bos ise baslik basilmaz
    std::string user_profile_text; // USER.md snapshot metni — bos ise baslik basilmaz
    size_t max_total_chars = 0;    // 0 = kDefaultMaxSystemPromptChars (32000 kod noktasi)
};

// UTF-8 metindeki Unicode kod noktasi sayisi (gecersiz bayt 1 sayilir).
size_t utf8_codepoint_count(const std::string &s);

// Varsayilan Rasat kimligi (SOUL.md yoksa veya bossa kullanilir).
std::string default_rasat_identity();

// Varsayilan Rasat arac kullanim notu (cmd.exe, read_file oncesi yazma, yikici islem uyarisi).
std::string default_tool_guidance();

// Ham SOUL.md baytlarini normalizer (BOM soyma, CRLF->LF, NUL reddi, yalniz yorum kontrolu)
// ve max_chars sinirina gore Hermes head/tail (%70/%20) kuraliyla kirpar.
// max_chars == 0 ise kDefaultSoulMaxChars kullanilir.
SoulLoadResult prepare_soul_content(const std::string &raw_bytes, size_t max_chars = 0);

// YALNIZ <rasat_home>\SOUL.md dosyasini okur (guvenilir kok dogrulamasi;
// proje/cwd yolu kabul etmez). Dosya yoksa veya bossa loaded=false doner.
SoulLoadResult load_soul_md(const std::string &rasat_home, size_t max_chars = 0);

// Saf sistem istemi derleyici (Hermes tier sirasi: stable -> context -> volatile):
//   1. Kimlik (SOUL veya varsayilan Rasat kimligi)
//   2. Arac kullanim notu (doluysa)
//   3. Calisma ortami — windows_info / cwd (en az biri doluysa)
//   4. Beceri dizini (doluysa)
//   5. Hafiza snapshot'i — MEMORY (doluysa)
//   6. Kullanici profili — USER (doluysa)
// Bos parcalar icin baslik basilmaz. Toplam kod noktasi max_total_chars ile sinirlidir.
std::string build_system_prompt(const PromptParts &parts);

} // namespace rasat

#endif
