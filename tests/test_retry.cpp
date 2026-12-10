// rasat::decide_retry birim testleri (v0.0.4, Dev-Plan §3.1 madde 5).
// Harici test kutuphanesi yok; son satir "SONUC: N PASS, M FAIL".
#include <cstdio>
#include <string>

#include "../src/core/retry.h"

static int g_checks = 0;
static int g_fail = 0;

static void check_impl(bool ok, const char *what, int line) {
    ++g_checks;
    if (!ok) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n", line, what);
    }
}

static void check_int(long long got, long long want, const char *what, int line) {
    ++g_checks;
    if (got != want) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n  beklenen: %lld\n  gelen  : %lld\n", line, what, want, got);
    }
}

static void check_str(const std::string &got, const std::string &want, const char *what, int line) {
    ++g_checks;
    if (got != want) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n  beklenen: \"%s\"\n  gelen  : \"%s\"\n", line, what,
                    want.c_str(), got.c_str());
    }
}

#define CHECK(x) check_impl((x), #x, __LINE__)
#define CHECK_INT(got, want) check_int((long long)(got), (long long)(want), #got, __LINE__)
#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)

namespace {

using rasat::RetryDecision;
using rasat::RetryPolicy;

RetryDecision decide(int status, const std::string &hdr, int attempt, bool transport = false,
                     unsigned seed = 1) {
    return rasat::decide_retry(status, hdr, attempt, transport, seed);
}

void test_permanent_aborts() {
    const int codes[] = {400, 401, 402, 403, 404};
    for (int i = 0; i < 5; ++i) {
        const RetryDecision d = decide(codes[i], "", 1);
        CHECK(!d.retry);
        CHECK_INT(d.wait_ms, 0);
        CHECK_STR(d.abort_reason, "http_" + std::to_string(codes[i]));
    }
    // Deneme sinirindan once de kalici kod abort eder.
    const RetryDecision d = decide(403, "", 3);
    CHECK(!d.retry);
    CHECK_STR(d.abort_reason, "http_403");
}

void test_server_backoff_and_jitter_bounds() {
    for (int attempt = 1; attempt <= 2; ++attempt) {
        const long long base = attempt == 1 ? 2000 : 4000;
        for (unsigned seed = 0; seed < 64; ++seed) {
            const RetryDecision d = decide(500, "", attempt, false, seed);
            CHECK(d.retry);
            CHECK_INT(d.wait_ms >= base, true);
            CHECK_INT(d.wait_ms <= base + base / 2, true);
            CHECK_STR(d.reason, "http_500_backoff");
        }
    }
    // Ayni seed -> ayni karar (deterministik).
    const RetryDecision a = decide(500, "", 1, false, 12345);
    const RetryDecision b = decide(500, "", 1, false, 12345);
    CHECK_INT(a.wait_ms, b.wait_ms);

    const int codes[] = {502, 503, 529};
    for (int i = 0; i < 3; ++i) {
        const RetryDecision d = decide(codes[i], "", 1, false, 7);
        CHECK(d.retry);
        CHECK_INT(d.wait_ms >= 2000, true);
        CHECK_INT(d.wait_ms <= 3000, true);
    }

    const RetryDecision third = decide(500, "", 3, false, 7);
    CHECK(!third.retry);
    CHECK_STR(third.abort_reason, "max_attempts");
}

void test_transport_error() {
    const RetryDecision d = decide(0, "", 1, true, 3);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms >= 2000, true);
    CHECK_INT(d.wait_ms <= 3000, true);
    CHECK_STR(d.reason, "transport_backoff");

    const RetryDecision last = decide(0, "", 3, true, 3);
    CHECK(!last.retry);
    CHECK_STR(last.abort_reason, "max_attempts");
}

void test_429_retry_after_forms() {
    RetryDecision d = decide(429, "5", 1);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms, 5000);
    CHECK_STR(d.reason, "retry_after");

    d = decide(429, "  7  ", 1);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms, 7000);

    d = decide(429, "601", 1);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms, 600000);

    d = decide(429, "999999999999999999999", 1);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms, 600000);

    d = decide(429, "-5", 1);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms, 0);

    d = decide(429, "0", 1);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms, 0);

    // Cop baslik -> ustel geri cekilme + jitter.
    d = decide(429, "yarin gel", 1, false, 9);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms >= 2000, true);
    CHECK_INT(d.wait_ms <= 3000, true);
    CHECK_STR(d.reason, "http_429_backoff");

    d = decide(429, "", 2, false, 9);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms >= 4000, true);
    CHECK_INT(d.wait_ms <= 6000, true);
}

