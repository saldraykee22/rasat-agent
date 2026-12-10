// Akisli HTTPS tasima testleri (v0.0.2 W-T).
//
//   test_transport.exe            -> yerel TLS mock sunucu senaryolari (offline)
//   test_transport.exe live       -> canli duman testi (OpenCode Go / DeepSeek)
//
// Offline mod RASAT_TEST_ORIGIN (ornek: https://localhost:PORT) ve RASAT_TEST_CA
// (test ca.pem yolu) ortam degiskenlerini ister; tests/net/run_net_tests.sh verir.
//
// Canli mod OPENCODE_API_KEY ortam degiskenini (resolve_config) kullanir; anahtar,
// Authorization basligi ve istek basliklari ASLA yazdirilmaz.

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "cJSON.h"
#include "core/chat_transport.h"
#include "core/config.h"
#include "platform/net_tls.h"

using namespace rasat;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const char *what) {
    if (ok) {
        ++g_pass;
        std::printf("PASS  %s\n", what);
    } else {
        ++g_fail;
        std::printf("FAIL  %s\n", what);
    }
}

unsigned long now_ms() { return GetTickCount(); }

std::string env_or_empty(const char *name) {
    const char *v = std::getenv(name);
    return (v != 0) ? std::string(v) : std::string();
}

// Mock sunucunun /stream_* uclarinda gonderdigi govde (mock_server.py SSE_EVENTS
// ile birebir ayni olmali).
std::string expected_sse() {
    static const char *events[] = {
        "data: {\"id\":\"1\",\"choices\":[{\"delta\":{\"content\":\"Bir\"}}]}\n\n",
        "data: {\"id\":\"1\",\"choices\":[{\"delta\":{\"content\":\" iki\"}}]}\n\n",
        "data: {\"id\":\"1\",\"choices\":[{\"delta\":{\"content\":\" uc\"}}]}\n\n",
        "data: [DONE]\n\n",
    };
    std::string s;
    for (size_t i = 0; i < sizeof events / sizeof events[0]; ++i)
        s += events[i];
    return s;
}

Config offline_config(const std::string &route) {
    Config cfg;
    cfg.api_key = "test-anahtar";
    cfg.base_url = env_or_empty("RASAT_TEST_ORIGIN") + "/" + route;
    cfg.model = "test-model";
    return cfg;
}

struct SinkCapture {
    std::string data;
    int calls;

    SinkCapture() : calls(0) {}
};

BodySink capture_sink(SinkCapture &cap, bool stop_after_first) {
    return [&cap, stop_after_first](const char *d, size_t n) -> bool {
        ++cap.calls;
        cap.data.append(d, n);
        if (stop_after_first)
            return false;
        return true;
    };
}

// ---------------- (a)(b)(c) tam akislar: birlesim birebir ayni olmali
void test_stream_equal(const std::string &route, const std::string &ca,
                       const char *what) {
    TransportResult tr;
    SinkCapture cap;
    {
        ChatTransport t = make_https_chat_transport(offline_config(route), ca);
        BodySink sink = capture_sink(cap, false);
        tr = t("{\"stream\":true}", sink, 0);
    }
    const std::string want = expected_sse();
    char line[160];
    std::snprintf(line, sizeof line, "%s: ok + akis birebir (%d cagri, %u bayt)", what,
                  cap.calls, (unsigned)cap.data.size());
    check(tr.ok && tr.status == 200 && cap.data == want, line);
    if (cap.data != want)
        std::printf("      beklenen %u bayt, alinan %u bayt\n", (unsigned)want.size(),
                    (unsigned)cap.data.size());
}

// ---------------- (d) yarida kesilen chunked akis hata olmali
void test_cut(const std::string &ca) {
    TransportResult tr;
    SinkCapture cap;
    {
        ChatTransport t = make_https_chat_transport(offline_config("stream_cut"), ca);
        BodySink sink = capture_sink(cap, false);
        tr = t("{\"stream\":true}", sink, 0);
    }
    check(!tr.ok && tr.status == 200 && !tr.error.empty(),
          "yarida kesilen chunked akis hata veriyor");
    std::printf("      hata: %s\n", tr.error.c_str());
}

