// Katmanli HTTPS istemcisi: gethostbyname + non-blocking connect + select + BearSSL (TLS 1.2).
// XP/Win2000 siniri: getaddrinfo / WSAPoll / inet_pton / SystemFunction036 kullanilmaz.

#include "net_tls.h"

#include <winsock2.h>
#include <windows.h>

#include <bearssl.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "core/http.h"
#include "core/retry.h"
#include "core/i18n.h"
#include "core/text.h"
#include "platform/net_text.h"
#include "trust_anchors.h"

namespace rasat {

namespace {

// Ham yanit icin ust sinir: 8 MB govde + baslik payi (kMaxBodyLength http.h'de).
const unsigned long long kMaxRawResponse = kMaxBodyLength + 64ull * 1024ull;
// Iptal bayragi yoklama dilimi (YO-04/YO-05): <=250 ms sozlesmesi icinde 100 ms.
const int kAbortPollSliceMs = 100;

bool g_wsa_started = false;

double now_ms() {
    static LARGE_INTEGER freq;
    static bool freq_ok = false;
    static bool freq_init = false;
    if (!freq_init) {
        freq_init = true;
        if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0)
            freq_ok = true;
    }
    if (!freq_ok)
        return (double)GetTickCount();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)freq.QuadPart;
}

int left_ms(unsigned long deadline) {
    unsigned long now = GetTickCount();
    long d = (long)(deadline - now);
    if (d <= 0)
        return 0;
    return (int)d;
}

// >0 hazir, 0 zaman asimi, -1 hata
int sock_wait(SOCKET s, bool for_write, int ms_left) {
    if (ms_left <= 0)
        return 0;
    fd_set rd;
    fd_set wr;
    FD_ZERO(&rd);
    FD_ZERO(&wr);
    timeval tv;
    tv.tv_sec = ms_left / 1000;
    tv.tv_usec = (ms_left % 1000) * 1000;
    int r;
    if (for_write) {
        FD_SET(s, &wr);
        r = select(0, NULL, &wr, NULL, &tv);
    } else {
        FD_SET(s, &rd);
        r = select(0, &rd, NULL, NULL, &tv);
    }
    if (r == SOCKET_ERROR)
        return -1;
    return r;
}

// Iptal durumu: cancel_flag yoksa (0) hicbir sey yapilmaz; varsa her bekleme
// diliminde (~250 ms) bayrak yoklanir. Kesilirse cancelled isaretlenir.
struct AbortState {
    volatile long *cancel_flag;
    bool cancelled;

    AbortState() : cancel_flag(0), cancelled(false) {}

    bool poll() {
        if (cancel_flag != 0 && *cancel_flag != 0) {
            cancelled = true;
            return true;
        }
        return false;
    }
};

// non-blocking connect beklemesi. Winsock'ta basarisiz connect writefds degil
// exceptfds kumesinde bildirilir; gercek hata kodu SO_ERROR'dan okunur (O1/Y8).
// >0 baglandi, 0 zaman asimi, -1 hata, -3 iptal.
int sock_wait_connect(SOCKET s, int ms_left, int &wsa_err, AbortState *abort = 0) {
    wsa_err = 0;
    unsigned long deadline = GetTickCount() + (unsigned long)ms_left;
    for (;;) {
        if (abort != 0 && abort->poll())
            return -3;
        int left = left_ms(deadline);
        if (left <= 0)
            return 0;
        int slice = left;
        if (abort != 0 && slice > kAbortPollSliceMs)
            slice = kAbortPollSliceMs;
        fd_set wr;
        fd_set ex;
        FD_ZERO(&wr);
        FD_ZERO(&ex);
        FD_SET(s, &wr);
        FD_SET(s, &ex);
        timeval tv;
        tv.tv_sec = slice / 1000;
        tv.tv_usec = (slice % 1000) * 1000;
        int r = select(0, NULL, &wr, &ex, &tv);
        if (r == SOCKET_ERROR) {
            wsa_err = WSAGetLastError();
            return -1;
        }
        if (r == 0)
            continue; // iptal dilimi veya gercek son tarih: left yeniden hesaplanir
        bool wr_set = FD_ISSET(s, &wr) != 0;
        bool ex_set = FD_ISSET(s, &ex) != 0;
        int soerr = 0;
        int slen = (int)sizeof soerr;
        if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&soerr, &slen) != 0) {
            wsa_err = WSAGetLastError();
            return -1;
        }
        if (soerr != 0) {
            wsa_err = soerr;
            return -1;
        }
        // Y8: SO_ERROR=0 olsa bile exceptfds veya writefds yoklugu baglanti
        // basarisi sayilmaz; aksi LSP/ Winsock kenar durumunda fail-open olur.
        if (ex_set || !wr_set)
            return -1;
        return 1;
    }
}

// >0 gonderilen bayt, -1 hata, -2 zaman asimi, -3 iptal
int sock_send_some(SOCKET s, const unsigned char *buf, size_t len, unsigned long deadline,
                   AbortState *abort = 0) {
    for (;;) {
        if (abort != 0 && abort->poll())
            return -3;
        int left = left_ms(deadline);
        if (left <= 0)
            return -2;
        int slice = left;
        if (abort != 0 && slice > kAbortPollSliceMs)
            slice = kAbortPollSliceMs;
        int w = sock_wait(s, true, slice);
        if (w < 0)
            return -1;
        if (w == 0) {
            if (abort == 0)
                return -2;
            continue; // dilim bitti: iptal/sure yeniden degerlendirilir
        }
        int n = send(s, (const char *)buf, (int)len, 0);
        if (n == SOCKET_ERROR) {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK)
                continue;
            return -1;
        }
        return n;
    }
}

// >0 okunan, 0 EOF, -1 hata, -2 zaman asimi, -3 iptal
// abort != 0 ise select dilimi <=250 ms ile sinirlanir; boylece iptal bayragi
// bekleme sirasinda da fark edilir.
int sock_recv_some(SOCKET s, unsigned char *buf, size_t len, unsigned long deadline,
                   AbortState *abort = 0) {
    for (;;) {
        if (abort != 0 && abort->poll())
            return -3;
        int left = left_ms(deadline);
        if (left <= 0)
            return -2;
        int slice = left;
        if (abort != 0 && slice > kAbortPollSliceMs)
            slice = kAbortPollSliceMs;
        int w = sock_wait(s, false, slice);
        if (w < 0)
            return -1;
        if (w == 0)
            continue; // dilim bitti: iptal/sure yeniden degerlendirilir
        int n = recv(s, (char *)buf, (int)len, 0);
        if (n == SOCKET_ERROR) {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK)
                continue;
            return -1;
        }
        return n;
    }
}

// ------------------------------------------------------------------ kok listesi

struct AnchorStore {
    std::deque<std::vector<unsigned char> > blobs;
    std::vector<br_x509_trust_anchor> anchors;

    unsigned char *keep(const unsigned char *p, size_t n) {
        if (n == 0)
            return 0; // bos vektor uzerinde &v[0] UB olurdu (O5)
        blobs.push_back(std::vector<unsigned char>(p, p + n));
        return &blobs.back()[0];
    }
};

void dn_append_cb(void *ctx, const void *buf, size_t len) {
    ((std::string *)ctx)->append((const char *)buf, len);
}

void pem_dest_cb(void *ctx, const void *buf, size_t len) {
    ((std::string *)ctx)->append((const char *)buf, len);
}

bool build_anchor(const std::string &der, AnchorStore &store, std::string &err) {
    br_x509_decoder_context dc;
    std::string dn;
    br_x509_decoder_init(&dc, dn_append_cb, &dn);
    br_x509_decoder_push(&dc, der.data(), der.size());
    const br_x509_pkey *pk = br_x509_decoder_get_pkey(&dc);
    if (pk == 0) {
        char buf[128];
        std::snprintf(buf, sizeof buf, "sertifika cozulemedi (x509 hata %d)",
                      br_x509_decoder_last_error(&dc));
        err = buf;
        return false;
    }
    br_x509_trust_anchor ta;
    std::memset(&ta, 0, sizeof ta);
    ta.dn.data = store.keep((const unsigned char *)dn.data(), dn.size());
    ta.dn.len = dn.size();
    ta.flags = br_x509_decoder_isCA(&dc) ? BR_X509_TA_CA : 0;

    if (pk->key_type == BR_KEYTYPE_RSA) {
        ta.pkey.key_type = BR_KEYTYPE_RSA;
        ta.pkey.key.rsa.n = store.keep(pk->key.rsa.n, pk->key.rsa.nlen);
        ta.pkey.key.rsa.nlen = pk->key.rsa.nlen;
        ta.pkey.key.rsa.e = store.keep(pk->key.rsa.e, pk->key.rsa.elen);
        ta.pkey.key.rsa.elen = pk->key.rsa.elen;
    } else if (pk->key_type == BR_KEYTYPE_EC) {
        ta.pkey.key_type = BR_KEYTYPE_EC;
        ta.pkey.key.ec.curve = pk->key.ec.curve;
        ta.pkey.key.ec.q = store.keep(pk->key.ec.q, pk->key.ec.qlen);
        ta.pkey.key.ec.qlen = pk->key.ec.qlen;
    } else {
        err = net_stage_text("unsupported_root_key");
        return false;
    }
    store.anchors.push_back(ta);
    return true;
}

