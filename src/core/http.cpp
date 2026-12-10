#include "http.h"

#include "text.h"

namespace rasat {

const std::string *ResponseHead::find(const std::string &name) const {
    std::string want = lower_ascii(name);
    for (size_t i = 0; i < headers.size(); ++i) {
        if (lower_ascii(headers[i].name) == want)
            return &headers[i].value;
    }
    return 0;
}

bool parse_response_head(const std::string &block, ResponseHead &out, std::string &err) {
    out = ResponseHead();
    size_t pos = 0;
    bool first = true;
    while (pos <= block.size()) {
        size_t nl = block.find('\n', pos);
        std::string line;
        if (nl == std::string::npos) {
            line = block.substr(pos);
            pos = block.size() + 1;
        } else {
            line = block.substr(pos, nl - pos);
            pos = nl + 1;
        }
        line = chomp(line);
        if (first) {
            first = false;
            if (line.empty())
                continue;
            // Y7: yalniz HTTP/1.x durum satiri; kod tam uc rakamdir. atoi'nin
            // "200abc" onekini kabul etmesi protokol dogrulamasi degildir.
            if (line.size() < 12 || line[8] != ' ' ||
                (line.compare(0, 8, "HTTP/1.0") != 0 &&
                 line.compare(0, 8, "HTTP/1.1") != 0)) {
                err = "durum satiri bozuk: " + line;
                return false;
            }
            std::string code = line.substr(9, 3);
            for (size_t k = 0; k < code.size(); ++k) {
                if (code[k] < '0' || code[k] > '9') {
                    err = "gecersiz HTTP durum kodu: " + code;
                    return false;
                }
            }
            if (line.size() > 12 && line[12] != ' ') {
                err = "gecersiz HTTP durum kodu: " + line.substr(9);
                return false;
            }
            out.version = line.substr(0, 8);
            out.status = (code[0] - '0') * 100 + (code[1] - '0') * 10 + (code[2] - '0');
            if (line.size() > 13)
                out.reason = line.substr(13);
            if (out.status < 100 || out.status > 599) {
                err = "gecersiz HTTP durum kodu: " + code;
                return false;
            }
            continue;
        }
        if (line.empty())
            break;
        size_t colon = line.find(':');
        if (colon == std::string::npos) {
            // R9-U1: ':' icermeyen satir (RFC 9112 5.2 obs-fold dahil) reddedilir.
            err = "gecersiz baslik satiri (':' yok)";
            return false;
        }
        // YU-02: RFC 9112 5.1 — baslik adi bos olamaz, bosluk/kontrol karakteri
        // (ve ':' oncesi bosluk) iceremez.
        if (colon == 0) {
            err = "bos baslik adi";
            return false;
        }
        std::string raw_name = line.substr(0, colon);
        for (size_t k = 0; k < raw_name.size(); ++k) {
            unsigned char ch = (unsigned char)raw_name[k];
            if (ch <= 0x20 || ch >= 0x7F) {
                err = "baslik adinda gecersiz karakter";
                return false;
            }
        }
        Header h;
        h.name = raw_name;
        h.value = trim(line.substr(colon + 1));
        out.headers.push_back(h);
    }
    if (out.status == 0) {
        err = "HTTP durum satiri yok";
        return false;
    }
    return true;
}

BodyMode detect_body_mode(const ResponseHead &head, unsigned long long &content_length,
                          std::string &err) {
    content_length = 0;
    err.clear();
    if (head.status == 204 || head.status == 304 || (head.status >= 100 && head.status < 200))
        return BODY_NONE;

    // O3/Y7: coklu Transfer-Encoding basliklarini sirayla birlestir ve virgul
    // tokenlerini tam karsilastir. "notchunked" eslesme degildir; chunked varsa
    // son kodlama olmak zorundadir (aksi fail-closed).
    bool has_te = false;
    std::string te;
    for (size_t i = 0; i < head.headers.size(); ++i) {
        if (!iequals(head.headers[i].name, "Transfer-Encoding"))
            continue;
        if (has_te)
            te += ',';
        te += head.headers[i].value;
        has_te = true;
    }
    if (has_te) {
        bool has_chunked = false;
        size_t pos = 0;
        for (;;) {
            size_t comma = te.find(',', pos);
            std::string token = lower_ascii(trim(
                comma == std::string::npos ? te.substr(pos) : te.substr(pos, comma - pos)));
            if (token.empty()) {
                err = "Transfer-Encoding bos token";
                return BODY_INVALID;
            }
            if (has_chunked) {
                err = "Transfer-Encoding chunked son token degil";
                return BODY_INVALID;
            }
            if (token == "chunked")
                has_chunked = true;
            if (comma == std::string::npos)
                break;
            pos = comma + 1;
        }
        if (has_chunked)
            return BODY_CHUNKED;
    }

    // O3: Content-Length bos/rakam disi/celiskili/8 MB ustu ise gecersizdir.
    bool has_cl = false;
    unsigned long long cl = 0;
    for (size_t i = 0; i < head.headers.size(); ++i) {
        if (!iequals(head.headers[i].name, "Content-Length"))
            continue;
        const std::string &v = head.headers[i].value;
        if (v.empty()) {
            err = "Content-Length bos";
            return BODY_INVALID;
        }
        unsigned long long val = 0;
        for (size_t k = 0; k < v.size(); ++k) {
            char c = v[k];
            if (c < '0' || c > '9') {
                err = "Content-Length gecersiz: " + v;
                return BODY_INVALID;
            }
            val = val * 10 + (unsigned long long)(c - '0');
            if (val > kMaxBodyLength) {
                err = "Content-Length 8 MB sinirini asiyor: " + v;
                return BODY_INVALID;
            }
        }
        if (has_cl && val != cl) {
            err = "celisen Content-Length basliklari";
            return BODY_INVALID;
        }
        has_cl = true;
        cl = val;
    }
    if (has_te)
        return BODY_CLOSE; // chunked disi transfer kodlamasi: baglanti sonuna kadar oku
    if (has_cl) {
        content_length = cl;
        return BODY_LENGTH;
    }
    return BODY_CLOSE;
}

int find_response_head(const std::string &raw, size_t &head_end, ResponseHead &head,
                       std::string &err) {
    size_t pos = 0;
    for (;;) {
        size_t he = raw.find("\r\n\r\n", pos);
        if (he == std::string::npos)
            return 0; // baslik blogu henuz tamamlanmadi
        ResponseHead h;
        std::string perr;
        if (!parse_response_head(raw.substr(pos, he - pos), h, perr)) {
            err = perr;
            return -1;
        }
        pos = he + 4;
        // 1xx ara yanitlari atlanir (101 Switching Protocols haric).
        if (h.status >= 100 && h.status < 200 && h.status != 101)
            continue;
        head = h;
        head_end = pos;
        return 1;
    }
}

namespace {

int hexval(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool parse_size_line(const std::string &line, unsigned long long &size, std::string &err) {
    std::string s = line;
    size_t semi = s.find(';'); // chunk uzantilari yok sayilir
    if (semi != std::string::npos)
        s = s.substr(0, semi);
    s = trim(s);
    if (s.empty()) {
        err = "chunk boyutu bos";
        return false;
    }
    if (s.size() > 15) {
        err = "chunk boyutu gecersiz: " + s;
        return false;
    }
    unsigned long long v = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        int h = hexval(s[i]);
        if (h < 0) {
            err = "chunk boyutu gecersiz: " + s;
            return false;
        }
        if (v > kMaxBodyLength / 16ULL) {
            err = "chunk boyutu 8 MB sinirini asiyor";
            return false;
        }
        v = v * 16 + (unsigned long long)h;
        if (v > kMaxBodyLength) {
            err = "chunk boyutu 8 MB sinirini asiyor";
            return false;
        }
    }
    size = v;
    return true;
}

} // namespace

ChunkedDecoder::ChunkedDecoder() {
    reset();
}

void ChunkedDecoder::reset() {
    state_ = kSize;
    remain_ = 0;
    trailer_bytes_ = 0;
    line_.clear();
}

bool ChunkedDecoder::feed(const char *data, size_t len, std::string &out, std::string &err) {
    size_t i = 0;
    while (i < len && state_ != kDone) {
        if (state_ == kData) {
            size_t take = len - i;
            if (take > remain_)
                take = (size_t)remain_;
            out.append(data + i, take);
            i += take;
            remain_ -= take;
            if (remain_ == 0)
                state_ = kDataCr;
            continue;
        }
        if (state_ == kDataCr || state_ == kDataLf) {
            char c = data[i++];
            if (state_ == kDataCr) {
                if (c != '\r') {
                    err = "chunk sonunda CRLF yok";
                    return false;
                }
                state_ = kDataLf;
            } else {
                if (c != '\n') {
                    err = "chunk sonunda CRLF yok";
                    return false;
                }
                state_ = kSize;
            }
            continue;
        }
        // kSize / kTrailer: Y7 - satir sonu tam olarak tek CRLF olmalidir.
        // chomp() ciplak LF veya art arda CR kabul ettigi icin burada kullanilmaz.
        char c = data[i++];
        if (state_ == kTrailer) {
            ++trailer_bytes_;
            if (trailer_bytes_ > kMaxChunkTrailerBytes) {
                err = "chunked trailer 64 KB sinirini asti";
                return false;
            }
        }
        if (c == '\n') {
            if (line_.empty() || line_[line_.size() - 1] != '\r') {
                err = "chunk satir sonunda CRLF yok";
                return false;
            }
            line_.erase(line_.size() - 1);
            std::string line = line_;
            line_.clear();
            if (state_ == kSize) {
                unsigned long long size = 0;
                if (!parse_size_line(line, size, err))
                    return false;
                if (size == 0) {
                    state_ = kTrailer; // trailer blogu bos satira kadar
                } else {
                    remain_ = size;
                    state_ = kData;
                }
            } else if (line.empty()) {
                state_ = kDone;
            }
            continue;
        }
        if (!line_.empty() && line_[line_.size() - 1] == '\r') {
            // Onceki bayt CR idi; LF yerine baska bir bayt geldi.
            err = "chunk satir sonunda CRLF yok";
            return false;
        }
        if (line_.size() >= 4096) {
            err = "chunk basligi cok uzun";
            return false;
        }
        line_.push_back(c);
    }
    return true;
}

bool decode_chunked(const std::string &in, std::string &out, bool &complete, std::string &err) {
    out.clear();
    complete = false;
    ChunkedDecoder d;
    if (!d.feed(in.data(), in.size(), out, err))
        return false;
    complete = d.complete();
    return true;
}

} // namespace rasat
