#include "retry.h"
#include "core/i18n.h"

#include <ctime>
#include <string>

namespace rasat {
namespace {

std::string trim_ascii(const std::string &s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n'))
        ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n'))
        --e;
    return s.substr(b, e - b);
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

void skip_spaces(const std::string &s, size_t &i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
        ++i;
}

bool read_uint(const std::string &s, size_t &i, int max_digits, unsigned &value) {
    const size_t begin = i;
    unsigned v = 0;
    while (i < s.size() && is_digit(s[i]) && (int)(i - begin) < max_digits) {
        v = v * 10 + (unsigned)(s[i] - '0');
        ++i;
    }
    if (i == begin)
        return false;
    value = v;
    return true;
}

// Retry-After sayisal bicimi: tam sayi saniye. Negatif deger 0'a kirpilir
// (Hermes `parse_retry_after_seconds` ile ayni davranis). Ondalik/cop -> false.
bool parse_delay_seconds(const std::string &raw, long long &secs) {
    const std::string s = trim_ascii(raw);
    if (s.empty())
        return false;
    size_t i = 0;
    bool negative = false;
    if (s[i] == '+') {
        ++i;
    } else if (s[i] == '-') {
        negative = true;
        ++i;
    }
    if (i >= s.size())
        return false;
    long long v = 0;
    for (; i < s.size(); ++i) {
        if (!is_digit(s[i]))
            return false;
        if (v < 1000000000LL)
            v = v * 10 + (s[i] - '0');
    }
    secs = negative ? 0 : v;
    return true;
}

int month_from_name(const std::string &s, size_t pos) {
    static const char *const kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    if (pos + 3 > s.size())
        return 0;
    for (int m = 0; m < 12; ++m) {
        bool same = true;
        for (int k = 0; k < 3; ++k) {
            char a = s[pos + (size_t)k];
            char b = kMonths[m][k];
            if (a >= 'A' && a <= 'Z')
                a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z')
                b = (char)(b - 'A' + 'a');
            if (a != b) {
                same = false;
                break;
            }
        }
        if (same)
            return m + 1;
    }
    return 0;
}

bool is_leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

int days_in_month(int y, int m) {
    static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && is_leap(y))
        return 29;
    return kDays[m - 1];
}

// Howard Hinnant gun algoritmasi: 1970-01-01 = 0. timegm/_mkgmtime'ya bagimli degil.
long long days_from_civil(int y, int m, int d) {
    y -= m <= 2 ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (long long)era * 146097 + (long long)doe - 719468;
}

// RFC 7231 IMF-fixdate: "Sun, 06 Nov 1994 08:49:37 GMT" -> UTC epoch saniye.
// Baska HTTP-date bicimleri (RFC 850, asctime) cozulemez sayilir ve cagiran
// ustel geri cekilmeye duser (brief: tarih ayristirilamazsa ustel).
bool parse_http_date(const std::string &raw, long long &epoch) {
    const std::string s = trim_ascii(raw);
    const size_t comma = s.find(',');
    if (comma == std::string::npos)
        return false;
    size_t i = comma + 1;
    skip_spaces(s, i);

    unsigned day = 0;
    if (!read_uint(s, i, 2, day))
        return false;
    skip_spaces(s, i);

    const int month = month_from_name(s, i);
    if (month == 0)
        return false;
    i += 3;
    if (i >= s.size() || s[i] != ' ')
        return false;
    skip_spaces(s, i);

    unsigned year = 0;
    if (!read_uint(s, i, 4, year) || year < 1970 || year > 9999)
        return false;
    if (i >= s.size() || s[i] != ' ')
        return false;
    skip_spaces(s, i);

    unsigned hh = 0;
    unsigned mm = 0;
    unsigned ss = 0;
    if (!read_uint(s, i, 2, hh) || i >= s.size() || s[i] != ':')
        return false;
    ++i;
    if (!read_uint(s, i, 2, mm) || i >= s.size() || s[i] != ':')
        return false;
    ++i;
    if (!read_uint(s, i, 2, ss))
        return false;
    skip_spaces(s, i);
    if (i + 3 > s.size())
        return false;
    const std::string zone = s.substr(i, 3);
    if (!(zone[0] == 'G' || zone[0] == 'g') || !(zone[1] == 'M' || zone[1] == 'm') ||
        !(zone[2] == 'T' || zone[2] == 't'))
        return false;
    i += 3;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
        ++i;
    if (i != s.size())
        return false;

    if (day < 1 || day > (unsigned)days_in_month((int)year, month))
        return false;
    if (hh > 23 || mm > 59 || ss > 60)
        return false;

    epoch = days_from_civil((int)year, month, (int)day) * 86400 + (long long)hh * 3600 +
            (long long)mm * 60 + (long long)ss;
    return true;
}

long long backoff_base_ms(int attempt, long long cap) {
    long long base = 2000; // 2 * 2^(n-1), n=1
    for (int k = 1; k < attempt && base < cap; ++k)
        base *= 2;
    if (base > cap)
        base = cap;
    return base;
}

unsigned mix32(unsigned x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// [0, base/2] araliginda determinist jitter; seed + attempt + durum ayni ise ayni.
long long jitter_ms(unsigned seed, int attempt, int status, long long base) {
    const long long span = base / 2;
    if (span <= 0)
        return 0;
    const unsigned h = mix32(seed ^ ((unsigned)attempt * 0x9E3779B9u) ^ (unsigned)status);
    return (long long)(h % (unsigned)(span + 1));
}

bool retryable_status(int status) {
    return status == 500 || status == 502 || status == 503 || status == 529;
}

bool permanent_abort_status(int status) {
    return status == 400 || status == 401 || status == 402 || status == 403 || status == 404;
}

RetryDecision abort_with(const std::string &reason) {
    RetryDecision d;
    d.abort_reason = reason;
    return d;
}

std::string http_reason(int status, const char *suffix) {
    return "http_" + std::to_string(status) + suffix;
}

} // namespace

std::string connect_error_hint(int wsa_code) {
    switch (wsa_code) {
    case 10061: // WSAECONNREFUSED
        return L("connection refused; check the URL/port and firewall", "bağlantı reddedildi; URL/port ve güvenlik duvarını kontrol edin");
    case 10060: // WSAETIMEDOUT
        return L("connection timed out; check the URL/port and network connection", "bağlantı zaman aşımına uğradı; URL/port ve ağ bağlantısını kontrol edin");
    case 10051: // WSAENETUNREACH
        return L("network unreachable; check the network connection", "ağa ulaşılamıyor; ağ bağlantısını kontrol edin");
    case 10065: // WSAEHOSTUNREACH
        return L("host unreachable; check the URL and network connection", "sunucuya ulaşılamıyor; URL ve ağ bağlantısını kontrol edin");
    case 11001: // WSAHOST_NOT_FOUND
        return L("server name could not be resolved; check the URL", "sunucu adı çözümlenemedi; URL'yi kontrol edin");
    default:
        return std::string();
    }
}

RetryDecision decide_retry(int http_status, const std::string &retry_after_header, int attempt,
                           bool transport_error, unsigned jitter_seed) {
    return decide_retry(http_status, retry_after_header, attempt, transport_error, jitter_seed,
                        RetryPolicy());
}

RetryDecision decide_retry(int http_status, const std::string &retry_after_header, int attempt,
                           bool transport_error, unsigned jitter_seed, const RetryPolicy &policy) {
    // Ilk SSE baytindan sonra akis yarida birakilamaz: hicbir durumda retry yok.
    if (policy.stream_started)
        return abort_with("stream_started");

    if (attempt < 1)
        attempt = 1;

    if (permanent_abort_status(http_status))
        return abort_with(http_reason(http_status, ""));

    // R11-U04/3: 413 budamasi max_attempts sayacina takilmaz. 413 son denemede
    // ilk kez gelirse bile budama + TEK ek deneme yapilir; sonsuz dongu yoktur
    // cunku budama tur basina en fazla bir kez (policy.pruned_for_413) yapilir ve
    // budama sonrasi gelen 413 / diger gecici hatalar max_attempts ile kesilir.
    if (http_status == 413) {
        // Tek budama denemesi: hangi fiziksel denemede gelirse gelsin bir kez
        // budanir; ikinci 413'te tekrar denemek anlamsiz.
        if (!policy.pruned_for_413) {
            RetryDecision d;
            d.retry = true;
            d.wait_ms = 0;
            d.prune_then_retry = true;
            d.reason = "http_413_prune";
            return d;
        }
        return abort_with("payload_too_large_after_prune");
    }

    if (attempt >= policy.max_attempts)
        return abort_with("max_attempts");

    if (http_status == 429) {
        RetryDecision d;
        d.retry = true;
        long long secs = 0;
        long long when = 0;
        if (parse_delay_seconds(retry_after_header, secs)) {
            long long ms = secs * 1000;
            if (ms > policy.retry_after_cap_ms)
                ms = policy.retry_after_cap_ms;
            d.wait_ms = ms;
            d.reason = "retry_after";
            return d;
        }
        if (parse_http_date(retry_after_header, when)) {
            const long long now = policy.now_epoch > 0 ? policy.now_epoch : (long long)std::time(0);
            long long delta = when - now;
            if (delta < 0)
                delta = 0;
            long long ms = delta * 1000;
            if (ms > policy.retry_after_cap_ms)
                ms = policy.retry_after_cap_ms;
            d.wait_ms = ms;
            d.reason = "retry_after";
            return d;
        }
        // Baslik yok/cozulemedi: ustel geri cekilme + jitter.
        const long long base = backoff_base_ms(attempt, policy.backoff_cap_ms);
        d.wait_ms = base + jitter_ms(jitter_seed, attempt, http_status, base);
        d.reason = "http_429_backoff";
        return d;
    }

    if (retryable_status(http_status) || transport_error) {
        RetryDecision d;
        d.retry = true;
        const long long base = backoff_base_ms(attempt, policy.backoff_cap_ms);
        d.wait_ms = base + jitter_ms(jitter_seed, attempt, http_status, base);
        d.reason = transport_error ? "transport_backoff" : http_reason(http_status, "_backoff");
        return d;
    }

    // Tabloda olmayan durum kodu: guvenli taraf, retry yok.
    return abort_with(http_reason(http_status, ""));
}

} // namespace rasat