bool load_pem_anchors(const std::string &path, AnchorStore &store, std::string &err) {
    std::string data;
    if (!read_file(path, data, err)) {
        err = net_stage_text("ca_prefix") + err;
        return false;
    }
    if (data.empty()) {
        err = net_stage_text("ca_empty") + path;
        return false;
    }
    // Y3/O5: BearSSL pemdec CR baytini ad tamponuna yazmadan konum sayar;
    // CRLF'li cok bloklu dosyada onceki nesne adindan bayt sizintisi olur.
    // Beslemeden once tum CR'leri kaldir (CRLF -> LF, yalniz CR -> LF degil).
    std::string normalized;
    normalized.reserve(data.size() + 1);
    for (size_t i = 0; i < data.size(); ++i) {
        if (data[i] != '\r')
            normalized.push_back(data[i]);
    }
    data.swap(normalized);
    if (data.empty()) {
        err = net_stage_text("ca_empty") + path;
        return false;
    }
    if (data[data.size() - 1] != '\n')
        data.push_back('\n');

    br_pem_decoder_context pc;
    br_pem_decoder_init(&pc);
    std::vector<std::string> ders;
    std::string cur;
    bool inobj = false;
    bool in_any_obj = false;
    size_t pos = 0;
    while (pos < data.size()) {
        size_t tlen = br_pem_decoder_push(&pc, data.data() + pos, data.size() - pos);
        pos += tlen;
        if (tlen == 0 && pos < data.size()) {
            err = net_stage_text("pem_decoder_stuck");
            return false;
        }
        switch (br_pem_decoder_event(&pc)) {
        case BR_PEM_BEGIN_OBJ: {
            // O5: yalniz sertifika bloklari cozulur; diger PEM nesneleri sessizce atlanir.
            // CRLF satir sonunda BearSSL ad tamponunda kuyruk tireleri birakabiliyor
            // (pemdec.t0: '\r' bayti sayilir ama yazilmaz); bu yuzden ad normalistirilir.
            const char *name = br_pem_decoder_name(&pc);
            std::string nm = (name != 0) ? std::string(name) : std::string();
            while (!nm.empty() && nm[nm.size() - 1] == '-')
                nm.erase(nm.size() - 1);
            bool is_cert = (nm == "CERTIFICATE" || nm == "X509 CERTIFICATE");
            cur.clear();
            inobj = is_cert;
            in_any_obj = true;
            if (is_cert)
                br_pem_decoder_setdest(&pc, pem_dest_cb, &cur);
            else
                br_pem_decoder_setdest(&pc, 0, 0);
            break;
        }
        case BR_PEM_END_OBJ:
            if (inobj && !cur.empty())
                ders.push_back(cur);
            inobj = false;
            in_any_obj = false;
            break;
        case BR_PEM_ERROR:
            err = net_stage_text("invalid_pem") + path;
            return false;
        default:
            break;
        }
    }
    if (in_any_obj) {
        // O5/Y3: yabanci nesne de olsa -----END ...----- gelmeden dosya bittiyse
        // yarim blok sessizce yutulmaz.
        err = net_stage_text("ca_partial_pem") + path;
        return false;
    }
    if (ders.empty()) {
        err = net_stage_text("ca_no_cert") + path;
        return false;
    }
    for (size_t i = 0; i < ders.size(); ++i) {
        std::string e;
        if (!build_anchor(ders[i], store, e)) {
            err = e;
            return false;
        }
    }
    return true;
}

// ------------------------------------------------------------------ TLS

br_ssl_client_context g_cc;
br_x509_minimal_context g_xc;
unsigned char g_iobuf[BR_SSL_BUFSIZE_BIDI];

void set_cert_time(br_x509_minimal_context *xc) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    unsigned long long t100 =
        ((unsigned long long)ft.dwHighDateTime << 32) | (unsigned long long)ft.dwLowDateTime;
    unsigned long long unix_sec = t100 / 10000000ULL;
    if (unix_sec > 11644473600ULL)
        unix_sec -= 11644473600ULL;
    else
        unix_sec = 0;

    bool fake_used = false;
    bool floor_used = false;

#ifdef RASAT_ENABLE_TEST_HOOKS
    // Test kancasi: BIOS saati 2001 olan XP makinesini taklit eder. Yalniz test
    // derlemesinde (build/rasat-test.exe) bulunur (O4).
    const char *fake = std::getenv("RASAT_FAKE_TIME");
    if (fake != 0 && std::strcmp(fake, "2001") == 0) {
        unix_sec = 978350400ULL; // 2001-01-01 12:00:00 UTC
        fake_used = true;
    }
#endif

    // Derleme zamanindan en az 12 saat ilerisi: geri kalmis saat sertifika dogrulamasini bozmaz.
    unsigned long long floor = (unsigned long long)RASAT_BUILD_EPOCH + 43200ULL;
    if (unix_sec < floor) {
        unix_sec = floor;
        floor_used = true;
    }

    uint32_t days = (uint32_t)(719528ULL + unix_sec / 86400ULL);
    uint32_t secs = (uint32_t)(unix_sec % 86400ULL);

#ifdef RASAT_ENABLE_TEST_HOOKS
    if (std::getenv("RASAT_DEBUG") != 0) {
        std::fprintf(stderr,
                     "[dbg] sertifika zamani: unix=%llu gun=%lu saniye=%lu "
                     "fake_time=%s floor=%s\n",
                     unix_sec, (unsigned long)days, (unsigned long)secs,
                     fake_used ? "2001" : "kapali",
                     floor_used ? "tetiklendi" : "tetiklenmedi");
    }
#else
    (void)fake_used;
    (void)floor_used;
#endif

    br_x509_minimal_set_time(xc, days, secs);
}

const char *tls_error_name(int err) {
    switch (err) {
    case 0:
        return net_stage_text("tls_none");
    case BR_ERR_BAD_PARAM:
        return net_stage_text("tls_bad_param");
    case BR_ERR_BAD_STATE:
        return net_stage_text("tls_bad_state");
    case BR_ERR_UNSUPPORTED_VERSION:
        return net_stage_text("tls_unsupported_version");
    case BR_ERR_BAD_VERSION:
        return net_stage_text("tls_bad_version");
    case BR_ERR_BAD_LENGTH:
        return net_stage_text("tls_bad_length");
    case BR_ERR_TOO_LARGE:
        return net_stage_text("tls_too_large");
    case BR_ERR_BAD_MAC:
        return net_stage_text("tls_bad_mac");
    case BR_ERR_NO_RANDOM:
        return net_stage_text("tls_no_random");
    case BR_ERR_UNEXPECTED:
        return net_stage_text("tls_unexpected");
    case BR_ERR_BAD_CIPHER_SUITE:
        return net_stage_text("tls_bad_cipher");
    case BR_ERR_BAD_COMPRESSION:
        return net_stage_text("tls_bad_compression");
    case BR_ERR_BAD_FRAGLEN:
        return net_stage_text("tls_bad_fraglen");
    case BR_ERR_BAD_SECRENEG:
        return net_stage_text("tls_bad_renego");
    case BR_ERR_EXTRA_EXTENSION:
        return net_stage_text("tls_extra_extension");
    case BR_ERR_BAD_SNI:
        return net_stage_text("tls_bad_sni");
    case BR_ERR_BAD_HELLO_DONE:
        return net_stage_text("tls_bad_hello_done");
    case BR_ERR_LIMIT_EXCEEDED:
        return net_stage_text("tls_limit");
    case BR_ERR_IO:
        return net_stage_text("tls_io");
    case BR_ERR_BAD_FINISHED:
        return net_stage_text("tls_bad_finished");
    case BR_ERR_RESUME_MISMATCH:
        return net_stage_text("tls_resume_mismatch");
    case BR_ERR_INVALID_ALGORITHM:
        return net_stage_text("tls_invalid_algorithm");
    case BR_ERR_BAD_SIGNATURE:
        return net_stage_text("tls_bad_signature");
    case BR_ERR_WRONG_KEY_USAGE:
        return net_stage_text("tls_wrong_key_usage");
    case BR_ERR_NO_CLIENT_AUTH:
        return net_stage_text("tls_no_client_auth");
    case BR_ERR_X509_NOT_TRUSTED:
        return net_stage_text("tls_x509_not_trusted");
    case BR_ERR_X509_BAD_SERVER_NAME:
        return net_stage_text("tls_x509_bad_server_name");
    case BR_ERR_X509_EXPIRED:
        return net_stage_text("tls_x509_expired");
    case BR_ERR_X509_BAD_SIGNATURE:
        return net_stage_text("tls_x509_bad_signature");
    case BR_ERR_X509_UNSUPPORTED:
        return net_stage_text("tls_x509_unsupported");
    default:
        return net_stage_text("tls_generic");
    }
}

