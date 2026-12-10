// Rasat Agent — oturum JSONL satır kodlama/çözme (v0.0.4).
// SAF katman: <windows.h> yok, dosya erişimi yok, saat okumaz (timestamp çağırandan
// gelir). Platform (session_file) bu saf katmanın ürettiği tek satırı diske yazar.
//
// Dosya biçimi (Dev-Plan §3.4): `sessions\<16-hex-id>.jsonl`, UTF-8 BOM'suz, LF.
// Her satır tek JSON nesnesi:
//   t           : "meta" | "msg" | "event"
//   seq         : dosyada 1'den monoton artan; sıralama ASLA dosya zamanına dayanmaz
//   timestamp   : UTC saniye, ondalıklı ("1765000000.125")
//   message_uid : 32 küçük hex (msg satırlarında; ileride state.db idempotent import anahtarı)
//   msg satırı  : OpenAI mesajını DÜZ taşır (role, content, tool_calls, tool_call_id,
//                 name). Dahili alanlar API'ye geri gönderilen mesaja GİRMEZ; yükleyici
//                 (load_session_text) bunları ayıklar.
#ifndef RASAT_CORE_SESSION_LOG_H
#define RASAT_CORE_SESSION_LOG_H

#include <string>
#include <vector>

namespace rasat {

// Tek satır bayt sınırı. YAZMA (encode/session_file) ve OKUMA (load_session_text)
// AYNI sabiti kullanır: sınırı aşan mesaj diske kısaltılmış/işaretli yazılır, böylece
// yazılan her satır geri okunabilir (yazma/okuma asimetrisi yok).
const size_t kSessionMaxLineBytes = 8u * 1024u * 1024u;
// Oturum dosyası toplam bayt sınırı (okuma ve ekleme aynı sabiti kullanır).
const unsigned long long kSessionMaxFileBytes = 64ull * 1024ull * 1024ull;

// Yükleme sırasında atlanan/bozuk satır ya da tutarsızlık. Metin Türkçe ve kontrol
// karakteri içermez (satır içeriği asla geri taşınmaz).
struct SessionWarning {
    long long line = 0;   // 1 tabanlı satır numarası
    std::string text;
};

struct SessionLoad {
    std::vector<std::string> messages;    // API'ye hazır OpenAI mesajı JSON'ları (dosya sırasıyla)
    std::vector<SessionWarning> warnings; // yarım/bozuk satır, seq bozukluğu, atlanan kayıt
    long long last_seq = 0;               // görülen en büyük seq (0 = hiç yok)
    long long line_count = 0;             // metindeki satır sayısı (yarım son satır dahil)
    long long skipped = 0;                // çözülemeyip atlanan satır sayısı
    bool truncated_tail = false;          // dosya '\n' ile bitmiyordu (yarım son satır atıldı)
};

// UTC saniyeyi ondalıklı metne çevirir: yerel ayardan bağımsız '.', 3 hane
// ("1765000000.125"). Negatif/NaN/sonsuz giriş "0.000" olur.
std::string format_session_timestamp(double timestamp_utc);

// 32 küçük hex ('0'-'9', 'a'-'f') mi?
bool valid_message_uid(const std::string &uid);

// OpenAI mesaj JSON'unu (nesne) msg satırına çevirir: içine t/seq/timestamp/
// message_uid ekler. line_utf8 sonunda '\n' YOKTUR (eklemeyi session_file yapar).
// api_message_json dahili alan içeriyorsa reddedilir (yüklenmiş mesajın tekrar
// yazılması sessizce bozuk satır üretmesin).
// Satır kSessionMaxLineBytes sınırını aşarsa en uzun metin değeri UTF-8 sınırından
// kısaltılır ve " [kisaltildi]" eklenir; kısaltılamazsa satır yazılmaz (hata).
bool encode_msg_line(const std::string &api_message_json, long long seq, double timestamp_utc,
                     const std::string &message_uid, std::string &line_utf8, std::string &error);

// meta/event satırı: fields_json (boş ya da nesne) üst düzeye karıştırılır; dahili
// alan adlarını içeremez. type yalnız "meta" ya da "event".
bool encode_event_line(const char *type, const std::string &fields_json, long long seq,
                       double timestamp_utc, std::string &line_utf8, std::string &error);

// Dosya metnini çözer. Kurallar:
//  - Son satır '\n' ile bitmiyorsa YARIM sayılır: WARN ile atlanır (JSON çözülse bile);
//    önceki satırlar korunur, truncated_tail=true.
//  - Ortadaki çözülemeyen/bozuk satır da atlanır, skipped ve warnings sayılır.
//  - seq geri giderse ya da tekrar ederse uyarı verilir; kayıt korunur (last_seq = en büyük).
//  - Aynı message_uid ikinci kez görülürse kayıt atlanır (idempotent yükleme).
//  - Satır sonundaki '\r' (CRLF ile yazılmış dosya) sessizce yok sayılır.
//  - Bilinmeyen t değeri uyarıyla atlanır.
//  - (R27-U6) msg rol whitelist'i (user/assistant/tool) ve yinelenen JSON
//    anahtarı (iç içe dahil) reddi BU fonksiyonun kendisindedir: çağıran
//    zincire güvenilmez, system/developer satırı ve dup'lı satır atlanır.
SessionLoad load_session_text(const std::string &text_utf8);

} // namespace rasat

#endif
