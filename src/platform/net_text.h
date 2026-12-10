// Rasat Agent — --test net aşama ayrıntı metinleri (v1-i18n, platform katmanı).
// Ayrı küçük çeviri birimi: net_tls.cpp bu metinleri anahtarlarla alır; birim
// testleri BearSSL bağlantısı kurmadan bu çevirileri doğrudan sınar.
#ifndef RASAT_PLATFORM_NET_TEXT_H
#define RASAT_PLATFORM_NET_TEXT_H

namespace rasat {

// Anahtara göre seçili dilde aşama/ayrıntı metni döndürür. Bilinmeyen anahtar
// "unknown"/"bilinmiyor" döndürür. Anahtarlar: wsa_startup, wsa, cancelled,
// dns_failed, tcp_cancelled, socket_failed, ioctl_failed, tcp_failed,
// connect_timeout, connect_select, connect_failed, plain_http, tls_failed,
// ssl_reset, no_trusted_root, resp_too_large, resp_headers_too_large,
// resp_headers_incomplete, resp_incomplete, resp_timeout, write_timeout,
// write_error, read_error, server_closed_handshake, server_closed_request,
// tls_close_without_notify, chunked_incomplete ve tls_* (BearSSL hata adları).
const char *net_stage_text(const char *key);

} // namespace rasat

#endif