// ---------------- (e) bos zaman asimi: net katmani 1 sn ile
void test_idle_timeout(const std::string &ca) {
    const std::string origin = env_or_empty("RASAT_TEST_ORIGIN");
    BaseUrl base;
    std::string perr;
    if (!parse_base_url(origin + "/stream_hang", base, perr)) {
        check(false, "bosta kalma: test URL ayristirilamadi");
        return;
    }
    std::vector<std::pair<std::string, std::string> > headers;
    headers.push_back(std::make_pair(std::string("Accept"), std::string("text/event-stream")));

    std::string data;
    int calls = 0;
    std::function<bool(const char *, size_t)> sink =
        [&data, &calls](const char *d, size_t n) -> bool {
        ++calls;
        data.append(d, n);
        return true;
    };
    unsigned long t0 = now_ms();
    NetResult res = https_request_stream(base.host, base.port,
                                         base.path_prefix + "/chat/completions", headers,
                                         "{\"stream\":true}", ca, 5000, 1000, sink, 0);
    unsigned long dur = now_ms() - t0;
    check(!res.ok() && !res.error.empty() && dur >= 500 && dur <= 2500,
          "bosta kalma zaman asimi ~1 sn'de hata");
    std::printf("      hata: %s (%lu ms, %d cagri)\n", res.error.c_str(), dur, calls);
}

// ---------------- (f) 2xx degil: sink cagrilmaz, error_body dolu
void test_status_401(const std::string &ca) {
    TransportResult tr;
    SinkCapture cap;
    {
        ChatTransport t = make_https_chat_transport(offline_config("status401"), ca);
        BodySink sink = capture_sink(cap, false);
        tr = t("{\"stream\":true}", sink, 0);
    }
    check(!tr.ok && tr.status == 401 && cap.calls == 0 && !tr.error_body.empty(),
          "401: sink cagrilmadi, status 401, error_body dolu");
    std::printf("      hata: %s / govde: %s\n", tr.error.c_str(), tr.error_body.c_str());
}

// ---------------- (f2) v0.0.4: 429 + Retry-After basligi TransportResult'a gecer
void test_status_429_retry_after(const std::string &ca) {
    TransportResult tr;
    SinkCapture cap;
    {
        ChatTransport t = make_https_chat_transport(offline_config("status429"), ca);
        BodySink sink = capture_sink(cap, false);
        tr = t("{\"stream\":true}", sink, 0);
    }
    check(!tr.ok && tr.status == 429 && cap.calls == 0 && tr.retry_after == "7",
          "429: Retry-After (kucuk harf baslik adi) TransportResult.retry_after'a gecti");
}

// ---------------- (g) iptal: ayri Win32 is parcacigindan 500 ms sonra
struct CancelThreadArg {
    volatile long *flag;
    DWORD delay_ms;
};

DWORD WINAPI cancel_thread_proc(LPVOID p) {
    CancelThreadArg *a = (CancelThreadArg *)p;
    Sleep(a->delay_ms);
    InterlockedExchange((LONG *)a->flag, 1);
    return 0;
}

void test_cancel(const std::string &ca) {
    volatile long flag = 0;
    CancelThreadArg arg;
    arg.flag = &flag;
    arg.delay_ms = 500;
    HANDLE th = CreateThread(0, 0, cancel_thread_proc, &arg, 0, 0);
    if (th == 0) {
        check(false, "iptal: is parcacigi olusturulamadi");
        return;
    }

    TransportResult tr;
    SinkCapture cap;
    unsigned long t0 = now_ms();
    {
        ChatTransport t = make_https_chat_transport(offline_config("stream_slow"), ca);
        BodySink sink = capture_sink(cap, false);
        tr = t("{\"stream\":true}", sink, &flag);
    }
    unsigned long dur = now_ms() - t0;
    WaitForSingleObject(th, 5000);
    CloseHandle(th);

    check(tr.cancelled && !tr.ok && dur <= 1500,
          "iptal: 500 ms + 250 ms tolerans icinde dondu, cancelled");
    std::printf("      %lu ms, hata: %s, %d cagri\n", dur, tr.error.c_str(), cap.calls);
}

