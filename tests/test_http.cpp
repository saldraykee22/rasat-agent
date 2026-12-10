// Saf birim testleri: HTTP basligi, Content-Length, Transfer-Encoding ve chunked
// cozucu (ag/TLS yok). Calistirma:
//   i686-w64-mingw32-g++ -std=c++17 -Wall -Wextra -static -Isrc -Isrc/core
//     -o build/test_http.exe tests/test_http.cpp src/core/http.cpp src/core/text.cpp
//   ./build/test_http.exe

#include <cstdio>
#include <string>

#include "core/http.h"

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

ResponseHead head_with(std::vector<Header> headers, int status) {
    ResponseHead h;
    h.status = status;
    h.version = "HTTP/1.1";
    h.headers = headers;
    return h;
}

Header hdr(const char *name, const char *value) {
    Header h;
    h.name = name;
    h.value = value;
    return h;
}

void test_parse_head() {
    ResponseHead h;
    std::string err;
    bool ok = parse_response_head(
        "HTTP/1.1 401 Unauthorized\r\nContent-Type: text/plain\r\nContent-Length: 3", h, err);
    check(ok && h.status == 401 && h.reason == "Unauthorized", "baslik: durum satiri/reason");
    const std::string *cl = h.find("content-length");
    check(cl != 0 && *cl == "3", "baslik: ad buyuk/kucuk harf duyarsiz + deger kirpilmis");
    check(!parse_response_head("BOZUK", h, err), "baslik: durum satiri yoksa reddedilir");

    // Y7: atoi'nun onek kabulu veya baska bir protokol durum satiri olamaz.
    check(!parse_response_head("GARBAGE 200abc OK", h, err),
          "Y7 baslik: HTTP surumu olmayan durum satiri reddedilir");
    check(!parse_response_head("HTTP/1.1 200abc OK", h, err),
          "Y7 baslik: uc rakamli olmayan durum kodu reddedilir");
    check(!parse_response_head("HTTP/2 200 OK", h, err),
          "Y7 baslik: desteklenmeyen HTTP surumu reddedilir");
    check(parse_response_head("HTTP/1.0 200 OK", h, err) && h.status == 200,
          "Y7 baslik: HTTP/1.0 durum satiri kabul edilir");

    // YU-02: baslik adinda bosluk/kontrol karakteri veya bos ad reddedilir (RFC 9112 5.1).
    check(!parse_response_head("HTTP/1.1 200 OK\r\nContent-Length : 2", h, err),
          "YU-02 baslik: ad ile ':' arasinda bosluk reddedilir");
    check(!parse_response_head("HTTP/1.1 200 OK\r\n Content-Length: 2", h, err),
          "YU-02 baslik: ad basinda bosluk reddedilir");
    check(!parse_response_head("HTTP/1.1 200 OK\r\nX-Bad\tName: 1", h, err),
          "YU-02 baslik: ad icinde tab reddedilir");
    check(!parse_response_head("HTTP/1.1 200 OK\r\nX-Bad\x01Name: 1", h, err),
          "YU-02 baslik: ad icinde kontrol karakteri reddedilir");
    check(!parse_response_head("HTTP/1.1 200 OK\r\n: value", h, err),
          "YU-02 baslik: bos baslik adi reddedilir");
    check(!parse_response_head("HTTP/1.1 200 OK\r\nX-Foo: bar\r\n baz\r\nContent-Length: 2", h, err),
          "R9-U1 baslik: ':' icermeyen obs-fold devam satiri reddedilir");
    check(!parse_response_head("HTTP/1.1 200 OK\r\nGarip-satir", h, err),
          "R9-U1 baslik: ':' icermeyen satir reddedilir");
}

void test_chunked_basic() {
    std::string out;
    bool complete = false;
    std::string err;
    bool ok = decode_chunked("5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n", out, complete, err);
    check(ok && complete && out == "hello world", "chunked: iki parca + son parca");

    out.clear();
    complete = false;
    ok = decode_chunked("0\r\n\r\n", out, complete, err);
    check(ok && complete && out.empty(), "chunked: bos govde (0 + trailer sonu)");

    out.clear();
    complete = false;
    ok = decode_chunked("4;ext=1\r\nwiki\r\n0\r\n\r\n", out, complete, err);
    check(ok && complete && out == "wiki", "chunked: boyut uzantisi yok sayilir");

    out.clear();
    complete = false;
    ok = decode_chunked("5\r\nhello\r\n0\r\nX-Trailer: v\r\n\r\n", out, complete, err);
    check(ok && complete && out == "hello", "chunked: trailer blogu atlanir");

    out.clear();
    complete = false;
    ok = decode_chunked("0\r\n\r\nARTIK-VERI", out, complete, err);
    check(ok && complete && out.empty(), "chunked: son parcadan sonraki veri yok sayilir");
}