void test_429_http_date() {
    RetryPolicy p;
    p.now_epoch = 1000000000LL; // 2001-09-09T01:46:40Z

    RetryDecision d = rasat::decide_retry(429, "Sun, 09 Sep 2001 01:46:50 GMT", 1, false, 1, p);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms, 10000);

    d = rasat::decide_retry(429, "Thu, 01 Jan 1970 00:00:00 GMT", 1, false, 1, p);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms, 0);

    d = rasat::decide_retry(429, "Fri, 31 Dec 9999 23:59:59 GMT", 1, false, 1, p);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms, 600000);

    // Cozulemeyen tarih -> ustel geri cekilme.
    d = rasat::decide_retry(429, "Sun, 09 Foo 2001 01:46:50 GMT", 1, false, 1, p);
    CHECK(d.retry);
    CHECK_STR(d.reason, "http_429_backoff");

    d = rasat::decide_retry(429, "Sun, 09 Sep 2001 01:46:50 UTC", 1, false, 1, p);
    CHECK(d.retry);
    CHECK_STR(d.reason, "http_429_backoff");

    // Saat dilimi olmadan gelen tarih kabul edilmez (RFC 7231 IMF-fixdate).
    d = rasat::decide_retry(429, "Sun, 09 Sep 2001 01:46:50", 1, false, 1, p);
    CHECK(d.retry);
    CHECK_STR(d.reason, "http_429_backoff");
}

void test_413_prune_then_retry() {
    RetryDecision d = decide(413, "", 1);
    CHECK(d.retry);
    CHECK(d.prune_then_retry);
    CHECK_INT(d.wait_ms, 0);
    CHECK_STR(d.reason, "http_413_prune");

    // r10/O01: budama bir kez yapilir; ikinci 413'te (pruned_for_413 isaretli)
    // tekrar denenmez. Deneme numarasi tek basina karar vermez.
    RetryPolicy pruned;
    pruned.pruned_for_413 = true;
    d = rasat::decide_retry(413, "", 2, false, 1, pruned);
    CHECK(!d.retry);
    CHECK_STR(d.abort_reason, "payload_too_large_after_prune");

    // R11-U04/3: son denemede gelen 413 de budanir; budama max_attempts
    // sayacina takilmaz (tek ek deneme budcesi).
    d = decide(413, "", 3);
    CHECK(d.retry);
    CHECK(d.prune_then_retry);
    CHECK_STR(d.reason, "http_413_prune");
}

void test_413_prune_once_any_attempt() {
    // R10-O01: ilk deneme 503/429/transport ile yeniden denendikten sonra
    // 2. fiziksel denemede gelen 413 de budama+retry yapar.
    RetryPolicy p;
    RetryDecision d = rasat::decide_retry(413, "", 2, false, 1, p);
    CHECK(d.retry);
    CHECK(d.prune_then_retry);
    CHECK_INT(d.wait_ms, 0);
    CHECK_STR(d.reason, "http_413_prune");

    // Budama bir kez: pruned_for_413 isaretliyken hangi denemede gelirse gelsin
    // tekrar budanmaz.
    p.pruned_for_413 = true;
    d = rasat::decide_retry(413, "", 1, false, 1, p);
    CHECK(!d.retry);
    CHECK_STR(d.abort_reason, "payload_too_large_after_prune");
    d = rasat::decide_retry(413, "", 2, false, 1, p);
    CHECK(!d.retry);
    CHECK_STR(d.abort_reason, "payload_too_large_after_prune");

    // R11-U04/3: 413 budamasi max_attempts sayacina takilmaz; sinirda gelen
    // 413 de budanir (tek ek deneme). Diger durumlarda sinir yine once gelir.
    RetryPolicy q;
    q.pruned_for_413 = false;
    d = rasat::decide_retry(413, "", 3, false, 1, q);
    CHECK(d.retry);
    CHECK(d.prune_then_retry);
}

