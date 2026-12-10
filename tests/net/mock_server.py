#!/usr/bin/env python3
"""A1 yerel TLS/HTTP mock sunucusu (yalniz Python standart kutuphanesi).

Senaryo, istek yolunun ilk parcasiyla secilir:
  /normal/...   -> 200 + Content-Length JSON
  /chunked/...  -> 200 + Transfer-Encoding: chunked
  /short/...    -> Content-Length 1000 ama 10 bayt gonderip baglantiyi keser
  /halfhead/... -> yarim baslik gonderip keser
  /continue/... -> 100 Continue + ardindan 200 OK
  /hang/...     -> istegi okur, yanit vermeden bekler (zaman asimi testi)
  /bigchunk/... -> chunked 9 MB (8 MB akis siniri)
  /bigcl/...    -> Content-Length 9 MB (baslik siniri)
  /badchunk/... -> parca sonu CRLF eksik chunked akis
  /badcl/...    -> Content-Length: abc (gecersiz baslik)
  /stream_chunked/... -> chunked SSE, olaylar 100 ms arayla
  /stream_cl/...      -> Content-Length'li SSE
  /stream_close/...   -> basliksiz govde, baglanti kapanana kadar
  /stream_cut/...     -> yarida kesilen chunked akis
  /stream_hang/...    -> iki olay + 3 sn sessizlik (bosta kalma zaman asimi)
  /status401/...      -> 401 + JSON govde
  /stream_slow/...    -> 30 sn yavas akis (iptal testi)

Kullanim:
  python mock_server.py --cert tests/net/server.crt --key tests/net/server.key \
      --port-file /tmp/port --port 0
Port dosyaya yazilir; sunucu Ctrl-C / surec sonuna kadar dinler.
"""

import argparse
import socket
import ssl
import sys
import threading
import time

BODY = b'{"choices":[{"message":{"content":"ok"}}]}'

# Akisli tasima testleri: ayni govde hem /stream_* uclarinda hem test_transport.cpp
# icinde birebir ayni olmali (birlesim karsilastirmasi).
SSE_EVENTS = [
    b'data: {"id":"1","choices":[{"delta":{"content":"Bir"}}]}\n\n',
    b'data: {"id":"1","choices":[{"delta":{"content":" iki"}}]}\n\n',
    b'data: {"id":"1","choices":[{"delta":{"content":" uc"}}]}\n\n',
    b'data: [DONE]\n\n',
]
SSE_BODY = b"".join(SSE_EVENTS)
SSE_DELAY = 0.1


def send_chunk(conn, data):
    conn.sendall(("%x\r\n" % len(data)).encode() + data + b"\r\n")


def read_request(conn):
    data = b""
    conn.settimeout(30)
    while b"\r\n\r\n" not in data:
        chunk = conn.recv(4096)
        if not chunk:
            return data
        data += chunk
    head, _, rest = data.partition(b"\r\n\r\n")
    # Y4 / YO-03 / YO-04: erken yanit ve stall_send rotalarinda govde okunmaz.
    if route_of(data) in ("early", "early_close", "early_close_bc", "stall_send"):
        return data
    cl = 0
    for line in head.split(b"\r\n")[1:]:
        if line.lower().startswith(b"content-length:"):
            try:
                cl = int(line.split(b":", 1)[1].strip())
            except ValueError:
                cl = 0
    while len(rest) < cl:
        chunk = conn.recv(min(65536, cl - len(rest)))
        if not chunk:
            break
        rest += chunk
    return data


def route_of(request):
    try:
        line = request.split(b"\r\n", 1)[0].decode("latin1")
        path = line.split(" ")[1]
    except Exception:
        return ""
    parts = [p for p in path.split("?")[0].split("/") if p]
    return parts[0] if parts else ""