void test_chunked_crlf() {
    std::string out;
    bool complete = false;
    std::string err;
    // "hello"dan sonra CRLF yerine dogrudan "0" geliyor: RFC 9112 7.1 ihlali.
    check(!decode_chunked("5\r\nhello0\r\n\r\n", out, complete, err),
          "chunked: parca sonu CRLF yoksa reddedilir");

    out.clear();
    complete = false;
    check(!decode_chunked("1\r\nA\rX", out, complete, err),
          "chunked: CRLF yerine tek bayt gelirse reddedilir");

    out.clear();
    complete = false;
    err.clear();
    check(!decode_chunked("zz\r\n", out, complete, err), "chunked: gecersiz boyut reddedilir");

    out.clear();
    complete = false;
    err.clear();
    check(!decode_chunked("FFFFFFFFFFFFFF\r\n", out, complete, err),
          "chunked: 64 MB ustu parca boyutu reddedilir");

    out.clear();
    complete = false;
    err.clear();
    check(!decode_chunked("800001\r\n", out, complete, err),
          "Y7 chunked: 8 MB ustundeki parca boyutu hemen reddedilir");

    out.clear();
    complete = false;
    err.clear();
    check(!decode_chunked("5\nhello\r\n0\n\n", out, complete, err),
          "Y7 chunked: boyut ve trailer satirinda ciplak LF reddedilir");

    out.clear();
    complete = false;
    err.clear();
    check(!decode_chunked("5\r\r\nhello\r\n0\r\n\r\n", out, complete, err),
          "Y7 chunked: boyut satirinda coklu CR reddedilir");

    out.clear();
    complete = false;
    err.clear();
    check(!decode_chunked("0\r\nX-Test: y\n\r\n", out, complete, err),
          "Y7 chunked: trailer satirinda ciplak LF reddedilir");

    // YU-01: toplam chunked trailer boyutu ust siniri asarsa reddedilir.
    std::string huge_trailer = "2\r\nok\r\n0\r\n";
    for (int i = 0; i < 128; ++i) {
        huge_trailer += "X-Pad: ";
        huge_trailer.append(1000, 'a');
        huge_trailer += "\r\n";
    }
    huge_trailer += "\r\n";
    out.clear();
    complete = false;
    err.clear();
    check(!decode_chunked(huge_trailer, out, complete, err) && !err.empty(),
          "YU-01 chunked: 64 KB ustu toplam trailer reddedilir");
}

void test_chunked_incremental() {
    // Yarim CRLF sonraki cagriya birakilir.
    ChunkedDecoder dec;
    std::string out;
    std::string err;
    const char *part1 = "5\r\nhello\r"; // 9 bayt
    check(dec.feed(part1, 9, out, err) && out == "hello" && !dec.complete(),
          "chunked artimli: yarim CRLF bekler, cozulen veri korunur");
    check(dec.feed("\n0\r\n\r\n", 7, out, err) && dec.complete() && out == "hello",
          "chunked artimli: kalan bayt gelince tamamlanir");

    // Bayt bayt besleme.
    const char *payload = "4\r\nwiki\r\n5\r\npedia\r\n0\r\n\r\n";
    const size_t n = std::string(payload).size();
    ChunkedDecoder d2;
    std::string o2;
    std::string e2;
    bool ok = true;
    for (size_t i = 0; i + 1 < n; ++i) {
        if (!d2.feed(payload + i, 1, o2, e2)) {
            ok = false;
            break;
        }
    }
    check(ok && !d2.complete() && o2 == "wikipedia",
          "chunked artimli: bayt bayt besleme son bayta kadar tamamlanmaz");
    check(d2.feed(payload + n - 1, 1, o2, e2) && d2.complete() && o2 == "wikipedia",
          "chunked artimli: son baytla tamamlanir");

    // Parcalar arasi sinir: boyut satiri ikiye bolunur ("10" = 0x10 = 16 bayt).
    ChunkedDecoder d3;
    std::string o3;
    std::string e3;
    const char *rest = "0\r\n0123456789ABCDEF\r\n0\r\n\r\n";
    check(d3.feed("1", 1, o3, e3) && d3.feed(rest, std::string(rest).size(), o3, e3) &&
              d3.complete() && o3 == "0123456789ABCDEF",
          "chunked artimli: boyut satiri iki parca halinde gelebilir");
}