std::string tls_error_text(const br_ssl_engine_context *eng) {
    int e = br_ssl_engine_last_error(eng);
    char buf[96];
    std::snprintf(buf, sizeof buf, L("%s (code %d)", "%s (kod %d)"), tls_error_name(e), e);
    return std::string(buf);
}

bool tls_init(const br_x509_trust_anchor *tas, size_t num, std::string &err) {
    if (num == 0) {
        err = net_stage_text("no_trusted_root");
        return false;
    }
    br_ssl_client_init_full(&g_cc, &g_xc, tas, num);

    static const uint16_t suites[] = {
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
    };
    br_ssl_engine_set_suites(&g_cc.eng, suites, sizeof suites / sizeof suites[0]);
    br_ssl_engine_set_versions(&g_cc.eng, BR_TLS12, BR_TLS12);

    static const char *alpn[] = {"http/1.1"};
    br_ssl_engine_set_protocol_names(&g_cc.eng, alpn, 1);

    br_ssl_engine_set_buffer(&g_cc.eng, g_iobuf, sizeof g_iobuf, 1);
    set_cert_time(&g_xc);
    (void)err;
    return true;
}

// SENDREC kuyrugunu bosaltir. ResponseReader tanimindan sonra implemente edilir;
// early verilirse yazma bloklanirken RECVREC/RECVAPP da pompalanir (Y4/U1).
struct ResponseReader;
bool tls_flush(SOCKET s, unsigned long deadline, std::string &err,
               ResponseReader *early = 0, AbortState *abort = 0);

bool tls_handshake(SOCKET s, unsigned long deadline, std::string &err, AbortState *abort) {
    bool dbg = std::getenv("RASAT_DEBUG") != 0;
    unsigned last_state = 0xFFFFFFFFu;
    for (;;) {
        if (abort != 0 && abort->poll()) {
            err = net_stage_text("cancelled");
            return false;
        }
        unsigned st = br_ssl_engine_current_state(&g_cc.eng);
        if (dbg && st != last_state) {
            std::fprintf(stderr, "[dbg] tls state=0x%02X err=%d\n", st,
                         br_ssl_engine_last_error(&g_cc.eng));
            last_state = st;
        }
        if (st & BR_SSL_CLOSED) {
            err = tls_error_text(&g_cc.eng);
            return false;
        }
        if (st & BR_SSL_SENDREC) {
            if (!tls_flush(s, deadline, err, 0, abort))
                return false;
            continue;
        }
        // El sikismasi tamam: SENDAPP set ise (RECVREC de set olsa bile) uygulama verisi yazilabilir.
        if (st & BR_SSL_SENDAPP)
            return true;
        if (st & BR_SSL_RECVREC) {
            size_t len = 0;
            unsigned char *buf = br_ssl_engine_recvrec_buf(&g_cc.eng, &len);
            if (buf == 0 || len == 0) {
                err = net_stage_text("tls_read_buffer_missing");
                return false;
            }
            int n = sock_recv_some(s, buf, len, deadline, abort);
            if (n < 0) {
                if (n == -3)
                    err = net_stage_text("cancelled");
                else
                    err = (n == -2) ? net_stage_text("tls_handshake_timeout") : net_stage_text("tls_read_error");
                return false;
            }
            br_ssl_engine_recvrec_ack(&g_cc.eng, (size_t)n);
            if (n == 0) {
                err = net_stage_text("server_closed_handshake");
                return false;
            }
            continue;
        }
        err = net_stage_text("tls_state_stuck");
        return false;
    }
}

// ------------------------------------------------------------ yanit okuyucu

// Artimli yanit okuyucu: basligi bir kez cozer, govdeyi parca parca isler.
// Boylece buyuk yanitlarda govde bastan sona yeniden cozulmez (O2).
// sink != 0 ise akis modu: 2xx govdesi tamponlanmaz, geldikce sink'e verilir;
// 2xx degilse ilk en cok 64 KiB body'ye yazilir.
struct ResponseReader {
    bool head_done;
    bool complete;
    bool error;
    size_t head_end;
    ResponseHead head;
    BodyMode mode;
    unsigned long long content_length;
    ChunkedDecoder chunk;
    unsigned long long total;    // baslik dahil ham bayt (yalniz akissiz modda sinirli)
    unsigned long long body_got; // cozulmus govde bayt sayaci (kismi govde teshisi icin)
    std::string head_buf;
    std::string body;
    std::string chunk_out;
    std::string err;
    const std::function<bool(const char *, size_t)> *sink;
    bool streaming;
    bool sink_stopped;
    bool cancelled;

    static const size_t kNon2xxBodyLimit = 64 * 1024;

    ResponseReader()
        : head_done(false),
          complete(false),
          error(false),
          head_end(0),
          mode(BODY_CLOSE),
          content_length(0),
          total(0),
          body_got(0),
          sink(0),
          streaming(false),
          sink_stopped(false),
          cancelled(false) {}

    bool feed(const char *data, size_t len) {
        if (error)
            return false;
        if (complete || len == 0)
            return true;
        total += (unsigned long long)len;
        // 8 MB ham yanit siniri akissiz modda ve akisli modun 2xx disi
        // yanitlarinda gecerlidir (YU-01); akisli 2xx govdesi cagiranin
        // sink'i tarafindan tuketilir.
        bool limit_raw = !streaming || (head_done && (head.status < 200 || head.status >= 300));
        if (limit_raw && total > kMaxRawResponse) {
            err = net_stage_text("resp_too_large");
            error = true;
            return false;
        }
        if (!head_done) {
            head_buf.append(data, len);
            int r = find_response_head(head_buf, head_end, head, err);
            if (r < 0) {
                error = true;
                return false;
            }
            if (r == 0) {
                if (head_buf.size() > 65536) {
                    err = net_stage_text("resp_headers_too_large");
                    error = true;
                    return false;
                }
                return true; // baslik henuz tamamlanmadi
            }
            // Y7: ayni TLS parcasinda gelen govde baslik limitine dahil degildir.
            if (head_end > 65536) {
                err = net_stage_text("resp_headers_too_large");
                error = true;
                return false;
            }
            head_done = true;
            if (streaming && (head.status < 200 || head.status >= 300) &&
                total > kMaxRawResponse) {
                err = net_stage_text("resp_too_large");
                error = true;
                return false;
            }
            mode = detect_body_mode(head, content_length, err);
            if (mode == BODY_INVALID) {
                error = true;
                return false;
            }
            std::string rest = head_buf.substr(head_end);
            head_buf.clear();
            head_buf.shrink_to_fit();
            // Y2: Content-Length: 0 icin body_feed cagrisini beklemeden tamamla;
            // keep-alive baglantida ek bayt gelmeyecektir.
            if (mode == BODY_NONE || (mode == BODY_LENGTH && content_length == 0)) {
                complete = true;
                return true;
            }
            if (!rest.empty())
                return body_feed(rest.data(), rest.size());
            return true;
        }
        return body_feed(data, len);
    }

    // Cozulmus govde parcasini teslim eder: akista 2xx ise sink'e, degilse
    // (veya akissiz modda) body'ye. false: sink akisi durdurdu.
    bool deliver(const char *data, size_t len) {
        if (len == 0)
            return true;
        bool twoxx = head.status >= 200 && head.status < 300;
        if (sink != 0 && twoxx) {
            if (*sink && !(*sink)(data, len)) {
                sink_stopped = true;
                err = net_stage_text("stream_stopped");
                error = true;
                return false;
            }
            return true;
        }
        size_t cap = (sink != 0) ? kNon2xxBodyLimit : (size_t)-1;
        if (body.size() < cap) {
            size_t take = cap - body.size();
            if (take > len)
                take = len;
            body.append(data, take);
        }
        return true;
    }

    bool body_feed(const char *data, size_t len) {
        if (complete)
            return true;
        if (mode == BODY_LENGTH) {
            unsigned long long need = content_length - body_got;
            size_t take = len;
            if ((unsigned long long)take > need)
                take = (size_t)need;
            if (!deliver(data, take))
                return false;
            body_got += (unsigned long long)take;
            if (body_got >= content_length)
                complete = true;
            return true;
        }
        if (mode == BODY_CHUNKED) {
            chunk_out.clear();
            if (!chunk.feed(data, len, chunk_out, err)) {
                error = true;
                return false;
            }
            if (!chunk_out.empty()) {
                if (!deliver(chunk_out.data(), chunk_out.size()))
                    return false;
                body_got += (unsigned long long)chunk_out.size();
            }
            if (chunk.complete())
                complete = true;
            return true;
        }
        if (mode == BODY_CLOSE) {
            if (!deliver(data, len))
                return false;
            body_got += (unsigned long long)len;
            return true;
        }
        err = net_stage_text("invalid_body_mode");
        error = true;
        return false;
    }