def respond(conn, route):
    if route == "chunked":
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                     b"Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n")
        for piece in (b"hello", b" ", b"world"):
            conn.sendall(("%x\r\n" % len(piece)).encode() + piece + b"\r\n")
        conn.sendall(b"0\r\nX-Test: 1\r\n\r\n")
    elif route == "short":
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                     b"Content-Length: 1000\r\nConnection: close\r\n\r\n0123456789")
    elif route == "halfhead":
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Len")
    elif route == "continue":
        conn.sendall(b"HTTP/1.1 100 Continue\r\n\r\n")
        time.sleep(0.05)
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n"
                     b"Connection: close\r\n\r\nok")
    elif route == "hang":
        time.sleep(30)
    elif route == "bigchunk":
        conn.sendall(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
                     b"Connection: close\r\n\r\n")
        chunk = b"x" * 65536
        line = ("%x\r\n" % len(chunk)).encode()
        total = 0
        while total < 9 * 1024 * 1024:
            conn.sendall(line + chunk + b"\r\n")
            total += len(chunk)
        conn.sendall(b"0\r\n\r\n")
    elif route == "bigcl":
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 9437184\r\n"
                     b"Connection: close\r\n\r\n")
        conn.sendall(b"x" * 65536)
    elif route == "badchunk":
        conn.sendall(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
                     b"Connection: close\r\n\r\n5\r\nhello0\r\n\r\n")
    elif route == "badcl":
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: abc\r\n"
                     b"Connection: close\r\n\r\nxxxx")
    elif route == "cl0":
        # Y2: sifir uzunluklu govdede keep-alive; istemci hemen tamamlamali.
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n")
        time.sleep(2)
    elif route == "early":
        # Y4: buyuk istegin govdesi okunmadan erken ve tam 413; baglanti acik kalir.
        conn.sendall(b"HTTP/1.1 413 Payload Too Large\r\nContent-Length: 2\r\n\r\nno")
        time.sleep(2)
    elif route == "early_close":
        # YO-03: time.sleep olmadan erken 413 + Connection: close ve aninda kapanis.
        conn.sendall(b"HTTP/1.1 413 Payload Too Large\r\nContent-Length: 2\r\n"
                     b"Connection: close\r\n\r\nno")
    elif route == "early_close_bc":
        # YO-03: Content-Length yok, erken 413 + close_notify ile aninda kapanis.
        conn.sendall(b"HTTP/1.1 413 Payload Too Large\r\nConnection: close\r\n\r\nno")
    elif route == "stall_send":
        # YO-04: govdeyi okumadan ve yanit vermeden bekle (gonderim tamponunu doldurur).
        time.sleep(5)
    elif route == "big_trailer":
        # YU-01: 64 KB ustu chunked trailer satirlari.
        conn.sendall(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
                     b"Connection: close\r\n\r\n2\r\nok\r\n0\r\n")
        line = b"X-Pad: " + b"a" * 1000 + b"\r\n"
        for _ in range(128):
            conn.sendall(line)
        conn.sendall(b"\r\n")
    elif route == "big_non2xx":
        # YU-01: akisli modda 2xx disi 9 MB chunked yanit.
        conn.sendall(b"HTTP/1.1 500 Internal Server Error\r\nTransfer-Encoding: chunked\r\n"
                     b"Connection: close\r\n\r\n")
        chunk = b"e" * 65536
        line = ("%x\r\n" % len(chunk)).encode()
        total = 0
        while total < 9 * 1024 * 1024:
            conn.sendall(line + chunk + b"\r\n")
            total += len(chunk)
        conn.sendall(b"0\r\n\r\n")
    elif route == "largehead":
        # Y7: yaklasik 50 KB baslik + 16 KB govde ayni son TLS kaydina gelebilir.
        body = b"x" * 16384
        head = (b"HTTP/1.1 200 OK\r\nX-Filler: " + b"a" * (50 * 1024) +
                b"\r\nContent-Length: 16384\r\nConnection: close\r\n\r\n")
        conn.sendall(head + body)
    elif route == "abrupt_close":
        # Y5: uzunluk/parcalama yok; close_notify gondermeden TCP FIN (truncation).
        conn.sendall(b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\npartial")
    elif route == "closearly":
        # El sikismasindan hemen sonra baglantiyi kapat: istek gonderimi/okuma hatasi.
        return
    elif route == "stream_chunked":
        # (a) chunked SSE, olaylar 100 ms arayla
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                     b"Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n")
        for ev in SSE_EVENTS:
            time.sleep(SSE_DELAY)
            send_chunk(conn, ev)
        conn.sendall(b"0\r\n\r\n")
    elif route == "stream_cl":
        # (b) Content-Length'li SSE; govde iki yazimda gonderilir
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                     b"Content-Length: %d\r\nConnection: close\r\n\r\n" % len(SSE_BODY))
        half = len(SSE_BODY) // 2
        conn.sendall(SSE_BODY[:half])
        time.sleep(SSE_DELAY)
        conn.sendall(SSE_BODY[half:])
    elif route == "stream_close":
        # (c) uzunluk/parcalama basligi yok: baglanti kapanana kadar govde
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                     b"Connection: close\r\n\r\n")
        for ev in SSE_EVENTS:
            time.sleep(SSE_DELAY)
            conn.sendall(ev)
    elif route == "stream_cut":
        # (d) yarida kesilen chunked akis: ikinci parca tamamlanmadan kapanis
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                     b"Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n")
        send_chunk(conn, SSE_EVENTS[0])
        conn.sendall(b"1a\r\npartial")
    elif route == "stream_hang":
        # (e) iki olaydan sonra 3 sn sessiz (bos timeout testi)
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                     b"Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n")
        send_chunk(conn, SSE_EVENTS[0])
        time.sleep(3)
        conn.sendall(b"0\r\n\r\n")
    elif route == "status401":
        # (f) 401 + JSON govde (sink cagrilmamali, error_body dolu)
        body = b'{"error":{"message":"gecersiz anahtar"}}'
        conn.sendall(b"HTTP/1.1 401 Unauthorized\r\nContent-Type: application/json\r\n"
                     b"Content-Length: %d\r\nConnection: close\r\n\r\n" % len(body) + body)
    elif route == "status429":
        # v0.0.4: 429 + Retry-After (retry politikasi basligi okuyabilmeli)
        body = b'{"error":{"message":"rate limit"}}'
        conn.sendall(b"HTTP/1.1 429 Too Many Requests\r\nContent-Type: application/json\r\n"
                     b"retry-after: 7\r\n"
                     b"Content-Length: %d\r\nConnection: close\r\n\r\n" % len(body) + body)
    elif route == "stream_slow":
        # (g) 30 sn suren yavas akis (iptal testi)
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                     b"Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n")
        ev = b'data: {"choices":[{"delta":{"content":"x"}}]}\n\n'
        deadline = time.time() + 30
        while time.time() < deadline:
            send_chunk(conn, ev)
            time.sleep(SSE_DELAY)
        conn.sendall(b"0\r\n\r\n")
    else:
        conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                     b"Content-Length: %d\r\nConnection: close\r\n\r\n" % len(BODY) + BODY)


