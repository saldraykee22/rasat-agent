// Rasat Agent — HTTP retry politikasi (v0.0.4, Dev-Plan §3.1 madde 5). Saf ve
// deterministtir: ayni girdi + ayni seed -> ayni karar. <windows.h> icermez.
//
// Tablo: en cok 3 fiziksel deneme.
//   - 429: Retry-After (saniye ya da HTTP-date) oncelikli, tavan 600 s; basligin
//     cozulemedigi durumda ustel geri cekilme.
//   - 500/502/503/529, zaman asimi/baglanti hatasi: min(2*2^(n-1), 60) s +
//     en cok %50 jitter (seed'den). Yalniz tasima katmaninin `retryable` olarak
//     isaretledigi gecici ag hatalari bu yola girer; kalici yerel hatalar
//     (anahtar/base_url/ca.pem/X.509) hic retry edilmez.
//   - 400/401/402/403/404: aninda abort.
//   - 413: budama + 1 retry karari (prune_then_retry); bir kez, deneme no ne
//     olursa olsun (policy.pruned_for_413).
//   - Ilk SSE baytindan sonra (stream_started) hicbir zaman retry yok.
#ifndef RASAT_CORE_RETRY_H
#define RASAT_CORE_RETRY_H

#include <string>

namespace rasat {

struct RetryDecision {
    bool retry = false;
    long long wait_ms = 0;          // bir sonraki fiziksel denemeden once bekleme
    bool prune_then_retry = false;  // 413: once baglam budanmali, sonra tek retry
    std::string abort_reason;       // retry=false ise dolu (ornegin "http_403")
    std::string reason;             // tanilama: "retry_after", "http_500_backoff", ...
};

struct RetryPolicy {
    int max_attempts = 3;                  // toplam fiziksel deneme (ilk deneme dahil)
    long long backoff_cap_ms = 60000;      // ustel geri cekilme tavani
    long long retry_after_cap_ms = 600000; // Retry-After tavani (600 s)
    bool stream_started = false;           // ilk SSE bayti gorulduyse retry yok
    long long now_epoch = 0;               // HTTP-date icin "simdi"; 0 = time(NULL)
    // 413 budama+retry bir kez yapilir; hangi fiziksel denemede gelirse gelsin.
    bool pruned_for_413 = false;           // daha once budandi mi (tekrar budama yok)
};

// attempt: simdiye kadar yapilmis fiziksel deneme sayisi (1 tabanli).
// http_status 0 + transport_error=true: yalniz gecici ag hatasi (zaman asimi /
// baglanti reddi-sifirlama / yanit basligi gelmeden kopma).
RetryDecision decide_retry(int http_status, const std::string &retry_after_header, int attempt,
                           bool transport_error, unsigned jitter_seed);

RetryDecision decide_retry(int http_status, const std::string &retry_after_header, int attempt,
                           bool transport_error, unsigned jitter_seed, const RetryPolicy &policy);

// v0.1: TCP connect WSA hatasi icin kisa kullanici yonlendirmesi (bosa izin yok).
// WSA kodu cagiranda korunur ("TCP connect hatasi (WSA 10061): <metin>"); burada
// yalniz sonraki adim dondurulur. Taninmayan kodda bos dize.
std::string connect_error_hint(int wsa_code);

} // namespace rasat

#endif