// ---------------- sink false: akis cagiran tarafindan durdurulur
void test_sink_stop(const std::string &ca) {
    TransportResult tr;
    SinkCapture cap;
    unsigned long t0 = now_ms();
    {
        ChatTransport t = make_https_chat_transport(offline_config("stream_chunked"), ca);
        BodySink sink = capture_sink(cap, true);
        tr = t("{\"stream\":true}", sink, 0);
    }
    unsigned long dur = now_ms() - t0;
    bool msg = tr.error.find("durduruldu") != std::string::npos;
    check(!tr.ok && cap.calls == 1 && msg && dur <= 3000,
          "sink false: baglanti kesildi, durduruldu hatasi");
    std::printf("      hata: %s (%lu ms)\n", tr.error.c_str(), dur);
}

// ---------------- fix2: dogrudan https_request / https_request_stream ortak yol testleri
NetResult call_route(const std::string &route, const std::string &ca,
                     const std::string &body, unsigned long timeout_ms, bool streaming,
                     SinkCapture &cap) {
    BaseUrl base;
    std::string perr;
    if (!parse_base_url(env_or_empty("RASAT_TEST_ORIGIN") + "/" + route, base, perr)) {
        NetResult bad;
        bad.error = "test URL ayristirilamadi: " + perr;
        return bad;
    }
    std::vector<std::pair<std::string, std::string> > headers;
    headers.push_back(std::make_pair(std::string("Content-Type"), std::string("application/json")));
    const std::string path = base.path_prefix + "/chat/completions";
    if (streaming) {
        BodySink sink = capture_sink(cap, false);
        return https_request_stream(base.host, base.port, path, headers, body, ca, 5000,
                                    timeout_ms, sink, 0);
    }
    return https_request(base.host, base.port, path, headers, body, ca, 5000, timeout_ms);
}

void test_cl0(bool streaming) {
    SinkCapture cap;
    unsigned long t0 = now_ms();
    NetResult res = call_route("cl0", env_or_empty("RASAT_TEST_CA"), "{}", 700, streaming, cap);
    unsigned long dur = now_ms() - t0;
    bool ok = res.ok() && res.status == 200 && res.body.empty() && cap.data.empty() && dur < 700;
    check(ok, streaming ? "Y2 akis: Content-Length 0 keep-alive hemen tamamlanir"
                        : "Y2 tamponlu: Content-Length 0 keep-alive hemen tamamlanir");
    if (!ok)
        std::printf("      status=%d sure=%lu ms hata=%s\n", res.status, dur, res.error.c_str());
}

void test_early_response(bool streaming) {
    SinkCapture cap;
    std::string big(256 * 1024, 'x');
    unsigned long t0 = now_ms();
    NetResult res = call_route("early", env_or_empty("RASAT_TEST_CA"), big, 1200, streaming, cap);
    unsigned long dur = now_ms() - t0;
    bool ok = res.ok() && res.status == 413 && res.body == "no" && cap.calls == 0 && dur < 1200;
    check(ok, streaming ? "Y4/U1 akis: gonderimdeki erken tam 413 zaman asimina dusmez"
                        : "Y4/U1 tamponlu: gonderimdeki erken tam 413 zaman asimina dusmez");
    if (!ok)
        std::printf("      status=%d sure=%lu ms body=%s hata=%s\n", res.status, dur,
                    res.body.c_str(), res.error.c_str());
}