    // Karsi taraf baglantiyi kapatti. true: yanit tamam.
    bool eof() {
        if (error)
            return false;
        if (complete)
            return true;
        if (!head_done) {
            err = net_stage_text("resp_headers_incomplete");
            error = true;
            return false;
        }
        if (mode == BODY_CLOSE) {
            complete = true; // kapanis bu modda mesru govde sonudur
            return true;
        }
        if (mode == BODY_LENGTH) {
            char buf[128];
            std::snprintf(buf, sizeof buf, L("truncated body: Content-Length %llu, received %u", "govde eksik: Content-Length %llu, alinan %u"),
                          content_length, (unsigned)body_got);
            err = buf;
            error = true;
            return false;
        }
        if (mode == BODY_CHUNKED) {
            err = net_stage_text("chunked_incomplete");
            error = true;
            return false;
        }
        err = net_stage_text("resp_incomplete");
        error = true;
        return false;
    }
};

// BearSSL motorunda cozulmus uygulama verisini (RECVAPP) ve varsa temiz
// kapanisi (BR_SSL_CLOSED) early okuyucusuna aktarir.
// 1: early tamamlandi, 0: devam edilebilir, -1: hata (err dolu).
int tls_drain_engine_early(ResponseReader *early, std::string &err) {
    if (early == 0)
        return 0;
    for (;;) {
        if (early->complete)
            return 1;
        unsigned st = br_ssl_engine_current_state(&g_cc.eng);
        if (st & BR_SSL_RECVAPP) {
            size_t alen = 0;
            unsigned char *abuf = br_ssl_engine_recvapp_buf(&g_cc.eng, &alen);
            if (abuf == 0 || alen == 0) {
                err = net_stage_text("tls_app_buffer_unreadable");
                return -1;
            }
            bool ok = early->feed((const char *)abuf, alen);
            br_ssl_engine_recvapp_ack(&g_cc.eng, alen);
            if (!ok) {
                err = early->err;
                return -1;
            }
            if (early->complete)
                return 1;
            continue;
        }
        if (st & BR_SSL_CLOSED) {
            int e = br_ssl_engine_last_error(&g_cc.eng);
            if (early->complete)
                return 1;
            if (e == 0) {
                // Temiz close_notify de BODY_CLOSE icin govde sonudur.
                if (early->eof())
                    return 1;
            } else if (e == BR_ERR_IO) {
                if (early->head_done && early->mode == BODY_CLOSE) {
                    early->err = net_stage_text("tls_close_without_notify");
                    early->error = true;
                } else {
                    (void)early->eof();
                }
            }
            err = !early->err.empty() ? early->err : tls_error_text(&g_cc.eng);
            return -1;
        }
        // YO-03 / RFC 5246 7.2.1: sunucu gercek close_notify gonderdiyse
        // (shutdown_recv=1) BearSSL yanit close_notify'i yazilana kadar
        // BR_SSL_CLOSED kurmaz; sunucu soketi hemen kapattiysa ek send()
        // beklemeden (RECVAPP zaten bosaltildi) temiz EOF olarak tamamla.
        if (g_cc.eng.shutdown_recv != 0 && br_ssl_engine_last_error(&g_cc.eng) == 0) {
            if (early->eof())
                return 1;
            err = !early->err.empty() ? early->err : tls_error_text(&g_cc.eng);
            return -1;
        }
        return 0;
    }
}

// Gonderim sirasinda sunucu erken yanit verip soketi aninda kapattiginda
// (TCP RST/FIN), hata donmeden once BearSSL ve soket alim tamponundaki yaniti
// bosaltir (YO-03). true: yanit tam olarak alindi.
bool tls_recover_early_response(SOCKET s, unsigned long deadline, ResponseReader *early,
                                std::string &err, AbortState *abort) {
    if (early == 0)
        return false;
    for (;;) {
        int dr = tls_drain_engine_early(early, err);
        if (dr > 0)
            return true;
        if (dr < 0)
            return false;
        if (abort != 0 && abort->poll()) {
            err = net_stage_text("cancelled");
            return false;
        }
        unsigned st = br_ssl_engine_current_state(&g_cc.eng);
        if (!(st & BR_SSL_RECVREC))
            return early->complete;
        size_t rlen = 0;
        unsigned char *rbuf = br_ssl_engine_recvrec_buf(&g_cc.eng, &rlen);
        if (rbuf == 0 || rlen == 0)
            return early->complete;
        int rn = recv(s, (char *)rbuf, (int)rlen, 0);
        if (rn == SOCKET_ERROR) {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK) {
                int left = left_ms(deadline);
                if (left <= 0)
                    return early->complete;
                int slice = left;
                if (slice > 200)
                    slice = 200;
                if (abort != 0 && slice > kAbortPollSliceMs)
                    slice = kAbortPollSliceMs;
                int w = sock_wait(s, false, slice);
                if (w < 0)
                    return early->complete;
                if (w == 0) {
                    // R9-U2: dilim doldu; iptal yoksa deadline'a kadar beklemeye devam.
                    if (abort != 0 && abort->poll()) {
                        err = net_stage_text("cancelled");
                        return early->complete;
                    }
                    continue;
                }
                continue;
            }
            return early->complete;
        }
        if (rn == 0)
            return tls_drain_engine_early(early, err) > 0;
        br_ssl_engine_recvrec_ack(&g_cc.eng, (size_t)rn);
    }
}

// Erken HTTP yaniti istenirken cift yonlu SENDREC pompasi. Ozellikle sunucu
// buyuk istegi okumayi birakip erken yanit gonderdiginde yalniz writefds beklemek
// kilitlenmeye yol acar; okuma ve yazma hazirligi birlikte izlenir (Y4/U1/YO-03).
bool tls_flush(SOCKET s, unsigned long deadline, std::string &err,
               ResponseReader *early, AbortState *abort) {
    for (;;) {
        if (abort != 0 && abort->poll()) {
            err = net_stage_text("cancelled");
            return false;
        }
        if (early != 0) {
            int dr = tls_drain_engine_early(early, err);
            if (dr > 0)
                return true;
            if (dr < 0)
                return false;
            // YO-03: nihai (1xx olmayan) yanit basligi geldiyse ek send() yapip
            // kapanan sunucudan TCP RST tetikleme; yaniti tls_read_response bitirir.
            if (early->head_done)
                return true;
        }

        unsigned st = br_ssl_engine_current_state(&g_cc.eng);
        if (st & BR_SSL_CLOSED) {
            err = tls_error_text(&g_cc.eng);
            return false;
        }

        size_t len = 0;
        unsigned char *buf = br_ssl_engine_sendrec_buf(&g_cc.eng, &len);
        if (buf == 0 || len == 0)
            return true;

        if (early == 0) {
            // El sikismasi/kapanis gibi yanit toplama amaci olmayan yol (YO-04: abort duyarli).
            int n = sock_send_some(s, buf, len, deadline, abort);
            if (n <= 0) {
                if (n == -3)
                    err = net_stage_text("cancelled");
                else
                    err = (n == -2) ? net_stage_text("tls_write_timeout") : net_stage_text("tls_write_error");
                return false;
            }
            br_ssl_engine_sendrec_ack(&g_cc.eng, (size_t)n);
            continue;
        }

        int left = left_ms(deadline);
        if (left <= 0) {
            err = net_stage_text("tls_write_timeout");
            return false;
        }
        int slice = left;
        if (abort != 0 && slice > kAbortPollSliceMs)
            slice = kAbortPollSliceMs;
        fd_set rd;
        fd_set wr;
        FD_ZERO(&rd);
        FD_ZERO(&wr);
        FD_SET(s, &wr);
        if (st & BR_SSL_RECVREC)
            FD_SET(s, &rd);
        timeval tv;
        tv.tv_sec = slice / 1000;
        tv.tv_usec = (slice % 1000) * 1000;
        int ready = select(0, &rd, &wr, NULL, &tv);
        if (ready == SOCKET_ERROR) {
            err = net_stage_text("tls_rw_select");
            return false;
        }
        if (ready == 0)
            continue; // iptal dilimi veya son tarih dongu basinda denetlenir

        if (FD_ISSET(s, &rd)) {
            size_t rlen = 0;
            unsigned char *rbuf = br_ssl_engine_recvrec_buf(&g_cc.eng, &rlen);
            if (rbuf == 0 || rlen == 0) {
                err = net_stage_text("tls_record_buffer_missing");
                return false;
            }
            int rn = recv(s, (char *)rbuf, (int)rlen, 0);
            if (rn == SOCKET_ERROR) {
                int e = WSAGetLastError();
                if (e != WSAEWOULDBLOCK) {
                    if (tls_drain_engine_early(early, err) > 0)
                        return true;
                    if (err.empty())
                        err = net_stage_text("tls_read_error");
                    return false;
                }
                rn = -1; // yazma hazirligi varsa onu isleyip devam et
            }
            if (rn > 0) {
                br_ssl_engine_recvrec_ack(&g_cc.eng, (size_t)rn);
                // YO-03: gelen kaydi once RECVAPP/CLOSED olarak bosalt; ayni
                // turda send() cagirip TCP RST tetikleme.
                continue;
            }
            if (rn == 0) {
                int dr = tls_drain_engine_early(early, err);
                if (dr > 0)
                    return true;
                if (early->head_done && early->mode == BODY_CLOSE) {
                    early->err = net_stage_text("tls_close_without_notify");
                    early->error = true;
                } else if (!early->error) {
                    (void)early->eof();
                }
                err = early->err.empty() ? net_stage_text("server_closed_request")
                                         : early->err;
                return false;
            }
        }

        if (FD_ISSET(s, &wr)) {
            // recvrec_ack motor durumunu degistirebildigi icin tamponu taze al.
            len = 0;
            buf = br_ssl_engine_sendrec_buf(&g_cc.eng, &len);
            if (buf != 0 && len != 0) {
                int n = send(s, (const char *)buf, (int)len, 0);
                if (n == SOCKET_ERROR) {
                    int e = WSAGetLastError();
                    if (e != WSAEWOULDBLOCK) {
                        if ((e == WSAECONNRESET || e == WSAECONNABORTED ||
                             e == WSAESHUTDOWN) &&
                            tls_recover_early_response(s, deadline, early, err, abort)) {
                            return true;
                        }
                        if (err.empty())
                            err = net_stage_text("tls_write_error");
                        return false;
                    }
                } else if (n <= 0) {
                    err = net_stage_text("tls_write_error");
                    return false;
                } else {
                    br_ssl_engine_sendrec_ack(&g_cc.eng, (size_t)n);
                }
            }
        }
    }
}

