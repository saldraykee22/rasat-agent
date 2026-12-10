#ifndef RASAT_CORE_SSE_H
#define RASAT_CORE_SSE_H

#include <functional>
#include <string>

namespace rasat {

// Tek bir SSE olayi. Alanlar UTF-8 bayt dizisidir; cozumleme byte tabanlidir,
// bu yuzden cok baytli karakterler parca ortasinda bolunebilir (veri bozulmaz).
struct SseEvent {
    std::string type; // "event:" alani; yoksa bos
    std::string id;   // "id:" alani; yoksa bos (son gorulen id korunur)
    std::string data; // "data:" satirlari '\n' ile birlestirilmis

    // OpenAI akis sonu isareti: data tam olarak "[DONE]".
    bool is_done() const;
};

// SSE (text/event-stream) ayristirici.
//
// - feed() rastgele bolunmus baytlarla cagrilabilir; satir sonlari CRLF, LF
//   veya yalin CR olabilir, hatta CR ve LF ayri parcalarda gelebilir.
// - ':' ile baslayan yorum satirlari yok sayilir; "event:"/"id:" alanlari
//   tutulur, "retry" ve bilinmeyen alanlar atilir.
// - Bos satir olayi bitirir; o olayda en az bir "data:" satiri yoksa olay
//   gonderilmez (SSE spesifikasi).
// - Akis basindaki tek UTF-8 BOM (EF BB BF) atilir (WHATWG SSE).
// - Bellek siniri: tek olayin "data:" toplami kMaxEventBytes, satir sonu
//   olmadan buyuyen tek satir kMaxLineBytes ile sinirlidir. Asilirsa parser
//   durur, overflow() true olur ve olay gonderilmez.
// - "[DONE]" goruldugunde ayni feed() tamponundaki kalan baytlar ve sonraki
//   feed() cagrilari islenmez (bellekte biriktirilmez).
class SseParser {
public:
    // Tek olayin birlesmis "data:" boyutu icin ust sinir (1 MB).
    static constexpr size_t kMaxEventBytes = 1024 * 1024;
    // Satir sonu gelmeden buyuyen tek satir icin ust sinir (olay siniri + pay).
    static constexpr size_t kMaxLineBytes = kMaxEventBytes + 4096;

    typedef std::function<void(const SseEvent &)> Handler;

    SseParser();
    explicit SseParser(Handler handler);

    // Handler'i degistirir; akis durumu korunur.
    void set_handler(Handler handler);

    // Yeni akis icin tum durumu temizler; handler korunur.
    void reset();

    // Rastgele bolunmus baytlari besler.
    void feed(const char *bytes, size_t len);
    void feed(const std::string &bytes);

    // Akis sonu (ornegin ag kesildi). Yarim kalan satiri isler ve varsa
    // tamamlanmamis olayi gonderir.
    // NOT: SSE spesifikasi EOF'ta sonlandiricisiz olayi atar; pratik akislarda
    // veri kaybetmemek icin burada bilincli olarak gonderilir. Cok satirli bir
    // olay yarida kesildiyse gonderilen veri eksik olur; bunu degerlendirmek
    // cagirana aittir (StreamAccumulator akisi truncated sayar).
    void finish();

    // Akisi kalici olarak durdurur (bellek siniri/hata sonrasi).
    void abort();

    bool done_seen() const { return done_seen_; }
    size_t event_count() const { return event_count_; }
    bool overflow() const { return overflow_; }
    bool aborted() const { return aborted_; }

private:
    void process_byte(char c);
    void process_line(const std::string &line);
    void dispatch_event();
    void note_overflow();

    Handler handler_;
    std::string line_;
    std::string data_;
    std::string type_;
    std::string id_;
    std::string bom_buf_;
    size_t data_lines_ = 0;
    bool pending_cr_ = false;
    bool done_seen_ = false;
    size_t event_count_ = 0;
    bool bom_done_ = false;
    bool overflow_ = false;
    bool aborted_ = false;
};

} // namespace rasat

#endif