void test_clean_close(bool streaming) {
    SinkCapture cap;
    NetResult res = call_route("stream_close", env_or_empty("RASAT_TEST_CA"), "{}", 3000,
                               streaming, cap);
    const std::string &got = streaming ? cap.data : res.body;
    check(res.ok() && res.status == 200 && got == expected_sse(),
          streaming ? "Y5 akis: gercek close_notify ile BODY_CLOSE kabul"
                    : "Y5 tamponlu: gercek close_notify ile BODY_CLOSE kabul");
}

void test_abrupt_close(bool streaming) {
    SinkCapture cap;
    NetResult res = call_route("abrupt_close", env_or_empty("RASAT_TEST_CA"), "{}", 2000,
                               streaming, cap);
    bool msg = res.error.find("close_notify") != std::string::npos;
    check(!res.ok() && res.status == 200 && msg,
          streaming ? "Y5 akis: close_notify olmadan BODY_CLOSE kapanisi reddedilir"
                    : "Y5 tamponlu: close_notify olmadan BODY_CLOSE kapanisi reddedilir");
    if (res.ok() || !msg)
        std::printf("      status=%d body=%s hata=%s\n", res.status, res.body.c_str(),
                    res.error.c_str());
}

void test_large_head(bool streaming) {
    SinkCapture cap;
    NetResult res = call_route("largehead", env_or_empty("RASAT_TEST_CA"), "{}", 3000,
                               streaming, cap);
    size_t got = streaming ? cap.data.size() : res.body.size();
    check(res.ok() && res.status == 200 && got == 16384,
          streaming ? "Y7 akis: 50 KB baslik + ayni kayittaki 16 KB govde kabul"
                    : "Y7 tamponlu: 50 KB baslik + ayni kayittaki 16 KB govde kabul");
    if (!res.ok() || got != 16384)
        std::printf("      status=%d govde=%u hata=%s\n", res.status, (unsigned)got,
                    res.error.c_str());
}

void test_pem_path(const std::string &path, bool valid, bool streaming) {
    SinkCapture cap;
    NetResult res = call_route("normal", path, "{}", 2000, streaming, cap);
    bool has_trunc_error = res.error.find("yarim/kirpik") != std::string::npos;
    bool ok = valid ? (res.ok() && res.status == 200) : (!res.ok() && has_trunc_error);
    const char *prefix = valid ? (streaming ? "Y3/O5 akis: CRLF cok bloklu ca.pem kabul"
                                            : "Y3/O5 tamponlu: CRLF cok bloklu ca.pem kabul")
                               : (streaming ? "Y3/O5 akis: yarim yabanci PEM blogu reddedilir"
                                            : "Y3/O5 tamponlu: yarim yabanci PEM blogu reddedilir");
    check(ok, prefix);
    if (!ok)
        std::printf("      status=%d hata=%s\n", res.status, res.error.c_str());
}

void test_early_close(bool streaming) {
    const std::string ca = env_or_empty("RASAT_TEST_CA");
    std::string big(256 * 1024, 'x');
    int ok_runs = 0;
    int last_status = 0;
    std::string last_body;
    std::string last_err;
    for (int i = 0; i < 10; ++i) {
        SinkCapture cap;
        NetResult res = call_route("early_close", ca, big, 3000, streaming, cap);
        if (res.ok() && res.status == 413 && res.body == "no" && cap.calls == 0) {
            ++ok_runs;
        } else {
            last_status = res.status;
            last_body = res.body;
            last_err = res.error;
        }
    }
    check(ok_runs == 10,
          streaming ? "YO-03 akis: sleep'siz early_close 413 10/10 korunur"
                    : "YO-03 tamponlu: sleep'siz early_close 413 10/10 korunur");
    if (ok_runs != 10)
        std::printf("      ok=%d/10 son status=%d body=%s hata=%s\n", ok_runs, last_status,
                    last_body.c_str(), last_err.c_str());
}