bool tls_send(SOCKET s, const std::string &data, unsigned long deadline, ResponseReader *early,
              std::string &err, AbortState *abort, bool *fully_sent = 0) {
    if (fully_sent != 0)
        *fully_sent = false;
    size_t off = 0;
    int spins = 0;
    while (off < data.size()) {
        // Y4/YO-03: erken yanit tamamlandiysa veya nihai baslik geldiyse
        // istegin kalanini gondermeyi birak.
        if (early != 0 && (early->complete || early->head_done))
            return true;
        if (abort != 0 && abort->poll()) {
            err = net_stage_text("cancelled");
            return false;
        }
        size_t len = 0;
        unsigned char *buf = br_ssl_engine_sendapp_buf(&g_cc.eng, &len);
        if (buf == 0 || len == 0) {
            if (!tls_flush(s, deadline, err, early, abort))
                return false;
            if (early != 0 && (early->complete || early->head_done))
                return true;
            if (early != 0) {
                int dr = tls_drain_engine_early(early, err);
                if (dr > 0)
                    return true;
                if (dr < 0)
                    return false;
                if (early->head_done)
                    return true;
            }
            unsigned st = br_ssl_engine_current_state(&g_cc.eng);
            if (st & BR_SSL_CLOSED) {
                err = tls_error_text(&g_cc.eng);
                return false;
            }
            // U1: sunucu istek gonderilirken alert/erken yanit yollarsa motor
            // RECVREC bekler; kayitlari (ve varsa uygulama verisini) isleyip devam et.
            if (st & BR_SSL_RECVAPP) {
                size_t alen = 0;
                unsigned char *abuf = br_ssl_engine_recvapp_buf(&g_cc.eng, &alen);
                if (abuf == 0 || alen == 0) {
                    err = net_stage_text("tls_app_buffer_unreadable");
                    return false;
                }
                if (early != 0 && !early->feed((const char *)abuf, alen)) {
                    err = early->err;
                    return false;
                }
                br_ssl_engine_recvapp_ack(&g_cc.eng, alen);
                if (early != 0 && (early->complete || early->head_done))
                    return true;
                continue;
            }
            if (st & BR_SSL_RECVREC) {
                size_t rlen = 0;
                unsigned char *rbuf = br_ssl_engine_recvrec_buf(&g_cc.eng, &rlen);
                if (rbuf == 0 || rlen == 0) {
                    err = net_stage_text("tls_record_buffer_missing");
                    return false;
                }
                int rn = sock_recv_some(s, rbuf, rlen, deadline, abort);
                if (rn < 0) {
                    if (rn == -3)
                        err = net_stage_text("cancelled");
                    else
                        err = (rn == -2) ? "TLS okuma zaman asimi" : net_stage_text("tls_read_error");
                    return false;
                }
                br_ssl_engine_recvrec_ack(&g_cc.eng, (size_t)rn);
                if (rn == 0) {
                    // Tam erken yanit soket kapanisindan once cozulduyse basari;
                    // BODY_CLOSE gibi eksik kapanislar Y5 geregi kabul edilmez.
                    if (early != 0 && tls_drain_engine_early(early, err) > 0)
                        return true;
                    if (early != 0) {
                        if (early->head_done && early->mode == BODY_CLOSE) {
                            early->err = net_stage_text("tls_close_without_notify");
                            early->error = true;
                        } else if (!early->error) {
                            (void)early->eof();
                        }
                    }
                    err = (early != 0 && !early->err.empty())
                              ? early->err
                              : net_stage_text("server_closed_request");
                    return false;
                }
                continue;
            }
            if (++spins > 1000) {
                err = net_stage_text("tls_send_buffer");
                return false;
            }
            continue;
        }
        spins = 0;
        size_t n = data.size() - off;
        if (n > len)
            n = len;
        std::memcpy(buf, data.data() + off, n);
        br_ssl_engine_sendapp_ack(&g_cc.eng, n);
        off += n;
        // Tamponda bekleyen uygulama verisini hemen kayda cevir (force).
        br_ssl_engine_flush(&g_cc.eng, 1);
        if (std::getenv("RASAT_DEBUG"))
            std::fprintf(stderr, "[dbg] tls app write %u/%u\n", (unsigned)n, (unsigned)data.size());
        if (!tls_flush(s, deadline, err, early, abort))
            return false;
    }
    if (fully_sent != 0)
        *fully_sent = (early == 0 || !early->head_done);
    return true;
}

// close_notify gorulmeden recv()==0 / BR_ERR_IO: BODY_CLOSE icin bu mesru
// govde sonu degil, truncation saldirisi olabilir (Y5). Diger modlarda eof()
// eksik baslik/govde ayrintisini uretir.
int tls_response_tcp_eof(ResponseReader &reader) {
    if (reader.complete)
        return 1;
    if (reader.head_done && reader.mode == BODY_CLOSE) {
        reader.err = net_stage_text("tls_close_without_notify");
        reader.error = true;
        return -1;
    }
    return reader.eof() ? 1 : -1;
}

