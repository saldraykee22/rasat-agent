#ifndef RASAT_CORE_STREAM_ACCUM_H
#define RASAT_CORE_STREAM_ACCUM_H

#include <functional>
#include <string>
#include <vector>

#include "sse.h"

struct cJSON;

namespace rasat {

// OpenAI chat.completions akisinda biriken tek bir tool call.
// index: saglayicinin delta.tool_calls[].index degeri; bilinmiyorsa -1.
// Ayni index'e farkli id gelirse yeni cagri sayilir; id'siz devam parcalari
// ayni slota eklenir.
struct ToolCallAccum {
    int index = -1;
    std::string id;        // ilk gelen bos olmayan id
    std::string name;      // "=" ile atanir (delta'lar birlesmez)
    std::string arguments; // "+=" ile birlesir; bos ise finalize'da "{}" olur
    bool invalid_args = true; // gecerli JSON NESNESI olarak dogrulanana kadar gecersiz
};

struct TokenUsage {
    bool present = false;
    long long prompt_tokens = 0;
    long long completion_tokens = 0;
    long long total_tokens = 0;
};

// SSE akisini (OpenAI /chat/completions, stream: true) parca parca isler.
//
// feed() ham bayt alir; icindeki SSE olaylari ayristirilip her "data:" govdesi
// JSON olarak islenir. "data: [DONE]" akisi bitirir; sonrasi yok sayilir.
//
// Durum:
//   complete()   : finish_reason goruldu (degeri ne olursa olsun).
//   truncated()  : akis finish_reason olmadan kesildi veya finish_reason
//                  "length"/"content_filter" (cikti kesildi) ile bitti.
//   rejected()   : akis guvenle calistirilamaz; rejection_reason() nedeni verir
//                  (bilinmeyen/kesici finish_reason, finish sonrasi arac deltasi,
//                  bozuk JSON parcasi, gecersiz arguments/ad, arguments'in
//                  string disinda gelmesi, boyut siniri, SSE/API hatasi...).
//   executable_tool_calls(): yalniz finish_reason
//                  "tool_calls"/"stop"/"function_call" iken, red nedeni yokken,
//                  hic JSON ayristirma hatasi yokken (parse_errors()==0), her
//                  cagrinin adi dolu ve arguments gecerli JSON NESNESI ise TUM
//                  cagrilari dondurur; aksi halde bos liste (kismi tur
//                  calistirilmaz). Bos arguments yalniz tamamlanmis turda "{}"
//                  kabul edilir.
//
// Bellek sinirlari (O2): tek SSE olayi 1 MB, toplam metin (content+reasoning)
// 4 MB, tool_call sayisi 64, tek arguments 1 MB. Asimda akis reddedilir.
class StreamAccumulator {
public:
    static constexpr size_t kMaxEventBytes = 1024 * 1024;
    static constexpr size_t kMaxTextBytes = 4 * 1024 * 1024;
    static constexpr size_t kMaxToolCalls = 64;
    static constexpr size_t kMaxArgumentsBytes = 1024 * 1024;

    typedef std::function<void(const std::string &)> TextHandler;

    StreamAccumulator();

    void reset();
    // Her content parcasinda cagrilir (parca UTF-8 karakter ortasinda bitebilir).
    void set_on_text(TextHandler handler);

    // Ham SSE baytlari (rastgele bolunmus olabilir). end() sonrasi yok sayilir.
    void feed(const char *bytes, size_t len);
    void feed(const std::string &bytes);

    // Tek bir SSE "data:" govdesi (zaten ayristirilmis). "[DONE]" akisi bitirir.
    void feed_data(const std::string &payload);

    // Akis sonu. Idempotent; yarim kalan SSE satirini/olayini isler.
    void end();

    bool complete() const { return finish_seen_; }
    bool truncated() const;
    bool ended() const { return ended_; }
    bool saw_done() const { return saw_done_; }

    const std::string &content() const { return content_; }
    const std::string &reasoning() const { return reasoning_; }
    const std::string &finish_reason() const { return finish_reason_; }
    const std::string &error() const { return error_; }
    const TokenUsage &usage() const { return usage_; }
    size_t parse_errors() const { return parse_errors_; }

    bool rejected() const { return !rejection_reason_.empty(); }
    const std::string &rejection_reason() const { return rejection_reason_; }
    // Akis tam ve temiz bitti, TEK red nedeni arac argumani/adi (finalize_arguments) ise
    // true: agent loop araclari calistirmadan hata sonucu yazip modelin duzeltmesine izin
    // verebilir. Baska her red (bozuk parca, kesilme, gec delta...) false (proje karari).
    bool argument_rejection_only() const {
        return rejection_count_ == 1 && argument_rejection_ && parse_errors_ == 0 &&
               finish_seen_ && error_.empty();
    }

    bool has_tool_calls() const { return !calls_.empty(); }
    std::vector<ToolCallAccum> tool_calls() const { return calls_; }
    std::vector<ToolCallAccum> executable_tool_calls() const;

private:
    void handle_sse_event(const SseEvent &ev);
    void apply_chunk(const std::string &json);
    void apply_delta(const cJSON *delta);
    ToolCallAccum *find_by_id(const std::string &id);
    ToolCallAccum *find_by_index(int index);
    void finalize_arguments();
    void note_rejection(const std::string &reason);
    void abort_stream(const std::string &reason);

    SseParser parser_;
    TextHandler on_text_;

    std::string content_;
    std::string reasoning_;
    std::string finish_reason_;
    std::string error_;
    std::string rejection_reason_;
    size_t rejection_count_ = 0;
    bool argument_rejection_ = false;
    std::vector<ToolCallAccum> calls_;
    TokenUsage usage_;

    size_t parse_errors_ = 0;
    bool finish_seen_ = false;
    bool ended_ = false;
    bool saw_done_ = false;
    bool in_eof_flush_ = false; // end(): bos satirla bitmemis olay isleniyor
};

} // namespace rasat

#endif