void test_content_length() {
    std::string err;
    unsigned long long cl = 0;

    BodyMode m = detect_body_mode(head_with({hdr("Content-Length", "5")}, 200), cl, err);
    check(m == BODY_LENGTH && cl == 5, "content-length: gecerli deger");

    m = detect_body_mode(head_with({hdr("Content-Length", "abc")}, 200), cl, err);
    check(m == BODY_INVALID && !err.empty(), "content-length: rakam disi reddedilir");

    m = detect_body_mode(head_with({hdr("Content-Length", "")}, 200), cl, err);
    check(m == BODY_INVALID, "content-length: bos deger reddedilir");

    m = detect_body_mode(head_with({hdr("Content-Length", "12x")}, 200), cl, err);
    check(m == BODY_INVALID, "content-length: karisik deger reddedilir");

    m = detect_body_mode(head_with({hdr("Content-Length", "99999999999999999999")}, 200), cl, err);
    check(m == BODY_INVALID, "content-length: tasma reddedilir");

    m = detect_body_mode(head_with({hdr("Content-Length", "9000000")}, 200), cl, err);
    check(m == BODY_INVALID, "content-length: 8 MB ustu reddedilir");

    m = detect_body_mode(
        head_with({hdr("Content-Length", "5"), hdr("Content-Length", "5")}, 200), cl, err);
    check(m == BODY_LENGTH && cl == 5, "content-length: ayni degerli coklu baslik kabul");

    m = detect_body_mode(
        head_with({hdr("Content-Length", "5"), hdr("Content-Length", "6")}, 200), cl, err);
    check(m == BODY_INVALID, "content-length: celisen coklu baslik reddedilir");
}

void test_transfer_encoding() {
    std::string err;
    unsigned long long cl = 0;

    BodyMode m =
        detect_body_mode(head_with({hdr("Transfer-Encoding", "chunked")}, 200), cl, err);
    check(m == BODY_CHUNKED, "transfer-encoding: tek chunked");

    m = detect_body_mode(head_with({hdr("Transfer-Encoding", "gzip"),
                                    hdr("Transfer-Encoding", "chunked")},
                                   200),
                         cl, err);
    check(m == BODY_CHUNKED, "transfer-encoding: ikinci basliktaki chunked algilanir");

    m = detect_body_mode(head_with({hdr("Transfer-Encoding", "gzip")}, 200), cl, err);
    check(m == BODY_CLOSE, "transfer-encoding: chunked disi kodlama baglanti sonuna kadar");

    m = detect_body_mode(head_with({hdr("Transfer-Encoding", "notchunked")}, 200), cl, err);
    check(m != BODY_CHUNKED, "Y7 transfer-encoding: notchunked alt dizisi chunked degildir");

    m = detect_body_mode(head_with({hdr("Transfer-Encoding", "gzip, chunked")}, 200), cl, err);
    check(m == BODY_CHUNKED, "Y7 transfer-encoding: son token chunked ise chunked");

    m = detect_body_mode(head_with({hdr("Transfer-Encoding", "chunked, gzip")}, 200), cl, err);
    check(m == BODY_INVALID, "Y7 transfer-encoding: chunked son token degilse reddedilir");

    m = detect_body_mode(head_with({hdr("Transfer-Encoding", "chunked"),
                                     hdr("Transfer-Encoding", "gzip")},
                                    200),
                          cl, err);
    check(m == BODY_INVALID, "Y7 transfer-encoding: coklu baslikta sira korunur");

    m = detect_body_mode(head_with({}, 200), cl, err);
    check(m == BODY_CLOSE, "govde modu: basliksiz yanit baglanti sonuna kadar");

    m = detect_body_mode(head_with({hdr("Content-Length", "4")}, 204), cl, err);
    check(m == BODY_NONE, "govde modu: 204 govdesiz");
}

void test_find_head() {
    std::string err;
    ResponseHead h;
    size_t he = 0;

    std::string raw =
        "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
    int r = find_response_head(raw, he, h, err);
    check(r == 1 && h.status == 200 && raw.substr(he) == "ok",
          "1xx: 100 Continue atlanip asil 200 yaniti okunur");

    raw = "HTTP/1.1 103 Early Hints\r\nLink: <x>\r\n\r\nHTTP/1.1 200 OK\r\n\r\n";
    r = find_response_head(raw, he, h, err);
    check(r == 1 && h.status == 200 && he == raw.size(),
          "1xx: baslikli 103 atlanip 200 bulunur");

    raw = "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 2\r\n";
    r = find_response_head(raw, he, h, err);
    check(r == 0, "1xx: asil baslik yarimsa daha fazla veri beklenir");

    raw = "HTTP/1.1 401 Unauthorized\r\nContent-Length: 3\r\n\r\nabc";
    r = find_response_head(raw, he, h, err);
    check(r == 1 && h.status == 401 && raw.substr(he) == "abc", "baslik: 401 + govde konumu");

    raw = "HTTP/1.1 200 OK\r\n";
    r = find_response_head(raw, he, h, err);
    check(r == 0, "baslik: yarim baslik icin 0 doner");

    raw = "HTTP/1.1 999 Bozuk\r\n\r\n";
    r = find_response_head(raw, he, h, err);
    check(r == -1 && !err.empty(), "baslik: gecersiz durum kodu reddedilir");
}

} // namespace

int main() {
    test_parse_head();
    test_chunked_basic();
    test_chunked_crlf();
    test_chunked_incremental();
    test_content_length();
    test_transfer_encoding();
    test_find_head();

    std::printf("\nTEST SONUC: %d/%d PASS, %d FAIL\n", g_pass, g_pass + g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}