void test_413_at_last_attempt_still_prunes() {
    // R11-U04/3 (denetim 7b): 1. ve 2. deneme 503, 3. (son) deneme ilk kez 413 ->
    // budama + 4. deneme. Sonsuz dongu yok: 413 budamasi turda en fazla bir kez.
    RetryPolicy p;
    RetryDecision d = rasat::decide_retry(503, "", 1, false, 5, p);
    CHECK(d.retry);
    CHECK_STR(d.reason, "http_503_backoff");
    d = rasat::decide_retry(503, "", 2, false, 5, p);
    CHECK(d.retry);
    d = rasat::decide_retry(413, "", 3, false, 5, p);
    CHECK(d.retry);
    CHECK(d.prune_then_retry);
    CHECK_INT(d.wait_ms, 0);
    CHECK_STR(d.reason, "http_413_prune");

    // Budama isaretlendikten sonra 413 yine gelirse tekrar budanmaz.
    p.pruned_for_413 = true;
    d = rasat::decide_retry(413, "", 4, false, 5, p);
    CHECK(!d.retry);
    CHECK_STR(d.abort_reason, "payload_too_large_after_prune");

    // 413 disi gecici hata 4. denemede max_attempts ile kesilir (ek budce yok).
    d = rasat::decide_retry(503, "", 4, false, 5, p);
    CHECK(!d.retry);
    CHECK_STR(d.abort_reason, "max_attempts");

    // max_attempts=1 olsa bile 413 icin yalnizca BIR ek deneme verilir.
    RetryPolicy q;
    q.max_attempts = 1;
    d = rasat::decide_retry(413, "", 1, false, 5, q);
    CHECK(d.retry);
    CHECK(d.prune_then_retry);
    q.pruned_for_413 = true;
    d = rasat::decide_retry(413, "", 2, false, 5, q);
    CHECK(!d.retry);
    CHECK_STR(d.abort_reason, "payload_too_large_after_prune");
    d = rasat::decide_retry(0, "", 2, true, 5, q);
    CHECK(!d.retry);
    CHECK_STR(d.abort_reason, "max_attempts");
}

void test_stream_started_blocks_every_retry() {
    RetryPolicy p;
    p.stream_started = true;
    const int codes[] = {429, 500, 502, 503, 529, 413};
    for (int i = 0; i < 6; ++i) {
        const RetryDecision d = rasat::decide_retry(codes[i], "1", 1, false, 1, p);
        CHECK(!d.retry);
        CHECK_INT(d.wait_ms, 0);
        CHECK_STR(d.abort_reason, "stream_started");
    }
    const RetryDecision t = rasat::decide_retry(0, "", 1, true, 1, p);
    CHECK(!t.retry);
    CHECK_STR(t.abort_reason, "stream_started");
}

void test_custom_policy() {
    RetryPolicy p;
    p.max_attempts = 2;
    RetryDecision d = rasat::decide_retry(500, "", 2, false, 1, p);
    CHECK(!d.retry);
    CHECK_STR(d.abort_reason, "max_attempts");

    RetryPolicy cap;
    cap.retry_after_cap_ms = 5000;
    d = rasat::decide_retry(429, "10", 1, false, 1, cap);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms, 5000);

    RetryPolicy backoff;
    backoff.backoff_cap_ms = 3000;
    d = rasat::decide_retry(500, "", 2, false, 1, backoff);
    CHECK(d.retry);
    CHECK_INT(d.wait_ms >= 3000, true);
    CHECK_INT(d.wait_ms <= 4500, true);
}

void test_unknown_status_aborts() {
    const RetryDecision d = decide(418, "", 1);
    CHECK(!d.retry);
    CHECK_STR(d.abort_reason, "http_418");
    const RetryDecision ok = decide(200, "", 1);
    CHECK(!ok.retry);
    CHECK_STR(ok.abort_reason, "http_200");
}

void test_connect_error_hint() {
    // v0.1: WSA kodu korunur, sonraki adim kisa metinle soylenir.
    const std::string refused = rasat::connect_error_hint(10061);
    CHECK(refused.find("bağlantı reddedildi") != std::string::npos);
    CHECK(refused.find("URL/port") != std::string::npos);
    CHECK(refused.find("güvenlik duvarı") != std::string::npos);
    CHECK(rasat::connect_error_hint(10060).find("zaman aşımı") != std::string::npos);
    CHECK(rasat::connect_error_hint(10051).find("ağa ulaşılamıyor") != std::string::npos);
    CHECK(rasat::connect_error_hint(10065).find("sunucuya ulaşılamıyor") != std::string::npos);
    CHECK(rasat::connect_error_hint(11001).find("çözümlenemedi") != std::string::npos);
    // Taninmayan kod: bos (cagiran yalniz WSA kodunu yazar).
    CHECK_STR(rasat::connect_error_hint(0), "");
    CHECK_STR(rasat::connect_error_hint(10013), "");
}

} // namespace

int main() {
    test_permanent_aborts();
    test_server_backoff_and_jitter_bounds();
    test_transport_error();
    test_429_retry_after_forms();
    test_429_http_date();
    test_413_prune_then_retry();
    test_413_prune_once_any_attempt();
    test_413_at_last_attempt_still_prunes();
    test_stream_started_blocks_every_retry();
    test_custom_policy();
    test_unknown_status_aborts();
    test_connect_error_hint();

    std::printf("SONUC: %d PASS, %d FAIL\n", g_checks - g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}
