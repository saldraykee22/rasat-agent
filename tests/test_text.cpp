// rasat::text + rasat::brief_error birim testleri (harici kutuphane yok).
// sanitize_output (ESC/CSI/C1), UTF-8 sinir kirpma, bolunmus UTF-8 akis birlestirme.
// Basarisizlikta exit 1, sonunda "N/N PASS" yazar.
#include <cstdio>
#include <string>
#include <vector>

#include "../src/core/chat.h"
#include "../src/core/text.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (cond) {                                                          \
            ++g_pass;                                                        \
        } else {                                                             \
            ++g_fail;                                                        \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

static void check_str(const std::string &got, const std::string &want, const char *what, int line) {
    if (got == want) {
        ++g_pass;
        return;
    }
    ++g_fail;
    std::printf("FAIL %s:%d: %s\n  beklenen: \"%s\"\n  gelen  : \"%s\"\n", __FILE__, line, what,
                want.c_str(), got.c_str());
}

#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)

namespace {

const char *kEmoji = "\xF0\x9F\x98\x80"; // U+1F600
// "Türkçe çalışma ğüşi" (UTF-8)
const char *kTurkce = "T\xC3\xBCrk\xC3\xA7" "e \xC3\xA7" "al\xC4\xB1" "\xC5\x9Fma "
                      "\xC4\x9F\xC3\xBC\xC5\x9Fi";

// UTF-8 dizisi tam mi: son bayt tek basina kalan bir bas bayt degil.
bool utf8_valid_complete(const std::string &s) {
    return rasat::utf8_complete_len(s) == s.size();
}

// Gercek akis tampon mantigi: text.cpp Utf8StreamBuffer (console_write_stream'in
// kullanacagi sinif). Test uretim kodunun kendisini cagirir; kopya yok.
std::string merge_chunks(const std::vector<std::string> &chunks, size_t &held_max) {
    rasat::Utf8StreamBuffer buf;
    std::string out;
    held_max = 0;
    for (size_t i = 0; i < chunks.size(); ++i) {
        out += buf.feed(chunks[i]);
        if (buf.pending_size() > held_max)
            held_max = buf.pending_size();
    }
    out += buf.flush();
    if (buf.pending_size() != 0)
        held_max = 0xFFFFFFFFu; // flush sonrasi tampon bos olmali
    return out;
}

std::string run_stream_sanitizer(const std::vector<std::string> &chunks, size_t &max_pending) {
    rasat::StreamSanitizer san;
    std::string out;
    max_pending = 0;
    for (size_t i = 0; i < chunks.size(); ++i) {
        out += san.feed(chunks[i]);
        if (san.pending_size() > max_pending)
            max_pending = san.pending_size();
    }
    out += san.flush();
    if (san.pending_size() != 0)
        max_pending = 0xFFFFFFFFu;
    return out;
}

} // namespace

int main() {
    // --- sanitize_output: C0 / ESC / CSI -----------------------------------
    CHECK_STR(rasat::sanitize_output("a\x1b[31mb\x1b[0mc"), "abc");
    CHECK_STR(rasat::sanitize_output("\x1b[1;31mKIRMIZI\x1b[0m"), "KIRMIZI");
    CHECK_STR(rasat::sanitize_output("\x1b[?25lX\x1b[?25h"), "X");
    CHECK_STR(rasat::sanitize_output("a\x01\x02\x1F\x7F" "b"), "ab");
    CHECK_STR(rasat::sanitize_output("satir1\nsatir2\tson"), "satir1\nsatir2\tson");
    CHECK_STR(rasat::sanitize_output("CR\rLF\r\n"), "CRLF\n");
    CHECK_STR(rasat::sanitize_output("tek\x1b"), "tek"); // tek basina ESC

    // --- sanitize_output: 8-bit C1 (U+0080..U+009F) -----------------------
    CHECK_STR(rasat::sanitize_output("\xC2\x80" "A\xC2\x9F"), "A");
    CHECK_STR(rasat::sanitize_output("\xC2\x9B" "31mY"), "Y");        // C1 CSI
    CHECK_STR(rasat::sanitize_output("\xC2\x9B" "1;31mZ\xC2\x9B" "0m"), "Z");
    // R6-U2 sonrasi 0x9F APC baslaticisi oldugundan tek-bayt C1 testi 0x80/0x99 ile
    // yapilir; ham 0x9F govdesiyle silinir.
    CHECK_STR(rasat::sanitize_output("ham\x80\x99" "bayt"), "hambayt");
    CHECK_STR(rasat::sanitize_output("ham\x80\x9F" "bayt"), "ham");

    // --- sanitize_output: OSC (ESC ] ...) ve ham 8-bit 0x9B (Y10) ---------
    CHECK_STR(rasat::sanitize_output("\x1b]0;baslik\x07ok"), "ok");        // OSC + BEL
    CHECK_STR(rasat::sanitize_output("\x1b]8;;http://x\x1b\\bag"), "bag"); // OSC + ST (ESC \)
    CHECK_STR(rasat::sanitize_output("a\x1b]0;yarim"), "a");               // kapanmamis OSC
    CHECK_STR(rasat::sanitize_output("\x9B" "1;31mX"), "X");               // ham 8-bit CSI
    CHECK_STR(rasat::sanitize_output("a\x9B" "1;2Hc"), "ac");              // ham CSI govdesi
    CHECK_STR(rasat::sanitize_output("\xC2\x9D" "0;t\xC2\x9C" "Y"), "Y");  // UTF-8 OSC + ST
    CHECK_STR(rasat::sanitize_output("\x1b]0;a\x1bXb"), "");               // bozuk OSC: yutulur
    CHECK_STR(rasat::sanitize_output("ESC\x1b\x07son"), "ESCson");         // tek ESC + BEL

    // --- sanitize_output: gecerli cok baytli UTF-8 korunur ----------------
    CHECK_STR(rasat::sanitize_output(kTurkce), std::string(kTurkce));
    CHECK_STR(rasat::sanitize_output(std::string("emoji ") + kEmoji), std::string("emoji ") + kEmoji);
    CHECK_STR(rasat::sanitize_output(std::string(kTurkce) + "\x1b[31m!" + kEmoji),
              std::string(kTurkce) + "!" + kEmoji);

    // --- utf8_decode / utf8_complete_len ----------------------------------
    unsigned cp = 0;
    CHECK(rasat::utf8_decode("A", 0, cp) == 1 && cp == 'A');
    CHECK(rasat::utf8_decode("ç", 0, cp) == 2 && cp == 0xE7);
    CHECK(rasat::utf8_decode(std::string(kEmoji), 0, cp) == 4 && cp == 0x1F600);
    CHECK(rasat::utf8_decode("\xC3", 0, cp) == 0);        // yarim
    CHECK(rasat::utf8_decode("\xC3\x28", 0, cp) == 0);    // bozuk devam bayti
    CHECK(rasat::utf8_decode("\xC0\xAF", 0, cp) == 0);    // overlong
    CHECK(rasat::utf8_decode("\xED\xA0\x80", 0, cp) == 0); // vekil (surrogate)

    CHECK(rasat::utf8_complete_len("") == 0);
    CHECK(rasat::utf8_complete_len("abc") == 3);
    CHECK(rasat::utf8_complete_len(std::string("a\xC3")) == 1);
    CHECK(rasat::utf8_complete_len("\xC3") == 0);
    CHECK(rasat::utf8_complete_len("ç") == 2);
    CHECK(rasat::utf8_complete_len(std::string(kEmoji) + "\xF0\x9F") == 4);
    CHECK(rasat::utf8_complete_len("\xFF") == 1); // gecersiz bayt da ilerler

    // --- utf8_truncate: sinirda bolmez ------------------------------------
    CHECK_STR(rasat::utf8_truncate("abc", 2), "ab");
    CHECK_STR(rasat::utf8_truncate("abc", 5), "abc");
    CHECK_STR(rasat::utf8_truncate("aç", 2), "a");   // 2. bayt devam bayti
    CHECK_STR(rasat::utf8_truncate("aç", 3), "aç");
    CHECK_STR(rasat::utf8_truncate("aç", 0), "");
    for (size_t cut = 0; cut <= std::string(kTurkce).size(); ++cut) {
        std::string t = rasat::utf8_truncate(kTurkce, cut);
        CHECK(utf8_valid_complete(t)); // her kesim gecerli UTF-8 olmali
    }

    // --- bolunmus UTF-8 akis birlestirme ----------------------------------
    const std::string full = std::string(kTurkce) + " " + kEmoji + " son\n";
    {
        size_t held = 0;
        std::string merged = merge_chunks(std::vector<std::string>(1, full), held);
        CHECK_STR(merged, full);
        CHECK(held == 0);
    }
    // Her olasi tek baytlik bolunme noktasi.
    for (size_t cut = 0; cut <= full.size(); ++cut) {
        std::vector<std::string> chunks;
        chunks.push_back(full.substr(0, cut));
        chunks.push_back(full.substr(cut));
        size_t held = 0;
        CHECK_STR(merge_chunks(chunks, held), full);
        CHECK(held <= 3); // en fazla 3 bayt bekletilir (4 baytlik dizi)
    }
    // Rastgele 1..5 baytlik parcalar.
    {
        unsigned seed = 12345u;
        for (int round = 0; round < 50; ++round) {
            std::vector<std::string> chunks;
            size_t pos = 0;
            while (pos < full.size()) {
                seed = seed * 1664525u + 1013904223u;
                size_t take = 1 + (seed % 5);
                if (take > full.size() - pos)
                    take = full.size() - pos;
                chunks.push_back(full.substr(pos, take));
                pos += take;
            }
            size_t held = 0;
            CHECK_STR(merge_chunks(chunks, held), full);
        }
    }
    // Bozuk baytlar akisi kilitlemez.
    {
        size_t held = 0;
        CHECK_STR(merge_chunks(std::vector<std::string>(1, std::string("a\xFF" "b")), held),
                  std::string("a\xFF" "b"));
    }

    // --- Utf8StreamBuffer: parca/akis sozlesmesi ---------------------------
    {
        rasat::Utf8StreamBuffer buf;
        CHECK_STR(buf.feed(""), "");
        CHECK(buf.pending_size() == 0);
        CHECK_STR(buf.feed("abc"), "abc");
        CHECK(buf.pending_size() == 0);
        // 4 baytlik dizi 2+2 bolunmus: ilk parca yarim, ikincide tamamlanir.
        std::string emoji(kEmoji);
        CHECK_STR(buf.feed(emoji.substr(0, 2)), "");
        CHECK(buf.pending_size() == 2);
        CHECK_STR(buf.feed(emoji.substr(2)), emoji);
        CHECK(buf.pending_size() == 0);
        // Akis sonu: yarim dizi de (yedek olarak) iade edilir.
        CHECK_STR(buf.feed(emoji.substr(0, 3)), "");
        CHECK_STR(buf.flush(), emoji.substr(0, 3));
        CHECK(buf.pending_size() == 0);
        CHECK_STR(buf.flush(), "");
    }

    // --- utf8_to_utf16: vekil cifti dogru kodlanir -------------------------
    {
        std::wstring w = rasat::utf8_to_utf16(kEmoji);
        CHECK(w.size() == 2);
        CHECK(w.size() == 2 && w[0] == 0xD83D && w[1] == 0xDE00);
        CHECK(rasat::utf8_to_utf16("").empty());
        CHECK(rasat::utf8_to_utf16("\xFF").size() == 1); // yedek '?'
    }

    // --- brief_error: UTF-8 sinirinda kirpar ------------------------------
    {
        std::string body = "{\"error\":{\"message\":\"çalışma hatası\"}}";
        std::string brief = rasat::brief_error(body, 5);
        bool ends = brief.size() >= 3 && brief.compare(brief.size() - 3, 3, "...") == 0;
        CHECK(ends);
        std::string prefix = ends ? brief.substr(0, brief.size() - 3) : brief;
        CHECK(utf8_valid_complete(prefix));
        CHECK(prefix.size() <= 5);
    }
    {
        // JSON degil: ham govde de sinirda kirpilir.
        std::string body = "Türkçe ham hata gövdesi";
        std::string brief = rasat::brief_error(body, 7);
        bool ends = brief.size() >= 3 && brief.compare(brief.size() - 3, 3, "...") == 0;
        CHECK(ends);
        std::string prefix = ends ? brief.substr(0, brief.size() - 3) : brief;
        CHECK(utf8_valid_complete(prefix));
        CHECK(prefix.size() <= 7);
    }
    {
        // Sinir tam karakter sonuna denk gelirse fazladan bayt atilmaz.
        std::string body = "{\"error\":{\"message\":\"çalışma\"}}";
        CHECK_STR(rasat::brief_error(body, 10), "çalışma"); // 10 bayt: kirpma yok
        CHECK_STR(rasat::brief_error(body, 7), "çalı...");  // ş bolunmez, geri cekilir
    }

    // --- utf16_chunk_len: vekil cifti bolunmez ----------------------------
    {
        std::wstring w;
        for (int i = 0; i < 8191; ++i)
            w.push_back(L'a');
        w.push_back((wchar_t)0xD83D); // yuksek vekil tam sinirda
        w.push_back((wchar_t)0xDE00);
        w.push_back(L'b');
        size_t first = rasat::utf16_chunk_len(w, 0, 8192);
        CHECK(first == 8191); // ciftin ilk yarisi disarida birakildi
        CHECK(!(w[first - 1] >= 0xD800 && w[first - 1] <= 0xDBFF));
        size_t second = rasat::utf16_chunk_len(w, first, 8192);
        CHECK(second == 3); // ciftin tamami + 'b'
        // Parcalar birlestirildiginde metin aynen korunur.
        std::wstring joined = w.substr(0, first) + w.substr(first, second);
        CHECK(joined == w);
        CHECK(rasat::utf16_chunk_len(w, w.size(), 8192) == 0);
        CHECK(rasat::utf16_chunk_len(w, 0, 4) == 4); // sinirda vekil yok
    }

    // --- R6-O2: skip_string_seq UTF-8 0x9C yanlis ST degil -----------------
    CHECK_STR(rasat::sanitize_output("\x1b]0;\xC3\x9Cnvan\x07ok"), "ok");
    CHECK_STR(rasat::sanitize_output("\x1b]8;;https://ex.com/\xC3\x9Cgizli\x1b\\gorunen"),
              "gorunen");
    CHECK_STR(rasat::sanitize_output("\x1b]0;a\xE2\x80\x9Cleaked\x07ok"), "ok");
    CHECK_STR(rasat::sanitize_output("\x1bP+q\xC3\x9CSECRET\x1b\\ok"), "ok");
    CHECK_STR(rasat::sanitize_output("\x1b^pm\xC3\x9Cx\x07ok"), "ok");
    CHECK_STR(rasat::sanitize_output("\x1b_apc\xC3\x9Cx\x07ok"), "ok");
    CHECK_STR(rasat::sanitize_output("\x1b]0;baslik\x9Cok"), "ok");     // ham 8-bit ST
    CHECK_STR(rasat::sanitize_output("\x1b]0;baslik\xC2\x9Cok"), "ok"); // UTF-8 C2 9C ST
    CHECK_STR(rasat::sanitize_output("\x1b]0;\xC3\xC2\x9Cok"), "ok");   // bozuk C3 + C2 9C ST

    // --- R6-U2: 0x90/0x9D/0x9E/0x9F (ham ve UTF-8 C2 xx) govdeleri silinir -
    CHECK_STR(rasat::sanitize_output("\x9D" "0;baslik\x07ok"), "ok");
    CHECK_STR(rasat::sanitize_output("\x90" "dcs_body\x1b\\ok"), "ok");
    CHECK_STR(rasat::sanitize_output("\x9E" "pm_body\x9Cok"), "ok");
    CHECK_STR(rasat::sanitize_output("\x9F" "apc_body\x07ok"), "ok");
    CHECK_STR(rasat::sanitize_output("\xC2\x90" "dcs_body\xC2\x9Cok"), "ok");
    CHECK_STR(rasat::sanitize_output("\xC2\x9E" "pm_body\x07ok"), "ok");
    CHECK_STR(rasat::sanitize_output("\xC2\x9F" "apc_body\x1b\\ok"), "ok");
    CHECK_STR(rasat::sanitize_output("\x90" "secret"), "");
    CHECK_STR(rasat::sanitize_output("\xC2\x9F" "secret"), "");

    // --- R6-O1: StreamSanitizer parca sinirinda UTF-8 + ESC/CSI/OSC/DCS ----
    {
        size_t max_p = 0;
        std::vector<std::string> c;

        c.clear(); c.push_back("da\xC4"); c.push_back("\x9F");
        CHECK_STR(run_stream_sanitizer(c, max_p), "da\xC4\x9F"); // dağ

        c.clear(); c.push_back("i\xC5"); c.push_back("\x9F");
        CHECK_STR(run_stream_sanitizer(c, max_p), "i\xC5\x9F"); // iş

        c.clear(); c.push_back("T\xC3"); c.push_back("\x9Crk");
        CHECK_STR(run_stream_sanitizer(c, max_p), "T\xC3\x9Crk"); // Türk

        c.clear(); c.push_back("T\xC3"); c.push_back("\x9Brk");
        CHECK_STR(run_stream_sanitizer(c, max_p), "T\xC3\x9Brk"); // TÛrk (0x9B devam bayti!)

        c.clear(); c.push_back("\xF0"); c.push_back("\x9F\x98\x80");
        CHECK_STR(run_stream_sanitizer(c, max_p), std::string(kEmoji));

        // Parca sinirina denk gelen ESC/CSI/OSC/DCS/C1 dizileri
        c.clear(); c.push_back("\x1b"); c.push_back("[31mrenk\x1b[0m");
        CHECK_STR(run_stream_sanitizer(c, max_p), "renk");

        c.clear(); c.push_back("\x1b["); c.push_back("1;31mX\x1b[0m");
        CHECK_STR(run_stream_sanitizer(c, max_p), "X");

        c.clear(); c.push_back("\x1b"); c.push_back("]0;\xC3"); c.push_back("\x9Cnvan\x07ok");
        CHECK_STR(run_stream_sanitizer(c, max_p), "ok");

        c.clear(); c.push_back("\x1b]0;abc\x1b"); c.push_back("\\son");
        CHECK_STR(run_stream_sanitizer(c, max_p), "son");

        c.clear(); c.push_back("\x1bP+q\xC2"); c.push_back("\x9Cson");
        CHECK_STR(run_stream_sanitizer(c, max_p), "son");

        c.clear(); c.push_back("\xC2"); c.push_back("\x9B" "31mY");
        CHECK_STR(run_stream_sanitizer(c, max_p), "Y");

        c.clear(); c.push_back("\xC2"); c.push_back("\x9D" "0;t\xC2\x9CY");
        CHECK_STR(run_stream_sanitizer(c, max_p), "Y");

        c.clear(); c.push_back("\x1b"); c.push_back("\x1b[31mZ");
        CHECK_STR(run_stream_sanitizer(c, max_p), "Z");

        c.clear(); c.push_back("\x1b"); c.push_back("a");
        CHECK_STR(run_stream_sanitizer(c, max_p), "a");

        c.clear(); c.push_back("a\x1b");
        CHECK_STR(run_stream_sanitizer(c, max_p), "a");

        c.clear(); c.push_back("a\x1b]0;yarim");
        CHECK_STR(run_stream_sanitizer(c, max_p), "a");
    }

    // Ozellik testi: herhangi bir parcalama == sanitize_output(tum)
    {
        const std::string corpus =
            std::string("da\xC4\x9F i\xC5\x9F T\xC3\x9Crk T\xC3\x9Brk ") + kEmoji +
            "\x1b[31mRENK\x1b[0m"
            "\x1b]0;\xC3\x9Cnvan\xE2\x80\x9C\x07" "SONRA"
            "\x1b]8;;https://ex.com/\xC3\x9Cgizli\x1b\\BAG"
            "\x1bP+q\xC3\x9CSECRET\xC2\x9C" "DCS_OK"
            "\xC2\x9B" "1;31mC1CSI"
            "\x9B" "32mRAWCSI"
            "\x9D" "0;osc\x07RAWOSC"
            "\xC2\x90" "dcs\x1b\\UTF8DCS"
            "\n\t\x1b" "tek\x1b";
        const std::string expected = rasat::sanitize_output(corpus);

        // Tum tek bayt kesim noktalari
        for (size_t cut = 0; cut <= corpus.size(); ++cut) {
            std::vector<std::string> chunks;
            chunks.push_back(corpus.substr(0, cut));
            chunks.push_back(corpus.substr(cut));
            size_t max_p = 0;
            CHECK_STR(run_stream_sanitizer(chunks, max_p), expected);
            CHECK(max_p <= rasat::StreamSanitizer::kMaxPendingBytes);
        }

        // Bircok tohum ile rastgele parcalama (0..6 bayt)
        const unsigned seeds[] = {1u, 42u, 1337u, 98765u, 0xCAFEBABEu};
        for (size_t si = 0; si < sizeof(seeds) / sizeof(seeds[0]); ++si) {
            unsigned seed = seeds[si];
            for (int round = 0; round < 20; ++round) {
                std::vector<std::string> chunks;
                size_t pos = 0;
                while (pos < corpus.size()) {
                    seed = seed * 1664525u + 1013904223u;
                    size_t take = seed % 7; // 0..6 (bos parcalar dahil)
                    if (take > corpus.size() - pos)
                        take = corpus.size() - pos;
                    chunks.push_back(corpus.substr(pos, take));
                    pos += take;
                }
                size_t max_p = 0;
                CHECK_STR(run_stream_sanitizer(chunks, max_p), expected);
                CHECK(max_p <= rasat::StreamSanitizer::kMaxPendingBytes);
            }
        }

        // clear() durumu sifirlar
        rasat::StreamSanitizer san;
        (void)san.feed("\x1b]0;yarim");
        san.clear();
        CHECK(san.pending_size() == 0);
        CHECK_STR(san.feed("temiz") + san.flush(), "temiz");
    }

    // --- R7-K3a: Unicode bidi/bicim denetimleri akistan silinir -----------
    {
        const char *ctrl[] = {
            "\xD8\x9C",     // U+061C ALM
            "\xE2\x80\x8E", // U+200E LRM
            "\xE2\x80\x8F", // U+200F RLM
            "\xE2\x80\xAA", // U+202A LRE
            "\xE2\x80\xAB", // U+202B RLE
            "\xE2\x80\xAC", // U+202C PDF
            "\xE2\x80\xAD", // U+202D LRO
            "\xE2\x80\xAE", // U+202E RLO
            "\xE2\x81\xA6", // U+2066 LRI
            "\xE2\x81\xA7", // U+2067 RLI
            "\xE2\x81\xA8", // U+2068 FSI
            "\xE2\x81\xA9", // U+2069 PDI
            "\xE2\x80\xA8", // U+2028 LS
            "\xE2\x80\xA9", // U+2029 PS
        };
        for (size_t k = 0; k < sizeof(ctrl) / sizeof(ctrl[0]); ++k)
            CHECK_STR(rasat::sanitize_output(std::string("a") + ctrl[k] + "b"), "ab");
        {
            // Bolunmus dizi (parca siniri) da silinir.
            std::vector<std::string> c;
            size_t max_p = 0;
            c.push_back("x\xE2\x80");
            c.push_back("\xAE" "y");
            CHECK_STR(run_stream_sanitizer(c, max_p), "xy");
        }
        // Komsu gorunur karakterler korunur (U+2027, U+0627).
        CHECK_STR(rasat::sanitize_output("\xE2\x80\xA7" "k"), "\xE2\x80\xA7" "k");
        CHECK_STR(rasat::sanitize_output("\xD8\xA7" "x"), "\xD8\xA7" "x");
        // Her kesim noktasinda ayni sonuc.
        const std::string bidi_corpus =
            std::string("a\xE2\x80\xAE" "b\xD8\x9C" "c\xE2\x81\xA6" "d\xE2\x80\xA8" "e");
        for (size_t cut = 0; cut <= bidi_corpus.size(); ++cut) {
            std::vector<std::string> ch;
            ch.push_back(bidi_corpus.substr(0, cut));
            ch.push_back(bidi_corpus.substr(cut));
            size_t max_p = 0;
            CHECK_STR(run_stream_sanitizer(ch, max_p), "abcde");
        }
    }

    // --- R7-O6: kapanmamis kStr dizisi tavanla sinirlanir -------------------
    {
        const std::string body(5000, 'x');
        const std::string full = std::string("\x1b]0;") + body + "\nGORUNUR";
        const std::string expected = std::string(906, 'x') + "\nGORUNUR";
        CHECK_STR(rasat::sanitize_output(full), expected);
        // Tavan altindaki (4000 bayt) OSC hala BEL ile tamamen yutulur.
        CHECK_STR(rasat::sanitize_output(std::string("\x1b]0;") + std::string(4000, 'y') +
                                         "\x07" "ok"),
                  "ok");
        // Her parca boyunda akis sonucu tek-seferlik sonuca esit.
        const size_t steps[] = {1, 97, 4096, 4097, 5000};
        for (size_t si = 0; si < sizeof(steps) / sizeof(steps[0]); ++si) {
            std::vector<std::string> ch;
            for (size_t pos = 0; pos < full.size(); pos += steps[si])
                ch.push_back(full.substr(pos, steps[si]));
            size_t max_p = 0;
            CHECK_STR(run_stream_sanitizer(ch, max_p), expected);
            CHECK(max_p <= rasat::StreamSanitizer::kMaxPendingBytes);
        }
    }

    // --- R7-U4: bozuk devam baytli yarim dizi beklemez ----------------------
    CHECK(rasat::utf8_complete_len(std::string("\xE0" "a")) == 2);
    CHECK(rasat::utf8_complete_len(std::string("\xF0\x9F" "A")) == 3);
    CHECK(rasat::utf8_complete_len("\xE2\x80") == 0); // gercek yarim dizi beklenir
    {
        rasat::Utf8StreamBuffer b;
        CHECK_STR(b.feed("\xE0"), "");
        CHECK_STR(b.feed("a"), "\xE0" "a");
        CHECK(b.pending_size() == 0);
        CHECK_STR(b.feed("\xE2\x80"), "");
        CHECK_STR(b.feed("\x9C"), "\xE2\x80\x9C");
        CHECK(b.pending_size() == 0);
    }

    // --- R7-U1: yedek kesim vekil cifti / CRLF ortasini bolmez ---------------
    {
        std::wstring w = L"ab";
        w.push_back((wchar_t)0xD83D);
        w.push_back((wchar_t)0xDE00);
        w += L"c";
        CHECK(rasat::utf16_safe_cut(w, 3) == 4); // dusuk vekil basinda: cift atlanir
        CHECK(rasat::utf16_safe_cut(w, 2) == 2); // cift basi: dokunma
        CHECK(rasat::utf16_safe_cut(w, 0) == 0);
        CHECK(rasat::utf16_safe_cut(w, w.size()) == w.size());
        std::wstring crlf = L"x\r\ny";
        CHECK(rasat::utf16_safe_cut(crlf, 2) == 3); // \r\n ortasindan kesme yok
        CHECK(rasat::utf16_safe_cut(crlf, 1) == 1);
        CHECK(rasat::utf16_safe_cut(crlf, 3) == 3);
    }

    // --- R10-K02: escape_for_display kayipsiz gorunur kacis ----------------
    {
        // ESC/CSI ve BEL silinmez; gorunur kacisa cevrilir.
        CHECK_STR(rasat::escape_for_display("a\x1b[31mb\x07" "c"), "a\\x1B[31mb\\x07c");
        // denetim K02 bonus komutu (CALISTIRILMAZ; yalniz metin): OSC dizisi tam gorunur.
        CHECK_STR(rasat::escape_for_display("echo ok \x1b] & net user & echo \x07"),
                  "echo ok \\x1B] & net user & echo \\x07");
        // C0/DEL/tab: '\n' korunur, '\t' gorunur, digerleri \xNN.
        CHECK_STR(rasat::escape_for_display("a\tb\nc\rd\x01\x1F\x7F"),
                  "a\\tb\nc\\x0D" "d\\x01\\x1F\\x7F");
        // C1 (gecerli UTF-8): U+009D / U+009C.
        CHECK_STR(rasat::escape_for_display("\xC2\x9D" "0;t\xC2\x9C" "x"),
                  "\\u009D" "0;t\\u009C" "x");
        // Bidi/gizleyici kod noktalari.
        CHECK_STR(rasat::escape_for_display("a\xE2\x80\xAE" "b"), "a\\u202Eb");
        CHECK_STR(rasat::escape_for_display("\xE2\x80\x8B") , "\\u200B");  // ZWSP
        CHECK_STR(rasat::escape_for_display("\xEF\xBB\xBF"), "\\uFEFF");  // BOM
        CHECK_STR(rasat::escape_for_display("\xC2\xAD"), "\\u00AD");      // soft hyphen
        CHECK_STR(rasat::escape_for_display("\xF3\xA0\x80\x81"), "\\uE0001"); // TAG
        CHECK_STR(rasat::escape_for_display("a\xE2\x80\x8F" "b\xE2\x81\xA9" "c"),
                  "a\\u200F" "b\\u2069" "c");
        CHECK_STR(rasat::escape_for_display("\xD8\x9C"), "\\u061C"); // ALM (bidi)
        // Gecersiz UTF-8 baytlari \xNN; kayipsiz ilerleme.
        CHECK_STR(rasat::escape_for_display("a\xFF" "b\xC3"), "a\\xFF" "b\\xC3");
        CHECK_STR(rasat::escape_for_display("\x80\x9F"), "\\x80\\x9F");
        // Gecerli Turkce ve emoji AYNEN kalir.
        CHECK_STR(rasat::escape_for_display(kTurkce), std::string(kTurkce));
        CHECK_STR(rasat::escape_for_display(std::string(kTurkce) + " " + kEmoji),
                  std::string(kTurkce) + " " + kEmoji);
        // Cikti gecerli UTF-8 ve hic ESC bayti icermez.
        const std::string esc_out = rasat::escape_for_display(
            std::string("x\x1b]0;\xC2\x9D\xE2\x80\xAE\xFF") + kTurkce + kEmoji);
        CHECK(utf8_valid_complete(esc_out));
        CHECK(esc_out.find('\x1B') == std::string::npos);
    }

    // --- R11-U01: eksik gorunmez/ayirici kod noktalari da kacislanir --------
    {
        // denetim R11 TEST 2: eskiden ham gecen kod noktalari artik \uNNNN olur.
        CHECK_STR(rasat::escape_for_display("\xE2\x80\xA8"), "\\u2028");      // LS
        CHECK_STR(rasat::escape_for_display("\xE2\x80\xA9"), "\\u2029");      // PS
        CHECK_STR(rasat::escape_for_display("\xE2\x81\xAA"), "\\u206A");      // ISS
        CHECK_STR(rasat::escape_for_display("\xE2\x81\xAF"), "\\u206F");      // IA
        CHECK_STR(rasat::escape_for_display("\xEF\xBF\xB9"), "\\uFFF9");      // IAA
        CHECK_STR(rasat::escape_for_display("\xEF\xBF\xBB"), "\\uFFFB");      // IAT
        CHECK_STR(rasat::escape_for_display("\xCD\x8F"), "\\u034F");          // CGJ
        CHECK_STR(rasat::escape_for_display("\xE1\x85\x9F"), "\\u115F");      // Hangul filler
        CHECK_STR(rasat::escape_for_display("\xE1\x85\xA0"), "\\u1160");      // Hangul filler
        CHECK_STR(rasat::escape_for_display("\xE1\xA0\x8E"), "\\u180E");      // MVS
        CHECK_STR(rasat::escape_for_display("\xE3\x85\xA4"), "\\u3164");      // Hangul filler
        CHECK_STR(rasat::escape_for_display("\xEF\xBE\xA0"), "\\uFFA0");      // HF Hangul filler
        CHECK_STR(rasat::escape_for_display("\xEF\xB8\x80"), "\\uFE00");      // VS1
        CHECK_STR(rasat::escape_for_display("\xEF\xB8\x8F"), "\\uFE0F");      // VS16
        CHECK_STR(rasat::escape_for_display("\xF3\xA0\x84\x80"), "\\uE0100"); // VS17
        CHECK_STR(rasat::escape_for_display("\xF3\xA0\x87\xAF"), "\\uE01EF"); // VS256
        // Komsu gorunur kod noktalari korunur (U+3165, U+2069..206A siniri).
        CHECK_STR(rasat::escape_for_display("\xE3\x85\xA5"), "\xE3\x85\xA5");
        CHECK_STR(rasat::escape_for_display("\xE2\x81\xA9" "x"), "\\u2069x");
        // Cok baytli gizleyici ortasindan bolunmez: cikti gecerli UTF-8.
        CHECK(utf8_valid_complete(rasat::escape_for_display("\xE2\x80\xA8\xE2\x81\xAF")));
    }

    // --- R11-U01: onay kacisi tek mantiksal satir ---------------------------
    {
        // Ham '\n' gorunur "\\n" olur: sahte transcript satiri uretilemez.
        CHECK_STR(rasat::escape_for_approval("ok\n  [ok]\nKullanici: merhaba"),
                  "ok\\n  [ok]\\nKullanici: merhaba");
        CHECK(rasat::escape_for_approval(std::string("a\nb")).find('\n') == std::string::npos);
        // Diger kacislar escape_for_display ile ayni kalir.
        CHECK_STR(rasat::escape_for_approval("a\tb\rc\x1b\n"), "a\\tb\\x0D" "c\\x1B\\n");
        CHECK_STR(rasat::escape_for_approval(std::string(kTurkce) + "\n" + kEmoji),
                  std::string(kTurkce) + "\\n" + kEmoji);
        CHECK_STR(rasat::escape_for_approval("\xE2\x80\xA8" "\n"), "\\u2028\\n");
        CHECK_STR(rasat::escape_for_approval(""), "");
        // escape_for_display davranisi degismedi: '\n' orada aynen korunur.
        CHECK_STR(rasat::escape_for_display("a\nb"), "a\nb");
    }

    // --- R10-K02: wrap_display_lines metni atmaz, UTF-8 bolmez ------------
    {
        const std::string long_ascii(500, 'A');
        const std::string w = rasat::wrap_display_lines(long_ascii, 40);
        std::string joined;
        size_t line_len = 0;
        bool width_ok = true;
        for (size_t k = 0; k < w.size(); ++k) {
            if (w[k] == '\n') {
                line_len = 0;
                continue;
            }
            joined.push_back(w[k]);
            if (++line_len > 40)
                width_ok = false;
        }
        CHECK(width_ok);
        CHECK_STR(joined, long_ascii);

        std::string turkish;
        for (int r = 0; r < 40; ++r)
            turkish += std::string(kTurkce) + " ";
        const std::string tw = rasat::wrap_display_lines(turkish, 17);
        std::string tjoined;
        bool all_valid = true;
        size_t start = 0;
        for (;;) {
            size_t nl = tw.find('\n', start);
            std::string part = tw.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
            if (!utf8_valid_complete(part))
                all_valid = false;
            tjoined += part;
            if (nl == std::string::npos)
                break;
            start = nl + 1;
        }
        CHECK(all_valid);
        CHECK_STR(tjoined, turkish);

        CHECK_STR(rasat::wrap_display_lines("kisa", 40), "kisa");
        CHECK_STR(rasat::wrap_display_lines("a\nb", 40), "a\nb");
        CHECK_STR(rasat::wrap_display_lines("", 40), "");
    }

    // --- R10-K02: display_preview acik "(+N bayt daha)" isareti -------------
    {
        CHECK_STR(rasat::display_preview("kisa ozet", 200), "kisa ozet");
        const std::string long_text(300, 'Z');
        const std::string prev = rasat::display_preview(long_text, 200);
        CHECK_STR(prev, std::string(200, 'Z') + " (+100 bayt daha)");
        CHECK_STR(rasat::display_preview("a\nb\rc", 200), "a b c");
        // Cok baytli karakter ortadan bolunmez; kalan bayt sayisi acik yazilir.
        std::string iki;
        for (int r = 0; r < 20; ++r)
            iki += "\xC4\xB1"; // 40 bayt
        const std::string pv = rasat::display_preview(iki, 5);
        const std::string marker = " (+36 bayt daha)";
        CHECK(pv.size() >= marker.size() &&
              pv.compare(pv.size() - marker.size(), marker.size(), marker) == 0);
        CHECK(pv.size() == 4 + marker.size());
        CHECK(utf8_valid_complete(pv.substr(0, 4)));
    }

    // --- v0.1: ilerleme satirinda cift ters bolu gosterimi -------------------
    {
        CHECK_STR(rasat::collapse_display_backslashes("C:\\a\\\\b\\c.md"), "C:\\a\\b\\c.md");
        CHECK_STR(rasat::collapse_display_backslashes("C:\\a\\b\\c.md"), "C:\\a\\b\\c.md");
        CHECK_STR(rasat::collapse_display_backslashes("\\\\srv\\\\pay\\\\x"), "\\\\srv\\pay\\x");
        CHECK_STR(rasat::collapse_display_backslashes("\\\\"), "\\\\");
        CHECK_STR(rasat::collapse_display_backslashes(""), "");
        // Ileri bolu ve normal metin degismez.
        CHECK_STR(rasat::collapse_display_backslashes("C:/a//b"), "C:/a//b");
        CHECK_STR(rasat::collapse_display_backslashes("yaz\\n"), "yaz\\n");
    }

    std::printf("%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
