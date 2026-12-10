// Rasat Agent — agent loop sözleşmesi (v0.0.2). Sabit sözleşme; imzaları
// değiştirmek proje kararıdır. Platformdan bağımsız: <windows.h> içermez.
#ifndef RASAT_CORE_AGENT_LOOP_H
#define RASAT_CORE_AGENT_LOOP_H

#include <functional>
#include <memory>
#include <string>

#include "core/approval.h"
#include "core/chat_transport.h"
#include "core/stream_accum.h"
#include "tools/tool_api.h"

namespace rasat {

// Kullanıcının onay cevabı: bu çağrıya evet / bu oturumda AYNI ANAHTARA (terminalde
// birebir komut, write/read'de yol, memory'de işlem özeti) evet / hayır.
enum class ApprovalAnswer { Yes, Session, No };

// Arayüz geri çağrıları. Hepsi isteğe bağlıdır (boş std::function = yok say),
// ask_approval hariç: boşsa her Ask cevabı No sayılır (fail-closed).
// Tüm metinler UTF-8; sunucudan gelen metin ekrana basılmadan önce arayüz tarafında
// sanitize_output ile temizlenir.
struct AgentUi {
    std::function<void(const std::string &)> on_text;      // asistan metin parçası (akış)
    std::function<void(const std::string &)> on_reasoning; // düşünme parçası (gösterim isteğe bağlı)
    std::function<void(const std::string &name, const std::string &args_json)> on_tool_start;
    std::function<void(const std::string &name, const std::string &result_json)> on_tool_end;
    // tool: araç adı; summary: kullanıcıya gösterilecek tek satır (komut / yol + boyut);
    // reason: neden onay istendiği (approval.h reason'ı veya "dosya yazma").
    std::function<ApprovalAnswer(const std::string &tool, const std::string &summary,
                                 const std::string &reason)>
        ask_approval;
    std::function<void(const std::string &)> on_notice; // uyarı / hata satırı
    // v0.0.4: geçmişe eklenen her mesaj (sistem istemi dahil) eklendiği anda OpenAI
    // JSON nesnesi metni olarak verilir (oturum JSONL kaydı). Budama geçmişi
    // değiştirirse kayıt değişmez: disk tam geçmişi tutar.
    std::function<void(const std::string &message_json)> on_history;
    // v0.1 r19-O03: restore_history sonucu (true: geçmiş kuruldu). Sürdürmede oturum
    // yazıcısı yalnız bu çağrıdan SONRA etkinleşir: başarısız sürdürme diske hiçbir
    // şey yazmaz ve gizli sistem istemi satırı arşive tekrar eklenmez.
    std::function<void(bool)> on_restore_done;
};

struct AgentConfig {
    std::string model;            // örn. "deepseek-v4.1-flash"
    std::string reasoning_effort; // v0.1: "" = sağlayıcı varsayılanı (reasoning.h)
    std::string system_prompt;    // boşsa agent_loop.cpp içindeki varsayılan
    ApprovalMode mode = ApprovalMode::Normal;
    int max_iterations = 25;      // bir kullanıcı turunda en çok model çağrısı
    ToolContext tool_ctx;         // cwd, cancel_flag, timeout, çıktı sınırı
    // v0.0.4: retry beklemesi (ms). Boşsa retry yapılmaz (ilk hata dönülür).
    // agent_loop beklemeyi 250 ms dilimlerle çağırır ve her dilimde iptali denetler.
    std::function<void(unsigned ms)> sleep_ms;
    bool prune_enabled = true;    // sıfır-token bağlam budaması (core/prune.h)
};

enum class TurnStatus { Done, Cancelled, MaxIterations, NetworkError, ProtocolError };

struct TurnResult {
    TurnStatus status = TurnStatus::Done;
    std::string error;   // Done dışındaki durumlarda insan okunur Türkçe açıklama
    int iterations = 0;  // yapılan model çağrısı sayısı
    TokenUsage usage;    // turdaki toplam (sağlayıcı verdiyse)
};

class AgentSession {
public:
    AgentSession(const AgentConfig &cfg, ChatTransport transport, const AgentUi &ui);
    ~AgentSession();
    AgentSession(const AgentSession &) = delete;
    AgentSession &operator=(const AgentSession &) = delete;

    // Kullanıcı mesajını ekler, model metinle bitirene ya da durdurma koşuluna kadar
    // döngüyü çalıştırır. İstisna fırlatmaz.
    TurnResult run_turn(const std::string &user_text_utf8);

    void clear();                          // geçmişi sil (sistem istemi kalır)
    // v0.1: oturum arşivinden gelen API mesajlarını geçmişe kurar; sistem istemi
    // KORUNUR (yalnız geçmiş değişir).
    // r19-K01/U01 sıkılaştırması: yinelenen JSON anahtarı (iç içe dahil), geçersiz
    // UTF-8, boş/kimliksiz tool_calls girdisi, yetim tool mesajı ve system rolü
    // fail-closed reddedilir (false + Türkçe hata; geçmiş DEĞİŞMEZ). Mesajlar yalnız
    // izinli alanlardan (role, content, reasoning_content, tool_calls[id,type,
    // function{name,arguments}], tool_call_id, name) TEMİZ yeniden kurulur.
    // Sonda cevapsız tool_calls varsa (tool mesajı eksik) o asistan mesajı ve
    // sonrası kırpılır. Başarıda oturum onayları (session_keys, write/memory
    // oturum onayı) sıfırlanır. Diske yazılmaz (on_history çağrılmaz: satırlar
    // zaten var); sonuç ui.on_restore_done ile bildirilir.
    bool restore_history(const std::vector<std::string> &api_messages, std::string &error);
    void set_mode(ApprovalMode m);
    // v0.1: /model — yalnız bu oturumun isteklerindeki model alanını değiştirir;
    // kalıcı config'e yazmaz. Geçerlilik denetimi çağıranın (app/slash) işidir.
    void set_model(const std::string &model);
    // v0.1 (proje sozlesmesi): bu oturumun dusunme seviyesi ("" = saglayici varsayilani).
    // Gecerlilik denetimi cagiranin isi (reasoning.h supported_efforts).
    void set_reasoning_effort(const std::string &effort);
    std::string reasoning_effort() const;
    ApprovalMode mode() const;
    size_t message_count() const;          // sistem istemi dahil
    std::string messages_json() const;     // test/hata ayıklama: OpenAI messages dizisi

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rasat

#endif