void test_early_close_bc(bool streaming) {
    const std::string ca = env_or_empty("RASAT_TEST_CA");
    std::string big(256 * 1024, 'x');
    int ok_runs = 0;
    int last_status = 0;
    std::string last_body;
    std::string last_err;
    for (int i = 0; i < 10; ++i) {
        SinkCapture cap;
        NetResult res = call_route("early_close_bc", ca, big, 3000, streaming, cap);
        if (res.ok() && res.status == 413 && res.body == "no" && cap.calls == 0) {
            ++ok_runs;
        } else {
            last_status = res.status;
            last_body = res.body;
            last_err = res.error;
        }
    }
    check(ok_runs == 10,
          streaming ? "YO-03 akis: sleep'siz early_close_bc 413 10/10 korunur"
                    : "YO-03 tamponlu: sleep'siz early_close_bc 413 10/10 korunur");
    if (ok_runs != 10)
        std::printf("      ok=%d/10 son status=%d body=%s hata=%s\n", ok_runs, last_status,
                    last_body.c_str(), last_err.c_str());
}

void test_cancel_stall_send(const std::string &ca) {
    BaseUrl base;
    std::string perr;
    if (!parse_base_url(env_or_empty("RASAT_TEST_ORIGIN") + "/stall_send", base, perr)) {
        check(false, "YO-04 stall_send: test URL ayristirilamadi");
        return;
    }
    volatile long flag = 0;
    CancelThreadArg arg;
    arg.flag = &flag;
    arg.delay_ms = 300;
    HANDLE th = CreateThread(0, 0, cancel_thread_proc, &arg, 0, 0);
    if (th == 0) {
        check(false, "YO-04 stall_send: is parcacigi olusturulamadi");
        return;
    }
    std::vector<std::pair<std::string, std::string> > headers;
    headers.push_back(std::make_pair(std::string("Content-Type"), std::string("application/json")));
    std::string big(4 * 1024 * 1024, 'a');
    SinkCapture cap;
    BodySink sink = capture_sink(cap, false);
    unsigned long t0 = now_ms();
    NetResult res = https_request_stream(base.host, base.port,
                                         base.path_prefix + "/chat/completions", headers, big, ca,
                                         5000, 5000, sink, &flag);
    unsigned long dur = now_ms() - t0;
    WaitForSingleObject(th, 5000);
    CloseHandle(th);
    check(res.cancelled && !res.ok() && dur <= 600,
          "YO-04 stall_send: iptal <= 600 ms (tls_shutdown bloklamaz)");
    std::printf("      %lu ms, cancelled=%d, hata=%s\n", dur, res.cancelled ? 1 : 0,
                res.error.c_str());
}

void test_big_trailer(const std::string &ca) {
    SinkCapture cap;
    NetResult res = call_route("big_trailer", ca, "{}", 5000, true, cap);
    check(!res.ok() && !res.error.empty(), "YU-01 akis: 64 KB ustu chunked trailer reddedilir");
    if (res.ok())
        std::printf("      beklenmeyen basari: status=%d cap=%u\n", res.status,
                    (unsigned)cap.data.size());
    else
        std::printf("      hata: %s\n", res.error.c_str());
}

void test_big_non2xx(const std::string &ca) {
    SinkCapture cap;
    NetResult res = call_route("big_non2xx", ca, "{}", 15000, true, cap);
    check(!res.ok() && res.status == 500 && cap.calls == 0 && !res.error.empty(),
          "YU-01 akis: 2xx disi 9 MB ham yanit ust sinirda kesilir");
    if (res.ok())
        std::printf("      beklenmeyen basari: status=%d body=%u\n", res.status,
                    (unsigned)res.body.size());
    else
        std::printf("      status=%d hata=%s\n", res.status, res.error.c_str());
}

