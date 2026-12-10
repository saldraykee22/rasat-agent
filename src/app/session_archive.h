// Oturum arsivi (v0.1): RASAT_HOME\sessions\*.jsonl listesi ve kaldigi yerden surdurme.
// SOZLESME: bu baslik sabit sozlesmedir; uygulama (session_archive.cpp + agent_loop
// restore_history) oturum isçisinin, GUI kullanimi pencere isçisinin isidir. Imzalar
// degistirilmez; ek gerekirse yeni fonksiyon eklenir.
#ifndef RASAT_APP_SESSION_ARCHIVE_H
#define RASAT_APP_SESSION_ARCHIVE_H

#include <string>
#include <vector>

#include "app/app_common.h"
#include "core/agent_loop.h"

namespace rasat {

struct SessionSummary {
    std::string id;                    // dosya adi (".jsonl" olmadan); valid session id
    std::string title;                 // ilk kullanici mesajindan <=50 karakter, tek satir,
                                       // redakte edilmis; yoksa "(bos oturum)"
    unsigned long long modified_unix = 0; // dosyanin son yazim zamani (UTC saniye)
    size_t message_count = 0;          // yuklenebilen mesaj sayisi (sistem istemi haric)
};

// RASAT_HOME\sessions altindaki oturumlar, en yeni once, en cok max_count tane.
// Okuma guvenli yoldan (reparse/hard link reddi, boyut siniri) yapilir; okunamayan
// dosya atlanir (hata degil). sessions klasoru yoksa bos liste + true.
bool list_sessions(const Target &t, size_t max_count, std::vector<SessionSummary> &out,
                   std::string &error);

// Var olan bir oturumu surdurmek icin setup_agent_session'in karsiligi: cfg/ui/notes
// setup_agent_session ile ayni sekilde doldurulur, ancak oturum kaydi YENI dosya
// acmak yerine <id>.jsonl dosyasinin sonuna, seq son degerden devam ederek yazar.
// history_out: AgentSession::restore_history'ye verilecek API mesajlari (sistem
// istemi HARIC, dosya sirasiyla). Bozuk/yarim satirlar atlanir ve notes'a yazilir.
bool setup_resumed_session(const Target &t, const std::string &cwd_utf8,
                           const std::string &session_id, AgentConfig &cfg, AgentUi &ui,
                           std::vector<std::string> &notes,
                           std::vector<std::string> &history_out, std::string &error);

} // namespace rasat

// AgentSession'a eklenecek (agent_loop.h, oturum isçisi):
//   bool restore_history(const std::vector<std::string> &api_messages, std::string &error);
//   - sistem istemini korur, ardina mesajlari ekler; gecersiz JSON/rol reddedilir (false).
//   - tamamlanmamis arac cagrisi (tool_calls'a cevap yoksa) kirpilir.

#endif