// 1: yanit tamam, -1: hata (reader.err dolu).
// deadline: okuma bitis zamani. idle_timeout_ms > 0 ise her basarili okumadan
// sonra deadline = simdi + idle_timeout_ms olarak tazelenir (baytlar arasi bosluk
// siniri). abort != 0 ise iptal bayragi bekleme dilimlerinde yoklanir.
int tls_read_response(SOCKET s, unsigned long &deadline, unsigned long idle_timeout_ms,
                      ResponseReader &reader, AbortState *abort) {
    bool dbg = std::getenv("RASAT_DEBUG") != 0;
    unsigned last_state = 0xFFFFFFFFu;
    for (;;) {
        // Y4: tls_send erken yaniti tamamlamis olabilir; sokete tekrar cikma.
        if (reader.complete)
            return 1;
        if (abort != 0 && abort->poll()) {
            reader.err = net_stage_text("cancelled");
            reader.cancelled = true;
            reader.error = true;
            return -1;
        }
        unsigned st = br_ssl_engine_current_state(&g_cc.eng);
        if (dbg && st != last_state) {
            std::fprintf(stderr, "[dbg] http state=0x%02X err=%d bytes=%u\n", st,
                         br_ssl_engine_last_error(&g_cc.eng), (unsigned)reader.total);
            last_state = st;
        }
        if (st & BR_SSL_RECVAPP) {
            size_t len = 0;
            unsigned char *buf = br_ssl_engine_recvapp_buf(&g_cc.eng, &len);
            if (buf == 0 || len == 0) {
                reader.err = net_stage_text("tls_app_buffer_unreadable");
                reader.error = true;
                return -1;
            }
            bool ok = reader.feed((const char *)buf, len);
            br_ssl_engine_recvapp_ack(&g_cc.eng, len);
            if (!ok)
                return -1;
            if (reader.complete)
                return 1;
            continue;
        }
        if (st & BR_SSL_CLOSED) {
            int e = br_ssl_engine_last_error(&g_cc.eng);
            if (e == BR_ERR_IO)
                return tls_response_tcp_eof(reader);
            if (e != 0) {
                reader.err = tls_error_text(&g_cc.eng);
                reader.error = true;
                return -1;
            }
            // Gercek close_notify: BODY_CLOSE icin mesru govde sonu.
            return reader.eof() ? 1 : -1;
        }
        // YO-03 / RFC 5246 7.2.1: gercek close_notify alindi ve RECVAPP bos;
        // karsi taraf bizim karsilik close_notify'imizi beklemeden soketi
        // kapatmis olabilir.
        if (g_cc.eng.shutdown_recv != 0 && br_ssl_engine_last_error(&g_cc.eng) == 0) {
            return reader.eof() ? 1 : -1;
        }
        if (st & BR_SSL_RECVREC) {
            size_t len = 0;
            unsigned char *buf = br_ssl_engine_recvrec_buf(&g_cc.eng, &len);
            if (buf == 0 || len == 0) {
                reader.err = net_stage_text("tls_record_buffer_missing");
                reader.error = true;
                return -1;
            }
            int n = sock_recv_some(s, buf, len, deadline, abort);
            if (n == -3) {
                reader.err = net_stage_text("cancelled");
                reader.cancelled = true;
                reader.error = true;
                return -1;
            }
            if (n == -2) {
                reader.err = net_stage_text("resp_timeout");
                reader.error = true;
                return -1;
            }
            if (n < 0) {
                reader.err = net_stage_text("tls_read_error");
                reader.error = true;
                return -1;
            }
            br_ssl_engine_recvrec_ack(&g_cc.eng, (size_t)n);
            if (n == 0)
                return tls_response_tcp_eof(reader);
            if (idle_timeout_ms > 0)
                deadline = GetTickCount() + idle_timeout_ms;
            continue;
        }
        if (st & BR_SSL_SENDREC) {
            if (!tls_flush(s, deadline, reader.err, 0, abort)) {
                reader.error = true;
                return -1;
            }
            continue;
        }
        reader.err = net_stage_text("tls_state_stuck");
        reader.error = true;
        return -1;
    }
}

// close_notify'i soket kapatilmadan once gonderir (U3); hata yok sayilir.
void tls_shutdown(SOCKET s, AbortState *abort = 0) {
    if (br_ssl_engine_current_state(&g_cc.eng) & BR_SSL_CLOSED)
        return;
    br_ssl_engine_close(&g_cc.eng);
    std::string ignored;
    (void)tls_flush(s, GetTickCount() + 1000, ignored, 0, abort);
}

std::string build_request(const std::string &method, const std::string &host, int port,
                          const std::vector<std::pair<std::string, std::string> > &headers,
                          const std::string &path, const std::string &body) {
    std::string req;
    req.reserve(512 + body.size());
    req += method + " " + path + " HTTP/1.1\r\n";
    req += "Host: " + host;
    if (port != 443) {
        // O6: standart disi portta Host: host:port yazilir (RFC 9110 7.2).
        char pbuf[16];
        std::snprintf(pbuf, sizeof pbuf, ":%d", port);
        req += pbuf;
    }
    req += "\r\n";
    for (size_t i = 0; i < headers.size(); ++i) {
        req += headers[i].first;
        req += ": ";
        req += headers[i].second;
        req += "\r\n";
    }
    // GET'te govde yoktur; Content-Length gonderilmez (RFC 9110 9.3.1).
    if (method != "GET") {
        char clbuf[32];
        std::snprintf(clbuf, sizeof clbuf, "%lu", (unsigned long)body.size());
        req += "Content-Length: ";
        req += clbuf;
        req += "\r\n";
    }
    req += "\r\n";
    if (method != "GET")
        req += body;
    return req;
}

// Duz HTTP (loopback) govde gonderimi: tum baytlar yazilana kadar.
bool plain_send_all(SOCKET s, const std::string &data, unsigned long deadline, AbortState *abort,
                    std::string &err) {
    size_t off = 0;
    while (off < data.size()) {
        int n = sock_send_some(s, (const unsigned char *)data.data() + off, data.size() - off,
                               deadline, abort);
        if (n == -3) {
            err = net_stage_text("cancelled");
            return false;
        }
        if (n == -2) {
            err = net_stage_text("write_timeout");
            return false;
        }
        if (n <= 0) {
            err = net_stage_text("write_error");
            return false;
        }
        off += (size_t)n;
    }
    return true;
}

// 1: yanit tamam, -1: hata. Duz HTTP'de govde sonu baglanti kapanisidir
// (RFC 9110 6.3); bu yuzden eof() BODY_CLOSE'u mesru bitis sayar.
int plain_read_response(SOCKET s, unsigned long &deadline, unsigned long idle_timeout_ms,
                        ResponseReader &reader, AbortState *abort) {
    unsigned char buf[16384];
    for (;;) {
        if (reader.complete)
            return 1;
        if (abort != 0 && abort->poll()) {
            reader.err = net_stage_text("cancelled");
            reader.cancelled = true;
            reader.error = true;
            return -1;
        }
        int n = sock_recv_some(s, buf, sizeof buf, deadline, abort);
        if (n == -3) {
            reader.err = net_stage_text("cancelled");
            reader.cancelled = true;
            reader.error = true;
            return -1;
        }
        if (n == -2) {
            reader.err = net_stage_text("resp_timeout");
            reader.error = true;
            return -1;
        }
        if (n < 0) {
            reader.err = net_stage_text("read_error");
            reader.error = true;
            return -1;
        }
        if (n == 0)
            return reader.eof() ? 1 : -1;
        if (!reader.feed((const char *)buf, (size_t)n))
            return -1;
        if (idle_timeout_ms > 0)
            deadline = GetTickCount() + idle_timeout_ms;
    }
}

} // namespace

bool net_init() {
    if (g_wsa_started)
        return true;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
        g_wsa_started = true;
        std::atexit(net_cleanup); // U5: surec cikisinda WSACleanup
        return true;
    }
    if (WSAStartup(MAKEWORD(1, 1), &wsa) == 0) {
        g_wsa_started = true;
        std::atexit(net_cleanup);
        return true;
    }
    return false;
}

void net_cleanup() {
    if (g_wsa_started) {
        WSACleanup();
        g_wsa_started = false;
    }
}

// Kalici/gecici ayrimi (v0.0.4 r10): yalniz gecici ag hatalari retryable olur.
// Zaman asimi, soket okuma/yazma hatasi, karsinin baglantiyi kapatmasi ve yarim
// yanit bu listede; X.509/sertifika, protokol, boyut siniri ve yapilandirma
// hatalari listede degil (retry yok, bekleme yok).
static bool transient_error_text(const std::string &t) {
    // v1-i18n: hata metinleri secili dilde uretilir; siniflandirici iki dili de tanir.
    return t.find("zaman asimi") != std::string::npos ||
           t.find("timed out") != std::string::npos ||
           t.find("okuma hatasi") != std::string::npos ||
           t.find("read error") != std::string::npos ||
           t.find("yazma hatasi") != std::string::npos ||
           t.find("write error") != std::string::npos ||
           t.find("baglantiyi kapatti") != std::string::npos ||
           t.find("closed the connection") != std::string::npos ||
           t.find("baglanti kesildi") != std::string::npos ||
           t.find("connection dropped") != std::string::npos ||
           t.find("G/C hatasi") != std::string::npos ||
           t.find("I/O error") != std::string::npos ||
           t.find("govde eksik") != std::string::npos ||
           t.find("truncated body") != std::string::npos ||
           t.find("tamamlanmadi") != std::string::npos ||
           t.find("incomplete") != std::string::npos ||
           t.find("select hatasi") != std::string::npos ||
           t.find("select error") != std::string::npos;
}

// TCP connect WSA hatalari: baglanti reddi/sifirlama, zaman asimi ve ag
// erisilemezligi gecici sayilir; digerleri (or. WSAEADDRNOTAVAIL) kalici.
static bool transient_connect_error(int e) {
    switch (e) {
    case WSAECONNREFUSED:
    case WSAECONNRESET:
    case WSAECONNABORTED:
    case WSAETIMEDOUT:
    case WSAENETUNREACH:
    case WSAEHOSTUNREACH:
    case WSAENETDOWN:
    case WSAENETRESET:
    case WSAEHOSTDOWN:
        return true;
    default:
        return false;
    }
}

