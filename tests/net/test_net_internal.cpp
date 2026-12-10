// net_tls.cpp ic connect hazirlik kararinin deterministik birim testi (Y8).
// select/getsockopt yalniz bu cevirim biriminde sahtelenir; gercek Winsock cagrisi
// yapilmaz. Boylece "exceptfds set, writefds bos, SO_ERROR=0" fail-open durumu
// her makinede yeniden uretilebilir.

#include <winsock2.h>

#include <cstdio>

static int fake_select_mode = 0;
static int fake_select_calls = 0;
static long fake_max_tv_ms = -1;
static volatile long fake_cancel_flag = 0;
static int fake_cancel_on_call = 0;

int WSAAPI fake_select(int, fd_set *, fd_set *wr, fd_set *ex, const timeval *tv) {
    ++fake_select_calls;
    if (tv != 0) {
        long ms = tv->tv_sec * 1000L + tv->tv_usec / 1000L;
        if (ms > fake_max_tv_ms)
            fake_max_tv_ms = ms;
    }
    if (wr != 0)
        FD_ZERO(wr);
    if (ex != 0)
        FD_ZERO(ex);
    if (fake_select_mode == 4) {
        // Deterministik dilim/iptal modu: r==0 doner, belirlenen cagrida bayragi kurar.
        if (fake_cancel_on_call > 0 && fake_select_calls >= fake_cancel_on_call)
            fake_cancel_flag = 1;
        return 0;
    }
    if ((fake_select_mode == 1 || fake_select_mode == 3) && wr != 0)
        FD_SET((SOCKET)42, wr);
    if ((fake_select_mode == 2 || fake_select_mode == 3) && ex != 0)
        FD_SET((SOCKET)42, ex);
    return 1;
}

int WSAAPI fake_getsockopt(SOCKET, int, int, char *optval, int *optlen) {
    if (optval != 0 && optlen != 0 && *optlen >= (int)sizeof(int)) {
        *(int *)optval = 0;
        *optlen = sizeof(int);
    }
    return 0;
}

#define select fake_select
#define getsockopt fake_getsockopt
#include "../../src/platform/net_tls.cpp"
#undef getsockopt
#undef select

namespace {
int pass = 0;
int fail = 0;

void check(bool ok, const char *what) {
    if (ok) {
        ++pass;
        std::printf("PASS  %s\n", what);
    } else {
        ++fail;
        std::printf("FAIL  %s\n", what);
    }
}
} // namespace

