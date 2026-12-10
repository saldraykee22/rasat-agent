#ifndef RASAT_PLATFORM_NET_TLS_H
#define RASAT_PLATFORM_NET_TLS_H

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace rasat {

struct StageResult {
    bool ok;
    bool skipped;
    double ms;
    std::string detail;

    StageResult() : ok(false), skipped(false), ms(0.0) {}
};

struct NetResult {
    StageResult dns;
    StageResult tcp;
    StageResult tls;
    StageResult http;
    int status;
    std::string body;
    std::string error; // ilk onemli hata metni
    bool cancelled;    // cancel_flag ile kesildi (akisli istek)
    // v0.0.4: yalniz gecici ag hatalarinda true (baglanti reddi/sifirlama, zaman
    // asimi, gecici DNS, yanit basligi gelmeden kopma). ca.pem/X.509, WSAStartup,
    // boyut siniri gibi kalici hatalarda false.
    bool retryable;
    std::string retry_after; // v0.0.4: Retry-After basligi (en cok 64 bayt)

    NetResult() : status(0), cancelled(false), retryable(false) {}
    bool ok() const { return tls.ok && http.ok; }
};

// WSA baslatir; basarisizsa false doner (cagiran katman hata bildirir).
bool net_init();
void net_cleanup();

// Tek HTTPS POST. Katmanlar (DNS/TCP/TLS/HTTP) ayri ayri doldurulur.
// ca_pem_path bos degilse gomulu kok listesi yerine o dosya kullanilir.
NetResult https_request(const std::string &host, int port, const std::string &path,
                        const std::vector<std::pair<std::string, std::string> > &headers,
                        const std::string &body, const std::string &ca_pem_path,
                        unsigned long connect_timeout_ms, unsigned long io_timeout_ms);

// Akisli HTTPS POST. 2xx yanitta govde baytlari geldikce sink'e verilir (chunked
// ise cozulmus); NetResult.body bos kalir. 2xx degilse sink cagrilmaz, govdenin ilk
// en cok 64 KiB'i body'ye yazilir. sink false donerse baglanti kapatilir ve
// error="akis cagiran tarafindan durduruldu" olur.
// idle_timeout_ms: iki bayt arasi en uzun bekleme (toplam sure siniri degil).
// cancel_flag != 0: TCP connect ve TLS/HTTP bekleme dilimlerinde en gec ~250 ms
// icinde fark edilir; baglanti kapatilir, cancelled=true ve error="iptal edildi".
// SINIR: gethostbyname engelleyici DNS cagrisi sirasinda bayrak yoklanamaz.
NetResult https_request_stream(const std::string &host, int port, const std::string &path,
                               const std::vector<std::pair<std::string, std::string> > &headers,
                               const std::string &body, const std::string &ca_pem_path,
                               unsigned long connect_timeout_ms, unsigned long idle_timeout_ms,
                               const std::function<bool(const char *, size_t)> &sink,
                               volatile long *cancel_flag);

// v0.1: tek GET (govde yok). Duz HTTP yalniz cagiran katman loopback host
// dogruladiginda (plain_http=true) kullanilir; net katmani semayi kendi
// dogrulamaz ve http:// kabul etmez, host/port cagirandan gelir.
NetResult net_get(const std::string &host, int port, const std::string &path,
                  const std::vector<std::pair<std::string, std::string> > &headers,
                  const std::string &ca_pem_path, unsigned long connect_timeout_ms,
                  unsigned long io_timeout_ms, bool plain_http);

// v0.1: https_request_stream'in duz HTTP (loopback) varyanti. Ayni sozlesme;
// TLS katmani atlanir, govde sonu baglanti kapanisiyla belirlenir.
NetResult net_request_stream(const std::string &host, int port, const std::string &path,
                             const std::vector<std::pair<std::string, std::string> > &headers,
                             const std::string &body, const std::string &ca_pem_path,
                             unsigned long connect_timeout_ms, unsigned long idle_timeout_ms,
                             const std::function<bool(const char *, size_t)> &sink,
                             volatile long *cancel_flag, bool plain_http);

} // namespace rasat

#endif