// Kullaniciya donuk connect hatasi: WSA kodu korunur, sonra kisa yonlendirme.
// Yonlendirme metni retry siniflandirmasini etkilemez (transient_connect_error
// sayiyi, transient_error_text yalniz bilinen ifadeleri kullanir).
static std::string tcp_connect_error_text(int wsa_err) {
    const std::string hint = connect_error_hint(wsa_err);
    char buf[256];
    if (hint.empty())
        std::snprintf(buf, sizeof buf, L("TCP connect error (WSA %d)", "TCP connect hatasi (WSA %d)"), wsa_err);
    else
        std::snprintf(buf, sizeof buf, L("TCP connect error (WSA %d): %s", "TCP connect hatasi (WSA %d): %s"), wsa_err, hint.c_str());
    return std::string(buf);
}

// gethostbyname hatalari: WSATRY_AGAIN (gecici), zaman asimi ve ag kapali
// gecicidir; WSAHOST_NOT_FOUND/WSANO_DATA (ad yok) kalicidir.
static bool transient_dns_error(int e) {
    return e == WSATRY_AGAIN || e == WSAETIMEDOUT || e == WSAENETDOWN || e == WSAENETUNREACH;
}

// Ortak govde: https_request (akis yok), https_request_stream (sink var), net_get
// ve net_request_stream (duz HTTP) ayni katmanli yolu kullanir. sink == 0:
// govde tamamen body'ye toplanir. plain=true: TLS katmani atlanir (yalniz
// cagiran katman loopback dogruladiginda kullanilir).
static NetResult https_perform(const std::string &method, bool plain, const std::string &host,
                               int port, const std::string &path,
                               const std::vector<std::pair<std::string, std::string> > &headers,
                               const std::string &body, const std::string &ca_pem_path,
                               unsigned long connect_timeout_ms, unsigned long io_timeout_ms,
                               const std::function<bool(const char *, size_t)> *sink,
                               volatile long *cancel_flag, bool streaming) {
    NetResult res;
    AbortState abort;
    abort.cancel_flag = cancel_flag;
    if (!net_init()) {
        res.dns.detail = net_stage_text("wsa_startup");
        res.error = res.dns.detail;
        res.tcp.skipped = true;
        res.tls.skipped = true;
        res.http.skipped = true;
        res.tcp.detail = net_stage_text("wsa");
        res.tls.detail = net_stage_text("wsa");
        res.http.detail = net_stage_text("wsa");
        return res;
    }

    if (!streaming) {
#ifdef RASAT_ENABLE_TEST_HOOKS
        // Test kancasi: yanit okuma zaman asimini kisaltir (yalniz rasat-test.exe).
        const char *test_to = std::getenv("RASAT_TEST_READ_TIMEOUT_MS");
        if (test_to != 0) {
            unsigned long v = std::strtoul(test_to, 0, 10);
            if (v > 0 && v < io_timeout_ms)
                io_timeout_ms = v;
        }
#endif
    }

    // ---------------- DNS
    double t0 = now_ms();
    if (abort.poll()) {
        res.dns.detail = net_stage_text("cancelled");
        res.error = res.dns.detail;
        res.cancelled = true;
        res.tcp.skipped = true;
        res.tls.skipped = true;
        res.http.skipped = true;
        return res;
    }
    // SINIR: gethostbyname engelleyicidir; DNS cagrisi sirasinda cancel_flag
    // yoklanamaz. Cagri dondukten hemen sonra tekrar denetlenir.
    HOSTENT *he = gethostbyname(host.c_str());
    if (abort.poll()) {
        res.dns.ms = now_ms() - t0;
        res.dns.detail = net_stage_text("cancelled");
        res.error = res.dns.detail;
        res.cancelled = true;
        res.tcp.skipped = true;
        res.tls.skipped = true;
        res.http.skipped = true;
        return res;
    }
    unsigned long addr = 0;
    if (he == 0 || he->h_addrtype != AF_INET || he->h_length != 4 || he->h_addr_list[0] == 0) {
        int e = WSAGetLastError();
        res.dns.ms = now_ms() - t0;
        res.dns.ok = false;
        res.retryable = transient_dns_error(e);
        char buf[160];
        std::snprintf(buf, sizeof buf, "gethostbyname basarisiz: %s (%d)", host.c_str(), e);
        res.dns.detail = buf;
        res.error = res.dns.detail;
        res.tcp.skipped = true;
        res.tls.skipped = true;
        res.http.skipped = true;
        res.tcp.detail = net_stage_text("dns_failed");
        res.tls.detail = net_stage_text("dns_failed");
        res.http.detail = net_stage_text("dns_failed");
        return res;
    }
    std::memcpy(&addr, he->h_addr_list[0], 4);
    int naddr = 0;
    while (he->h_addr_list[naddr] != 0)
        ++naddr;
    IN_ADDR ia;
    ia.s_addr = addr;
    char ipstr[64];
    std::snprintf(ipstr, sizeof ipstr, "%s", inet_ntoa(ia));
    res.dns.ms = now_ms() - t0;
    res.dns.ok = true;
    {
        char buf[160];
        std::snprintf(buf, sizeof buf, "%s -> %s (%d adres)", host.c_str(), ipstr, naddr);
        res.dns.detail = buf;
    }

    // ---------------- TCP
    t0 = now_ms();
    if (abort.poll()) {
        res.tcp.detail = net_stage_text("cancelled");
        res.error = res.tcp.detail;
        res.cancelled = true;
        res.tls.skipped = true;
        res.http.skipped = true;
        res.tls.detail = net_stage_text("tcp_cancelled");
        res.http.detail = net_stage_text("tcp_cancelled");
        return res;
    }
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        res.tcp.ms = now_ms() - t0;
        res.tcp.detail = net_stage_text("socket_failed");
        res.error = res.tcp.detail;
        res.tls.skipped = true;
        res.http.skipped = true;
        res.tls.detail = net_stage_text("tcp_failed");
        res.http.detail = net_stage_text("tcp_failed");
        return res;
    }
    u_long nb = 1;
    if (ioctlsocket(s, FIONBIO, &nb) != 0) { // U5: hata denetlenir
        closesocket(s);
        res.tcp.ms = now_ms() - t0;
        res.tcp.detail = net_stage_text("ioctl_failed");
        res.error = res.tcp.detail;
        res.tls.skipped = true;
        res.http.skipped = true;
        res.tls.detail = net_stage_text("tcp_failed");
        res.http.detail = net_stage_text("tcp_failed");
        return res;
    }

    sockaddr_in sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    sa.sin_addr.s_addr = addr;

    bool connected = false;
    {
        int rc = connect(s, (sockaddr *)&sa, sizeof sa);
        if (rc == 0) {
            connected = true;
        } else {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK || e == WSAEINPROGRESS) {
                int wsa_err = 0;
                int w = sock_wait_connect(s, (int)connect_timeout_ms, wsa_err, &abort);
                if (w > 0) {
                    connected = true;
                } else if (w == -3) {
                    res.error = net_stage_text("cancelled");
                    res.cancelled = true;
                } else if (w == 0) {
                    res.error = net_stage_text("connect_timeout");
                    res.retryable = true;
                } else {
                    if (wsa_err != 0)
                        res.error = tcp_connect_error_text(wsa_err);
                    else
                        res.error = net_stage_text("connect_select");
                    // R11-U04/2: "TLS select hatasi" ile tutarli siniflandirma.
                    // WSA kodu olmayan select/getsockopt kaynakli hazirlik hatasi
                    // gecicidir (transient_error_text "select hatasi" tanir); WSA
                    // kodu varsa transient_connect_error karar verir.
                    res.retryable = transient_connect_error(wsa_err) || transient_error_text(res.error);
                }
            } else {
                res.error = tcp_connect_error_text(e);
                res.retryable = transient_connect_error(e);
            }
        }
    }
    res.tcp.ms = now_ms() - t0;
    if (!connected) {
        closesocket(s);
        res.tcp.ok = false;
        res.cancelled = abort.cancelled;
        res.tcp.detail = res.error.empty() ? net_stage_text("connect_failed") : res.error;
        res.tls.skipped = true;
        res.http.skipped = true;
        res.tls.detail = net_stage_text("tcp_failed");
        res.http.detail = net_stage_text("tcp_failed");
        return res;
    }
    res.tcp.ok = true;
    {
        char buf[96];
        std::snprintf(buf, sizeof buf, "%s:%d baglandi", ipstr, port);
        res.tcp.detail = buf;
    }

    if (plain) {
        // Duz HTTP (yalniz loopback saglayicilari): TLS katmani atlanir.
        // res.ok() tls.ok && http.ok istedigi icin tls.ok=true isaretlenir.
        res.tls.ok = true;
        res.tls.detail = net_stage_text("plain_http");
    } else {
    // ---------------- TLS
    AnchorStore pem_store;
    const br_x509_trust_anchor *tas = rasat_trust_anchors;
    size_t tanum = rasat_trust_anchors_num;
    if (!ca_pem_path.empty()) {
        std::string aerr;
        if (!load_pem_anchors(ca_pem_path, pem_store, aerr)) {
            closesocket(s);
            res.tls.detail = "ca.pem: " + aerr;
            res.error = res.tls.detail;
            res.tls.ms = 0.0;
            res.http.skipped = true;
            res.http.detail = net_stage_text("tls_failed");
            return res;
        }
        tas = &pem_store.anchors[0];
        tanum = pem_store.anchors.size();
    }

    t0 = now_ms();
    std::string terr;
    if (!tls_init(tas, tanum, terr)) {
        closesocket(s);
        res.tls.ms = now_ms() - t0;
        res.tls.detail = terr;
        res.error = terr;
        res.http.skipped = true;
        res.http.detail = net_stage_text("tls_failed");
        return res;
    }
    if (!br_ssl_client_reset(&g_cc, host.c_str(), 0)) {
        closesocket(s);
        res.tls.ms = now_ms() - t0;
        res.tls.detail = net_stage_text("ssl_reset") + tls_error_text(&g_cc.eng);
        res.error = res.tls.detail;
        res.http.skipped = true;
        res.http.detail = net_stage_text("tls_failed");
        return res;
    }

    unsigned long tls_deadline = GetTickCount() + (unsigned long)io_timeout_ms;
    if (!tls_handshake(s, tls_deadline, terr, &abort)) {
        closesocket(s);
        res.tls.ms = now_ms() - t0;
        res.tls.detail = terr;
        res.error = terr;
        res.cancelled = abort.cancelled;
        // Gecici ag hatasi (zaman asimi/soket hatasi/kopma) retry edilebilir;
        // X.509 dogrulama ve protokol hatasi kalicidir.
        res.retryable = !abort.cancelled && transient_error_text(terr);
        res.http.skipped = true;
        res.http.detail = net_stage_text("tls_failed");
        return res;
    }
    res.tls.ok = true;
    res.tls.ms = now_ms() - t0;
    {
        unsigned ver = br_ssl_engine_get_version(&g_cc.eng);
        const char *verstr = (ver == BR_TLS12)
                                 ? "TLSv1.2"
                                 : (ver == BR_TLS11 ? "TLSv1.1"
                                                    : (ver == BR_TLS10 ? "TLSv1.0" : "TLS?"));
        const char *proto = br_ssl_engine_get_selected_protocol(&g_cc.eng);
        // U3: br_ssl_client_get_server_curve sunucu SERTIFIKASININ anahtar egrisini
        // dondurur (RSA sertifikada 0), ECDHE egrisini degil.
        int cert_curve = br_ssl_client_get_server_curve(&g_cc);
        const char *cert_key =
            (cert_curve == BR_EC_secp256r1)
                ? "EC P-256"
                : (cert_curve == BR_EC_secp384r1
                       ? "EC P-384"
                       : (cert_curve == BR_EC_secp521r1 ? "EC P-521" : net_stage_text("rsa_none")));
        char buf[192];
        std::snprintf(buf, sizeof buf, L("%s, ALPN %s, certificate %s (chain verified)", "%s, ALPN %s, sertifika %s (zincir dogrulandi)"), verstr,
                      proto != 0 ? proto : net_stage_text("tls_none"), cert_key);
        res.tls.detail = buf;
    }
    } // !plain

    // ---------------- HTTP
    t0 = now_ms();
    std::string req = build_request(method, host, port, headers, path, body);
    unsigned long http_deadline = GetTickCount() + (unsigned long)io_timeout_ms;
    ResponseReader reader;
    reader.sink = sink;
    reader.streaming = streaming;
    // Akis modunda baytlar arasi bosluk sinirlidir (her okumada tazelenir).
    unsigned long idle_timeout_ms = streaming ? io_timeout_ms : 0;
    std::string hterr;
    bool fully_sent = false;
    bool sent = false;
    if (plain) {
        sent = plain_send_all(s, req, http_deadline, &abort, hterr);
        fully_sent = sent;
    } else {
        sent = tls_send(s, req, http_deadline, &reader, hterr, &abort, &fully_sent);
    }
    int r = -1;
    if (sent) {
        r = plain ? plain_read_response(s, http_deadline, idle_timeout_ms, reader, &abort)
                  : tls_read_response(s, http_deadline, idle_timeout_ms, reader, &abort);
    }

    // U3/YO-04: yalniz normal tamamlanan istekte close_notify gonder; iptal,
    // yarim gonderim, sink durdurma veya hata yolunda 1000 ms bloklama olmadan
    // dogrudan soketi kapat.
    if (!plain && sent && fully_sent && !abort.cancelled && !reader.cancelled &&
        !reader.sink_stopped && !reader.error && reader.complete) {
        tls_shutdown(s, &abort);
    }
    closesocket(s);

    res.status = reader.head_done ? reader.head.status : 0;
    if (reader.head_done) {
        const std::string *ra = reader.head.find("Retry-After");
        if (ra != 0)
            res.retry_after = ra->substr(0, 64);
    }
    res.http.ms = now_ms() - t0;
    res.cancelled = reader.cancelled || abort.cancelled;

    // K1: zaman asimi, okuma hatasi, 8 MB asimi, yarim baslik ve eksik/bozuk
    // govde basari sayilmaz; ag hatasi (reader.err) korunur.
    std::string herr;
    if (!sent) {
        herr = hterr.empty() ? net_stage_text("req_not_sent") : hterr;
    } else if (r < 0) {
        herr = reader.err.empty() ? (hterr.empty() ? net_stage_text("resp_unreadable") : hterr) : reader.err;
    } else if (reader.error) {
        herr = reader.err.empty() ? net_stage_text("resp_unprocessed") : reader.err;
    } else if (!reader.complete) {
        herr = net_stage_text("resp_incomplete");
    } else if (!reader.head_done) {
        herr = net_stage_text("http_no_status_line");
    }
    if (!herr.empty()) {
        res.http.detail = herr;
        res.error = herr;
        // Yalniz gecici ag/akis kopmasi retryable; 8 MB siniri, ayristirma
        // hatalari ve cagiranin durdurdugu akis kalici.
        res.retryable = !res.cancelled && !reader.sink_stopped && transient_error_text(herr);
        return res;
    }

    res.body = reader.body;
    res.http.ok = true;
    {
        char buf[160];
        std::snprintf(buf, sizeof buf, "HTTP %d %s", reader.head.status,
                      reader.head.reason.empty() ? "" : reader.head.reason.c_str());
        res.http.detail = buf;
    }
    return res;
}

