// Rasat Agent — slash komutlari (v0.1): CLI sohbeti (`rasat chat`) ve GUI giris
// kutusunun ORTAK ayristiricisi/yurutucusu. Platformdan bagimsiz mantik:
// <windows.h> icermez; yalniz fs_win32'nin saf basligi, redact ve chat_transport.
//
// Komutlar: /help (/yardım), /new (/yeni), /stop (/dur), /model [ad],
// /provider [ad], /effort [seviye], /memory (/hafıza), /yolo [on|off|status],
// /cwd [yol], /test, /resume (/devam) [n|kimlik]; /çıkış|/exit yalniz CLI'de.
// Etki gerektiren komutlar (yeni oturum, calisma klasoru, tur iptali) SlashAction
// olarak doner; gercek uygulama cagiran arayuzundur (tek davranis kaynagi bu modul).
#ifndef RASAT_APP_SLASH_H
#define RASAT_APP_SLASH_H

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "core/approval.h"
#include "core/chat_transport.h"

namespace rasat {

enum class SlashAction {
    None = 0,
    NewSession,  // /new: yeni oturum (gecmis temizlenir)
    StopTurn,    // /stop: calisan turu iptal et (GUI) / CLI: tur yok bilgisi
    ToggleYolo,  // /yolo: onay modu degistirildi (set_mode cagrildi)
    ChangeCwd,   // /cwd: yol dogrulandi; chdir + oturum kurulumu cagirana ait
    ChangeProvider, // /provider: saglayici degisti; yeni oturum cagirana ait
    ResumeSession, // /resume <n|kimlik>: oturum yuklendi (swap resume_session hook'unun isidir)
    ExitChat     // /çıkış, /exit
};

// /resume listesi icin oturum ozeti. Arayuz doldurur (CLI: session_archive);
// tarih slash katmaninda UTC olarak bicimlenir, arayuz ham saniyeyi verir.
struct SlashSessionInfo {
    std::string id;                    // valid session id (16 kucuk hex)
    std::string title;                 // kisa baslik (redakte edilmis)
    unsigned long long modified_unix = 0; // son yazim zamani (UTC saniye)
    size_t message_count = 0;
};

// /memory icin hafiza deposu gorunumu (memur: uygulama katmani).
struct MemoryTargetView {
    bool enabled = true;
    size_t entry_count = 0;
    size_t used_chars = 0;
    size_t limit_chars = 0;
    std::vector<std::string> entries;
};

// /test sonucu: tasima cagrisinin sonucu (+ sure ve kisa ayrinti).
struct SlashPingResult {
    bool ok = false;
    unsigned long ms = 0;
    std::string detail;  // sanitize/redakte edilmemis ham ayrinti (cagiran temizler)
};

// Arayuzun sagladigi yan etkiler. Bos birakilan bir hook gerektiren komut
// kullanilirsa komut reddedilmez; acik hata satiri yazilir.
struct SlashHooks {
    // Bilinen gizli deger (etkin API anahtari). /memory ve /test ciktisi bununla
    // redakte edilir; deger hicbir zaman yazdirilmaz.
    std::string api_key;
    std::function<std::string()> get_model;
    std::function<void(const std::string &model)> set_model;  // yalniz bu oturum
    // v0.1: /provider — saglayici degistirme (yalniz bu oturum). set_provider
    // false + err dondururse (bilinmeyen saglayici / anahtar yok) acik hata yazilir.
    std::function<std::string()> get_provider;
    std::function<bool(const std::string &provider, std::string &err)> set_provider;
    // v0.1: /effort — dusunme seviyesi. get_effort etkin kanonik seviyeyi ("" =
    // varsayilan), effort_options desteklenen seviyeleri dondurur. set_effort
    // girdiyi core/reasoning.h::normalize_effort ile dogrular (bu katman
    // saglayici kaydini bilmez); basarida kanonik degeri out'a yazar.
    std::function<std::string()> get_effort;
    std::function<std::vector<std::string>()> effort_options;
    std::function<bool(const std::string &input, std::string &out, std::string &error)>
        set_effort;
    std::function<std::string()> get_cwd;
    std::function<ApprovalMode()> get_mode;
    std::function<void(ApprovalMode)> set_mode;
    std::function<MemoryTargetView(const std::string &target)> memory;  // "memory" / "user"
    std::function<SlashPingResult()> ping;
    // v1x-ux: /resume — kayitli oturum listesi + yukleme. Hook yoksa komut
    // "bu arayuzde desteklenmiyor" satiriyla reddedilir (GUI yolu). Yukleme
    // basarisizsa (false) mevcut oturum DEGISTIRILMEDEN hata satiri yazilir;
    // basari turev nesnenin swap'i hook'un icinde yapilir.
    std::function<bool(std::vector<SlashSessionInfo> &out, std::string &err)> list_sessions;
    std::function<bool(const std::string &session_id, std::string &err)> resume_session;
    // v0.1.1: /resume engeli (orn. GUI'de ajan turu surerken). Bos olmayan
    // deger komutu reddeder ve neden olarak kullaniciya yazilir; liste/surdurme
    // hook'larina hic gidilmez. Bos/bos hook: engel yok.
    std::function<std::string()> resume_block_reason;
};

struct SlashResult {
    bool handled = false;  // girdi '/' ile basladigi icin komut olarak ele alindi
    SlashAction action = SlashAction::None;
    std::vector<std::string> lines;  // ekrana yazilacak satirlar (UTF-8, redakte)
    std::wstring cwd_abs;            // ChangeCwd: dogrulanmis mutlak yol
    std::string cwd_utf8;            // ChangeCwd: ayni yolun UTF-8 gosterimi
    std::string resume_id;           // ResumeSession: yuklenen oturum kimligi
};

// Ortak yardim listesi (CLI /help ve GUI ayni metni yazar).
std::vector<std::string> slash_help_lines();

// v0.1: komut tablosu — TEK KAYNAK. /help metni ve GUI "/" oneri listesi bu
// tablodan turer. name: slash ile baslayan birincil ad; aliases: "/" dahil
// es anlamlilar; description: tek satir kisa aciklama (UTF-8).
struct SlashCommandInfo {
    std::string name;
    std::vector<std::string> aliases;
    std::string description;
};

std::vector<SlashCommandInfo> slash_commands();

// Model adi: 1..128 bayt, yalniz [A-Za-z0-9._:/#-].
bool slash_model_name_valid(const std::string &name);

// Girdi '/' ile baslamiyorsa handled=false doner ve hicbir sey yapilmaz.
// Bilinmeyen komut: "Bilinmeyen komut: /x — /help".
SlashResult execute_slash_command(const std::string &input, const SlashHooks &hooks);

// /test: modele araçsız, kucuk max_tokens'lu tek istek gonderir; sure ve sonucu
// dondurur. Anahtar tasimanin icinde kalir, bu katman anahtari gormez.
// now_ms: monoton saat (GetTickCount benzeri); 0 ise sure 0 raporlanir.
SlashPingResult run_slash_ping(const std::string &model, const ChatTransport &transport,
                               volatile long *cancel_flag, unsigned long (*now_ms)());

}  // namespace rasat

#endif