int main() {
    int wsa_err = -1;
    fake_select_mode = 1; // yalniz writefds: baglanti basarili
    check(rasat::sock_wait_connect((SOCKET)42, 100, wsa_err) == 1,
          "Y8 connect: writefds + SO_ERROR=0 basarili");

    fake_select_mode = 2; // yalniz exceptfds, SO_ERROR=0: fail-closed olmali
    wsa_err = -1;
    check(rasat::sock_wait_connect((SOCKET)42, 100, wsa_err) == -1,
          "Y8 connect: exceptfds + SO_ERROR=0 baglanti sayilmaz");

    fake_select_mode = 3; // write+except: yine fail-closed
    wsa_err = -1;
    check(rasat::sock_wait_connect((SOCKET)42, 100, wsa_err) == -1,
          "Y8 connect: writefds olsa da exceptfds reddedilir");

    fake_select_mode = 0; // select hazirlik dondu ama soket kumelerde yok
    wsa_err = -1;
    check(rasat::sock_wait_connect((SOCKET)42, 100, wsa_err) == -1,
          "Y8 connect: writefds/exceptfds disi hazirlik reddedilir");

    // Y7: baslik sinirini bulmadan once tum TLS uygulama parcasini olcen kod
    // 50 KB gecerli baslik + 16 KB govdeyi tek feed cagrisinda yanlis reddeder.
    std::string raw = "HTTP/1.1 200 OK\r\nX-Filler: ";
    raw.append(50 * 1024, 'a');
    raw += "\r\nContent-Length: 16384\r\n\r\n";
    raw.append(16384, 'x');
    rasat::ResponseReader buffered;
    bool fed = buffered.feed(raw.data(), raw.size());
    check(fed && buffered.complete && buffered.body.size() == 16384,
          "Y7 reader tamponlu: 50 KB baslik + ayni feed'deki 16 KB govde kabul");

    rasat::ResponseReader streamed;
    streamed.streaming = true;
    size_t streamed_bytes = 0;
    std::function<bool(const char *, size_t)> sink =
        [&streamed_bytes](const char *, size_t n) -> bool {
        streamed_bytes += n;
        return true;
    };
    streamed.sink = &sink;
    fed = streamed.feed(raw.data(), raw.size());
    check(fed && streamed.complete && streamed_bytes == 16384,
          "Y7 reader akis: 50 KB baslik + ayni feed'deki 16 KB govde kabul");

    // YO-05: dis adrese SYN atmadan deterministik connect iptal testi (<= 250 ms dilim).
    fake_select_mode = 4;
    fake_select_calls = 0;
    fake_max_tv_ms = -1;
    fake_cancel_flag = 0;
    fake_cancel_on_call = 2;
    wsa_err = -1;
    rasat::AbortState conn_abort;
    conn_abort.cancel_flag = &fake_cancel_flag;
    int crc = rasat::sock_wait_connect((SOCKET)42, 5000, wsa_err, &conn_abort);
    check(crc == -3 && conn_abort.cancelled && fake_select_calls == 2 &&
              fake_max_tv_ms > 0 && fake_max_tv_ms <= 250,
          "YO-05 connect iptali: dis ag olmadan <=250 ms dilimde iptal");

    // YO-04: tls_handshake yazma yolu (SENDREC) abort bayragini <=250 ms dilimle yoklar.
    std::string init_err;
    bool tinit = rasat::tls_init(rasat_trust_anchors, rasat_trust_anchors_num, init_err);
    bool treset = tinit && br_ssl_client_reset(&rasat::g_cc, "localhost", 0) != 0;
    fake_select_mode = 4;
    fake_select_calls = 0;
    fake_max_tv_ms = -1;
    fake_cancel_flag = 0;
    fake_cancel_on_call = 2;
    rasat::AbortState hs_abort;
    hs_abort.cancel_flag = &fake_cancel_flag;
    std::string hs_err;
    bool hs_ok = treset &&
                 rasat::tls_handshake((SOCKET)42, GetTickCount() + 5000, hs_err, &hs_abort);
    check(treset && !hs_ok && hs_abort.cancelled && hs_err == "iptal edildi" &&
              fake_select_calls == 2 && fake_max_tv_ms > 0 && fake_max_tv_ms <= 250,
          "YO-04 tls_handshake: yazma beklerken <=250 ms dilimde iptal");

    // YU-01: akisli modda 2xx disi yanit 8 MB ham siniri asarsa kesilir.
    rasat::ResponseReader non2xx;
    non2xx.streaming = true;
    size_t non2xx_sink_calls = 0;
    std::function<bool(const char *, size_t)> non2xx_sink =
        [&non2xx_sink_calls](const char *, size_t) -> bool {
        ++non2xx_sink_calls;
        return true;
    };
    non2xx.sink = &non2xx_sink;
    const char *non2xx_head = "HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\n\r\n";
    bool n_ok = non2xx.feed(non2xx_head, std::strlen(non2xx_head));
    std::string block(65536, 'e');
    for (int i = 0; i < 144 && n_ok; ++i)
        n_ok = non2xx.feed(block.data(), block.size());
    check(!n_ok && non2xx.error && non2xx_sink_calls == 0 && !non2xx.err.empty(),
          "YU-01 reader akis: 2xx disi 9 MB ham yanit sinirda kesilir");

    std::printf("%d/%d PASS\n", pass, pass + fail);
    return fail == 0 ? 0 : 1;
}