def handle(conn, ctx):
    try:
        tls = ctx.wrap_socket(conn, server_side=True)
    except Exception as exc:  # el sikismasi basarisiz
        print("tls-handshake-fail: %s" % exc, file=sys.stderr, flush=True)
        try:
            conn.close()
        except OSError:
            pass
        return
    try:
        request = read_request(tls)
        route = route_of(request)
        host = ""
        for line in request.split(b"\r\n")[1:]:
            if line.lower().startswith(b"host:"):
                host = line.split(b":", 1)[1].strip().decode("latin1", "replace")
                break
        print("istek: %s host=%s" % (route or "(bos)", host or "(yok)"), flush=True)
        respond(tls, route)
        if route == "abrupt_close":
            # close_notify yok: yalniz TCP kapanisi.
            try:
                tls.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        elif route in ("early_close", "early_close_bc"):
            # YO-03: time.sleep olmadan tek yonlu close_notify gonder ve aninda kapat.
            try:
                tls.settimeout(0)
                raw = tls.unwrap()
            except (OSError, ssl.SSLError):
                raw = None
            # R9-O1: close_notify'dan sonra yalniz yazma yonu kapanir ve okunmamis
            # istemci govdesi kisa sure bosaltilir (sleep degil, ust sinirli okuma);
            # aksi halde Windows close() RST ile close_notify'i ezebilir.
            # Bloklamayan unwrap close_notify'i yollar ama esin cevabini beklerken
            # SSLWantReadError atabilir; o zaman SSLSocket.shutdown TCP'ye iner.
            sock = raw if raw is not None else tls
            try:
                sock.shutdown(socket.SHUT_WR)
                sock.settimeout(0.2)
                drained = 0
                while drained < 4 * 1024 * 1024:
                    chunk = sock.recv(65536)
                    if not chunk:
                        break
                    drained += len(chunk)
            except OSError:
                pass
        else:
            # Normal kapanista gercek TLS close_notify gonder/al. unwrap once
            # bildirimi yollar, sonra esin bildirimini bekler; kisa zaman asimi
            # hatali istemci sonsuz bekleme yaratmasin.
            try:
                tls.settimeout(3)
                tls.unwrap()
            except (OSError, ssl.SSLError):
                pass
    except (OSError, ssl.SSLError) as exc:
        # Istemci 8 MB sinirinda baglantiyi kapatirsa sendall hata verir: beklenen.
        print("baglanti-kapandi: %s" % exc, flush=True)
    finally:
        try:
            tls.close()
        except OSError:
            pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cert", required=True)
    ap.add_argument("--key", required=True)
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--port-file", required=True)
    args = ap.parse_args()

    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.maximum_version = ssl.TLSVersion.TLSv1_2
    ctx.load_cert_chain(args.cert, args.key)
    try:
        ctx.set_ciphers("ECDHE-ECDSA-AES128-GCM-SHA256")
    except ssl.SSLError:
        pass
    try:
        ctx.options |= ssl.OP_NO_TICKET
    except AttributeError:
        pass
    try:
        ctx.set_alpn_protocols(["http/1.1"])
    except NotImplementedError:
        pass

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", args.port))
    srv.listen(16)
    port = srv.getsockname()[1]
    with open(args.port_file, "w", encoding="ascii") as f:
        f.write(str(port))

    print("dinleniyor: 127.0.0.1:%d" % port, flush=True)
    try:
        while True:
            conn, _ = srv.accept()
            threading.Thread(target=handle, args=(conn, ctx), daemon=True).start()
    except KeyboardInterrupt:
        pass
    finally:
        srv.close()


if __name__ == "__main__":
    main()