NetResult https_request(const std::string &host, int port, const std::string &path,
                        const std::vector<std::pair<std::string, std::string> > &headers,
                        const std::string &body, const std::string &ca_pem_path,
                        unsigned long connect_timeout_ms, unsigned long io_timeout_ms) {
    return https_perform("POST", false, host, port, path, headers, body, ca_pem_path,
                         connect_timeout_ms, io_timeout_ms, 0, 0, false);
}

NetResult https_request_stream(const std::string &host, int port, const std::string &path,
                               const std::vector<std::pair<std::string, std::string> > &headers,
                               const std::string &body, const std::string &ca_pem_path,
                               unsigned long connect_timeout_ms, unsigned long idle_timeout_ms,
                               const std::function<bool(const char *, size_t)> &sink,
                               volatile long *cancel_flag) {
    return https_perform("POST", false, host, port, path, headers, body, ca_pem_path,
                         connect_timeout_ms, idle_timeout_ms, &sink, cancel_flag, true);
}

NetResult net_get(const std::string &host, int port, const std::string &path,
                  const std::vector<std::pair<std::string, std::string> > &headers,
                  const std::string &ca_pem_path, unsigned long connect_timeout_ms,
                  unsigned long io_timeout_ms, bool plain_http) {
    return https_perform("GET", plain_http, host, port, path, headers, std::string(), ca_pem_path,
                         connect_timeout_ms, io_timeout_ms, 0, 0, false);
}

NetResult net_request_stream(const std::string &host, int port, const std::string &path,
                             const std::vector<std::pair<std::string, std::string> > &headers,
                             const std::string &body, const std::string &ca_pem_path,
                             unsigned long connect_timeout_ms, unsigned long idle_timeout_ms,
                             const std::function<bool(const char *, size_t)> &sink,
                             volatile long *cancel_flag, bool plain_http) {
    return https_perform("POST", plain_http, host, port, path, headers, body, ca_pem_path,
                         connect_timeout_ms, idle_timeout_ms, &sink, cancel_flag, true);
}

} // namespace rasat