void test_cancel_precancelled(const std::string &ca) {
    // YO-05: dis aga SYN atmadan yerel akisli istek on-iptal testi.
    // Asil connect 250 ms dilim iptali test_net_internal.cpp'de deterministik sinanir.
    BaseUrl base;
    std::string perr;
    if (!parse_base_url(env_or_empty("RASAT_TEST_ORIGIN") + "/normal", base, perr)) {
        check(false, "on-iptal: test URL ayristirilamadi");
        return;
    }
    volatile long flag = 1;
    std::vector<std::pair<std::string, std::string> > headers;
    SinkCapture cap;
    BodySink sink = capture_sink(cap, false);
    unsigned long t0 = now_ms();
    NetResult res = https_request_stream(base.host, base.port, "/", headers, "{}", ca, 5000, 1000,
                                         sink, &flag);
    unsigned long dur = now_ms() - t0;
    check(res.cancelled && !res.ok() && dur <= 200,
          "YO-05 yerel on-iptal: bayrak 1 iken dis aga cikmadan hemen iptal");
}

// ---------------- r10/O02: retryable bayragi net_tls'de dogru yerlerde
void test_retryable_flags(const std::string &ca) {
    { // gecersiz base_url: yapilandirma hatasi, retry yok.
        Config cfg = offline_config("normal");
        cfg.base_url = "http://localhost:1/v1"; // yalniz https:// desteklenir
        ChatTransport t = make_https_chat_transport(cfg, ca);
        SinkCapture cap;
        TransportResult tr = t("{}", capture_sink(cap, false), 0);
        check(!tr.ok && tr.status == 0 && !tr.retryable,
              "gecersiz base_url: status 0, retryable=false");
        std::printf("      hata: %s\n", tr.error.c_str());
    }
    { // eksik API anahtari: yapilandirma hatasi, retry yok.
        Config cfg = offline_config("normal");
        cfg.api_key.clear();
        ChatTransport t = make_https_chat_transport(cfg, ca);
        SinkCapture cap;
        TransportResult tr = t("{}", capture_sink(cap, false), 0);
        check(!tr.ok && tr.status == 0 && !tr.retryable,
              "API anahtari yok: status 0, retryable=false");
        std::printf("      hata: %s\n", tr.error.c_str());
    }
    { // kapali port: TCP baglanti reddi gecici ag hatasi.
        Config cfg = offline_config("normal");
        cfg.base_url = "https://127.0.0.1:1/v1";
        ChatTransport t = make_https_chat_transport(cfg, ca);
        SinkCapture cap;
        TransportResult tr = t("{}", capture_sink(cap, false), 0);
        check(!tr.ok && tr.status == 0 && tr.retryable,
              "TCP baglanti reddi: status 0, retryable=true");
        std::printf("      hata: %s\n", tr.error.c_str());
    }
    { // X.509 dogrulama: gomulu kokler test sertifikasina guvenmez, retry yok.
        ChatTransport t = make_https_chat_transport(offline_config("normal"), "");
        SinkCapture cap;
        TransportResult tr = t("{}", capture_sink(cap, false), 0);
        check(!tr.ok && tr.status == 0 && !tr.retryable,
              "X.509 dogrulama hatasi: status 0, retryable=false");
        std::printf("      hata: %s\n", tr.error.c_str());
    }
    { // yanit basligi gelmeden kopma: gecici.
        ChatTransport t = make_https_chat_transport(offline_config("halfhead"), ca);
        SinkCapture cap;
        TransportResult tr = t("{}", capture_sink(cap, false), 0);
        check(!tr.ok && tr.retryable, "yanit basligi gelmeden kopma: retryable=true");
        std::printf("      hata: %s\n", tr.error.c_str());
    }
    { // 8 MB boyut siniri: kalici, retry yok (dogrudan net katmani).
        SinkCapture cap;
        NetResult res = call_route("bigcl", ca, "{}", 5000, false, cap);
        check(!res.ok() && !res.retryable, "8 MB Content-Length siniri: retryable=false");
        std::printf("      hata: %s\n", res.error.c_str());
    }
}

