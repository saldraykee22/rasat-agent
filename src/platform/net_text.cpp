// Rasat Agent — --test net aşama ayrıntı metinleri (bkz. net_text.h).
#include "platform/net_text.h"

#include <cstring>

#include "core/i18n.h"

namespace rasat {

const char *net_stage_text(const char *key) {
    if (key == 0)
        return L("unknown", "bilinmiyor");
    if (std::strcmp(key, "wsa_startup") == 0)
        return L("WSAStartup failed", "WSAStartup basarisiz");
    if (std::strcmp(key, "wsa") == 0)
        return L("WSA failed", "WSA basarisiz");
    if (std::strcmp(key, "cancelled") == 0)
        return L("cancelled", "iptal edildi");
    if (std::strcmp(key, "dns_failed") == 0)
        return L("DNS failed", "DNS basarisiz");
    if (std::strcmp(key, "tcp_cancelled") == 0)
        return L("TCP cancelled", "TCP iptal edildi");
    if (std::strcmp(key, "socket_failed") == 0)
        return L("socket() failed", "socket() basarisiz");
    if (std::strcmp(key, "ioctl_failed") == 0)
        return L("ioctlsocket(FIONBIO) failed", "ioctlsocket(FIONBIO) basarisiz");
    if (std::strcmp(key, "tcp_failed") == 0)
        return L("TCP failed", "TCP basarisiz");
    if (std::strcmp(key, "connect_timeout") == 0)
        return L("TCP connect timed out", "TCP connect zaman asimi");
    if (std::strcmp(key, "connect_select") == 0)
        return L("TCP select error", "TCP select hatasi");
    if (std::strcmp(key, "connect_failed") == 0)
        return L("connection could not be established", "baglanti kurulamadi");
    if (std::strcmp(key, "plain_http") == 0)
        return L("plain HTTP (no TLS)", "duz HTTP (TLS yok)");
    if (std::strcmp(key, "tls_failed") == 0)
        return L("TLS failed", "TLS basarisiz");
    if (std::strcmp(key, "ssl_reset") == 0)
        return L("br_ssl_client_reset failed: ", "br_ssl_client_reset basarisiz: ");
    if (std::strcmp(key, "no_trusted_root") == 0)
        return L("no trusted root certificate", "guvenilen kok sertifika yok");
    if (std::strcmp(key, "resp_too_large") == 0)
        return L("response exceeded the 8 MB limit", "yanit 8 MB sinirini asti");
    if (std::strcmp(key, "resp_headers_too_large") == 0)
        return L("response headers too large", "yanit basligi cok buyuk");
    if (std::strcmp(key, "resp_headers_incomplete") == 0)
        return L("response headers incomplete", "yanit basligi tamamlanmadi");
    if (std::strcmp(key, "resp_incomplete") == 0)
        return L("response incomplete", "yanit tamamlanmadi");
    if (std::strcmp(key, "resp_timeout") == 0)
        return L("response timed out", "yanit zaman asimi");
    if (std::strcmp(key, "write_timeout") == 0)
        return L("write timed out", "yazma zaman asimi");
    if (std::strcmp(key, "write_error") == 0)
        return L("write error", "yazma hatasi");
    if (std::strcmp(key, "read_error") == 0)
        return L("read error", "okuma hatasi");
    if (std::strcmp(key, "server_closed_handshake") == 0)
        return L("server closed the connection during the handshake",
                 "sunucu el sikismasi sirasinda baglantiyi kapatti");
    if (std::strcmp(key, "server_closed_request") == 0)
        return L("server closed the connection while sending the request",
                 "sunucu istek gonderilirken baglantiyi kapatti");
    if (std::strcmp(key, "tls_close_without_notify") == 0)
        return L("connection dropped without TLS close_notify",
                 "TLS close_notify olmadan baglanti kesildi");
    if (std::strcmp(key, "chunked_incomplete") == 0)
        return L("chunked body incomplete", "chunked govde tamamlanmadi");
    if (std::strcmp(key, "pem_decoder_stuck") == 0)
        return L("PEM decoder made no progress", "PEM cozucu ilerlemedi");
    if (std::strcmp(key, "tls_state_stuck") == 0)
        return L("TLS state is not progressing", "TLS durumu ilerlemiyor");
    if (std::strcmp(key, "tls_send_buffer") == 0)
        return L("TLS send buffer could not be opened", "TLS gonderim tamponu acilmadi");
    if (std::strcmp(key, "tls_record_buffer_missing") == 0)
        return L("TLS record buffer missing", "TLS kayit tamponu yok");
    if (std::strcmp(key, "tls_read_buffer_missing") == 0)
        return L("TLS read buffer missing", "TLS okuma tamponu yok");
    if (std::strcmp(key, "tls_handshake_timeout") == 0)
        return L("TLS handshake timed out", "TLS el sikismasi zaman asimi");
    if (std::strcmp(key, "tls_read_error") == 0)
        return L("TLS read error", "TLS okuma hatasi");
    if (std::strcmp(key, "tls_write_error") == 0)
        return L("TLS write error", "TLS yazma hatasi");
    if (std::strcmp(key, "tls_write_timeout") == 0)
        return L("TLS write timed out", "TLS yazma zaman asimi");
    if (std::strcmp(key, "tls_rw_select") == 0)
        return L("TLS write/read select error", "TLS yazma/okuma select hatasi");
    if (std::strcmp(key, "tls_app_buffer_unreadable") == 0)
        return L("TLS application buffer could not be read", "TLS uygulama tamponu okunamadi");
    if (std::strcmp(key, "stream_stopped") == 0)
        return L("stream stopped by the caller", "akış çağıran tarafından durduruldu");
    if (std::strcmp(key, "ca_prefix") == 0)
        return L("ca.pem ", "ca.pem ");
    if (std::strcmp(key, "ca_empty") == 0)
        return L("ca.pem is empty: ", "ca.pem bos: ");
    if (std::strcmp(key, "ca_no_cert") == 0)
        return L("no certificate in ca.pem: ", "ca.pem icinde sertifika yok: ");
    if (std::strcmp(key, "ca_partial_pem") == 0)
        return L("partial/truncated PEM block in ca.pem: ", "ca.pem icinde yarim/kirpik PEM blogu: ");
    if (std::strcmp(key, "unsupported_root_key") == 0)
        return L("unsupported root key type", "desteklenmeyen kok anahtar tipi");
    if (std::strcmp(key, "invalid_pem") == 0)
        return L("invalid PEM: ", "gecersiz PEM: ");
    if (std::strcmp(key, "invalid_body_mode") == 0)
        return L("invalid body mode", "gecersiz govde modu");
    if (std::strcmp(key, "http_no_status_line") == 0)
        return L("no HTTP status line", "HTTP durum satiri yok");
    if (std::strcmp(key, "req_not_sent") == 0)
        return L("request could not be sent", "istek gonderilemedi");
    if (std::strcmp(key, "resp_unreadable") == 0)
        return L("response could not be read", "yanit okunamadi");
    if (std::strcmp(key, "resp_unprocessed") == 0)
        return L("response could not be processed", "yanit islenemedi");
    if (std::strcmp(key, "rsa_none") == 0)
        return L("RSA/none", "RSA/yok");
    if (std::strcmp(key, "tls_none") == 0)
        return L("none", "yok");
    if (std::strcmp(key, "tls_bad_param") == 0)
        return L("invalid parameter", "gecersiz parametre");
    if (std::strcmp(key, "tls_bad_state") == 0)
        return L("invalid state", "gecersiz durum");
    if (std::strcmp(key, "tls_unsupported_version") == 0)
        return L("unsupported version", "desteklenmeyen surum");
    if (std::strcmp(key, "tls_bad_version") == 0)
        return L("invalid version", "gecersiz surum");
    if (std::strcmp(key, "tls_bad_length") == 0)
        return L("invalid length", "gecersiz uzunluk");
    if (std::strcmp(key, "tls_too_large") == 0)
        return L("record too large", "kayit cok buyuk");
    if (std::strcmp(key, "tls_bad_mac") == 0)
        return L("MAC error", "MAC hatasi");
    if (std::strcmp(key, "tls_no_random") == 0)
        return L("could not obtain randomness", "sistem rastgeleligi alinamadi");
    if (std::strcmp(key, "tls_unexpected") == 0)
        return L("unexpected record", "beklenmeyen kayit");
    if (std::strcmp(key, "tls_bad_cipher") == 0)
        return L("no common cipher suite", "ortak sifre paketi yok");
    if (std::strcmp(key, "tls_bad_compression") == 0)
        return L("compression not supported", "sikistirma desteklenmiyor");
    if (std::strcmp(key, "tls_bad_fraglen") == 0)
        return L("invalid fragment length", "gecersiz parca uzunlugu");
    if (std::strcmp(key, "tls_bad_renego") == 0)
        return L("invalid renegotiation", "gecersiz yeniden muzakere");
    if (std::strcmp(key, "tls_extra_extension") == 0)
        return L("extra extension", "fazladan uzanti");
    if (std::strcmp(key, "tls_bad_sni") == 0)
        return L("invalid SNI", "gecersiz SNI");
    if (std::strcmp(key, "tls_bad_hello_done") == 0)
        return L("invalid ServerHelloDone", "gecersiz ServerHelloDone");
    if (std::strcmp(key, "tls_limit") == 0)
        return L("limit exceeded", "sinir asildi");
    if (std::strcmp(key, "tls_io") == 0)
        return L("I/O error", "G/C hatasi");
    if (std::strcmp(key, "tls_bad_finished") == 0)
        return L("invalid Finished", "gecersiz Finished");
    if (std::strcmp(key, "tls_resume_mismatch") == 0)
        return L("session mismatch", "oturum uyusmazligi");
    if (std::strcmp(key, "tls_invalid_algorithm") == 0)
        return L("invalid algorithm", "gecersiz algoritma");
    if (std::strcmp(key, "tls_bad_signature") == 0)
        return L("invalid signature", "gecersiz imza");
    if (std::strcmp(key, "tls_wrong_key_usage") == 0)
        return L("wrong key usage", "yanlis anahtar kullanimi");
    if (std::strcmp(key, "tls_no_client_auth") == 0)
        return L("no client certificate", "istemci sertifikasi yok");
    if (std::strcmp(key, "tls_x509_not_trusted") == 0)
        return L("chain does not lead to a trusted root", "zincir guvenilen koke baglanmadi");
    if (std::strcmp(key, "tls_x509_bad_server_name") == 0)
        return L("certificate server name does not match",
                 "sertifika sunucu adiyla uyusmuyor");
    if (std::strcmp(key, "tls_x509_expired") == 0)
        return L("certificate validity period is outside the current time",
                 "sertifika gecerlilik suresi disinda");
    if (std::strcmp(key, "tls_x509_bad_signature") == 0)
        return L("certificate signature is invalid", "zincir imzasi gecersiz");
    if (std::strcmp(key, "tls_x509_unsupported") == 0)
        return L("unsupported X.509 feature", "desteklenmeyen X.509 ozelligi");
    if (std::strcmp(key, "tls_generic") == 0)
        return L("TLS error", "TLS hatasi");
    return L("unknown", "bilinmiyor");
}

} // namespace rasat
