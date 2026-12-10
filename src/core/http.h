#ifndef RASAT_CORE_HTTP_H
#define RASAT_CORE_HTTP_H

#include <cstddef>
#include <string>
#include <vector>

namespace rasat {

// Yanit govdesi ve kabul edilen Content-Length icin ust sinir (K1/O3): 8 MB.
const unsigned long long kMaxBodyLength = 8ULL * 1024ULL * 1024ULL;
// Chunked trailer blogu toplam bayt ust siniri (YU-01): 64 KB.
const size_t kMaxChunkTrailerBytes = 64 * 1024;

struct Header {
    std::string name;
    std::string value;
};

struct ResponseHead {
    int status;
    std::string version;
    std::string reason;
    std::vector<Header> headers;

    ResponseHead() : status(0) {}
    // Ad karsilastirmasi ASCII buyuk/kucuk harf duyarsizdir; ilk eslesmeyi dondurur.
    const std::string *find(const std::string &name) const;
};

// Baslik blogunu (durum satiri + basliklar, sonda bos satir olmadan) ayristirir.
bool parse_response_head(const std::string &block, ResponseHead &out, std::string &err);

enum BodyMode { BODY_NONE, BODY_LENGTH, BODY_CHUNKED, BODY_CLOSE, BODY_INVALID };

// Durum kodu ve basliklara gore govde kodlamasini belirler.
// BODY_INVALID: basliklar celiskili/gecersiz (err dolu) - yanit basarisiz sayilmalidir.
BodyMode detect_body_mode(const ResponseHead &head, unsigned long long &content_length,
                          std::string &err);

// Ham yanit tamponunda ilk nihai (1xx olmayan) baslik blogunu bulur.
// 0: daha fazla veri gerek, 1: bulundu (head_end = govdenin basladigi konum),
// -1: bozuk baslik blogu (err dolu).
int find_response_head(const std::string &raw, size_t &head_end, ResponseHead &head,
                       std::string &err);

// Artimli (stateful) chunked cozucu: veri parca parca beslenir, govde parcalari
// out'a eklenir. Parca sonunda zorunlu CRLF denetlenir; bozuk akista false doner.
class ChunkedDecoder {
public:
    ChunkedDecoder();

    void reset();

    // Yeni veriyi isler. false: akis bozuk (err dolu).
    bool feed(const char *data, size_t len, std::string &out, std::string &err);

    bool complete() const { return state_ == kDone; }

private:
    enum State { kSize, kData, kDataCr, kDataLf, kTrailer, kDone };

    State state_;
    unsigned long long remain_;
    size_t trailer_bytes_;
    std::string line_;
};

// Tek seferlik kolaylik sarmalayici. complete: son parca (trailer sonu) goruldu.
bool decode_chunked(const std::string &in, std::string &out, bool &complete, std::string &err);

} // namespace rasat

#endif