int run_offline() {
    const std::string origin = env_or_empty("RASAT_TEST_ORIGIN");
    const std::string ca = env_or_empty("RASAT_TEST_CA");
    if (origin.empty() || ca.empty()) {
        std::printf("RASAT_TEST_ORIGIN ve RASAT_TEST_CA gerekli (tests/net/run_net_tests.sh verir)\n");
        return 2;
    }

    // Once fix2 regresyonlari: her ikisi de dogrudan iki public HTTPS yolunu kullanir.
    test_cl0(false);
    test_cl0(true);
    test_early_response(false);
    test_early_response(true);
    test_clean_close(false);
    test_clean_close(true);
    test_abrupt_close(false);
    test_abrupt_close(true);
    test_large_head(false);
    test_large_head(true);
    const std::string crlf_ca = env_or_empty("RASAT_TEST_CRLF_CA");
    const std::string trunc_ca = env_or_empty("RASAT_TEST_TRUNC_CA");
    if (!crlf_ca.empty()) {
        test_pem_path(crlf_ca, true, false);
        test_pem_path(crlf_ca, true, true);
    }
    if (!trunc_ca.empty()) {
        test_pem_path(trunc_ca, false, false);
        test_pem_path(trunc_ca, false, true);
    }
    test_early_close(false);
    test_early_close(true);
    test_early_close_bc(false);
    test_early_close_bc(true);
    test_cancel_stall_send(ca);
    test_big_trailer(ca);
    test_big_non2xx(ca);
    test_cancel_precancelled(ca);

    test_stream_equal("stream_chunked", ca, "chunked SSE");
    test_stream_equal("stream_cl", ca, "Content-Length SSE");
    test_stream_equal("stream_close", ca, "kapanisa kadar SSE");
    test_cut(ca);
    test_idle_timeout(ca);
    test_status_401(ca);
    test_status_429_retry_after(ca);
    test_retryable_flags(ca);
    test_cancel(ca);
    test_sink_stop(ca);

    std::printf("\n%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}

// ---------------- canli duman testi
void append_json_string(cJSON *obj, const char *key, const std::string &value) {
    cJSON_AddStringToObject(obj, key, value.c_str());
}

int run_live() {
    Config cfg = resolve_config(".");
    if (cfg.api_key.empty()) {
        std::printf("OPENCODE_API_KEY yok; canli test atlandi\n");
        return 2;
    }
    if (cfg.model.empty())
        cfg.model = "deepseek-v4.1-flash";

    cJSON *root = cJSON_CreateObject();
    append_json_string(root, "model", cfg.model);
    cJSON *messages = cJSON_AddArrayToObject(root, "messages");
    cJSON *msg = cJSON_CreateObject();
    append_json_string(msg, "role", "user");
    append_json_string(msg, "content", "1'den 5'e kadar say");
    cJSON_AddItemToArray(messages, msg);
    cJSON_AddBoolToObject(root, "stream", 1);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (json == 0) {
        std::printf("istek JSON'u olusturulamadi\n");
        return 2;
    }
    std::string request_json = json;
    cJSON_free(json);

    // Basliklar/anahtar burada LOGLANMAZ; yalniz sayilar yazilir.
    SinkCapture cap;
    ChatTransport transport = make_https_chat_transport(cfg, "");
    BodySink sink = capture_sink(cap, false);
    unsigned long t0 = now_ms();
    TransportResult tr = transport(request_json, sink, 0);
    unsigned long dur = now_ms() - t0;

    bool done = cap.data.find("data: [DONE]") != std::string::npos;
    std::printf("canli akis: status=%d ok=%d bayt=%u cagri=%d done=%d sure=%lu ms\n",
                tr.status, tr.ok ? 1 : 0, (unsigned)cap.data.size(), cap.calls, done ? 1 : 0,
                dur);
    if (!tr.error.empty())
        std::printf("hata: %s\n", tr.error.c_str());

    check(tr.ok && tr.status == 200 && cap.calls > 1 && done,
          "canli akis: gercekten akti + [DONE] goruldu");
    std::printf("\n%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char **argv) {
    std::string mode = (argc > 1) ? std::string(argv[1]) : std::string();
    if (mode == "live")
        return run_live();
    return run_offline();
}
