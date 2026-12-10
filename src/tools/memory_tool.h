// Rasat Agent — kalici hafiza araci (MEMORY.md / USER.md) (v0.0.4, Hermes v0.23.6 uyumlu).
// <windows.h> icermez.
#ifndef RASAT_TOOLS_MEMORY_TOOL_H
#define RASAT_TOOLS_MEMORY_TOOL_H

#include <cstddef>
#include <string>
#include <vector>

#include "core/memory_store.h"
#include "tools/tool_api.h"

namespace rasat {

const size_t kMaxMemoryBatchOps = 20;

struct MemoryCallParsed {
    bool ok = false;
    std::string error;
    std::string target;
    bool legacy_single = false;
    std::vector<MemoryOp> ops;
};

// Tek ortak arguman ayristiricisi ve onay ozeti bicimlendiricisi
// (hem agent_loop onay kapisi hem memory_tool tarafindan kullanilir).
MemoryCallParsed parse_memory_ops(const std::string &args_json);
std::string format_memory_approval_summary(const MemoryCallParsed &parsed);

// ToolFn sozlesmesi: JSON arguman alir, JSON ("ok":true/false) doner; istisna firlatmaz.
std::string memory_tool(const std::string &args_json, const ToolContext &ctx);

// Testler veya oturum kurulumu icin guvenilir mutlak ev dizini (bos = tek kural:
// --home/RASAT_HOME/exe yani -> fs_resolve_home). Goreli/UNC/.. iceren/kontrol
// karakterli yollar fail-closed reddedilir.
void memory_tool_set_home(const std::string &home_utf8);
std::string memory_tool_get_home();

// Oturum basi yukleme: MEMORY.md / USER.md okur ve dondurulmus snapshot'i yakalar.
// Tur ortasinda memory_tool() yazimlari diske gider ama snapshot'i degistirmez.
void memory_tool_init_session(size_t memory_char_limit = kDefaultMemoryCharLimit,
                              size_t user_char_limit = kDefaultUserCharLimit,
                              bool memory_enabled = true,
                              bool user_profile_enabled = true,
                              std::vector<std::string> *notes_out = 0);

// Son oturum yuklemesinde olusan okuma/reparse uyarilarini dondurur.
std::vector<std::string> memory_tool_warnings();

// Her kullanici turu basinda (turn_context) birlestirme hata sayacini sifirlar.
void memory_tool_reset_turn();

// Dondurulmus oturum basi snapshot'ini sistem istemi blogu olarak dondurur (bos olabilir).
std::string memory_tool_system_prompt_block();

// Oturumu / bellek ici durumu temizler (test izolasyonu ve /new icin).
void memory_tool_reset_session();

// Test incelemesi icin depo erisimi (R27-U1): kilit altinda alinan TAM kopya
// doner. Eski kilitsiz ham referans API'si (memory_tool_store) kaldirildi:
// uretimde cagirani yoktu ve UI is parcasindan tur calisirken okumak veri
// yarisidir (r19-K02). Uretim gorunumu icin memory_tool_snapshot() kullanin.
MemoryStore memory_tool_store_copy();

// r19-K02: depo görünümünün kilit altında alınan anlık kopyası. Tur çalışırken
// işçi memory_tool() çağrıları vektörleri yeniden ayırsa bile dönen değer
// güvenlidir (ham referans değil, kopya).
struct MemorySnapshot {
    bool enabled = true;
    size_t entry_count = 0;
    size_t used_chars = 0;
    size_t limit_chars = 0;
    std::vector<std::string> entries;
};

MemorySnapshot memory_tool_snapshot(const std::string &target);

} // namespace rasat

#endif
