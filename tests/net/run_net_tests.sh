#!/usr/bin/env bash
# A1 kabul testleri: (1) saf birim testleri, (2) yerel TLS/HTTP mock sunucu
# senaryolari, (3) test kancasi/uretim exe ayrimi.
#
#   bash tests/net/run_net_tests.sh
#
# Onkosul: RASAT_TEST_HOOKS=1 bash tools/build.sh  (build/rasat-test.exe + rasat.exe)
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

TC="${RASAT_TOOLCHAIN:-/c/projeler/toolchains/mingw32/bin}"
if [ -d "$TC" ]; then
    export PATH="$TC:$PATH"
fi
CXX="${CXX:-i686-w64-mingw32-g++}"
CC="${CC:-i686-w64-mingw32-gcc}"
OPENSSL="${OPENSSL:-openssl}"

pass=0
fail=0

check() { # $1 = ad, $2 = hata kodu (0 basarili)
    if [ "$2" -eq 0 ]; then
        printf 'PASS  %s\n' "$1"
        pass=$((pass + 1))
    else
        printf 'FAIL  %s\n' "$1"
        fail=$((fail + 1))
    fi
}

PY="${PYTHON:-}"
if [ -z "$PY" ]; then
    for cand in python python3; do
        if command -v "$cand" >/dev/null 2>&1 && "$cand" -c "import ssl" >/dev/null 2>&1; then
            PY="$cand"
            break
        fi
    done
fi
if [ -z "$PY" ]; then
    echo "FAIL: Python 3 (ssl modulu ile) bulunamadi"
    exit 2
fi

echo "== 0) onkosullar =="
if [ ! -f build/rasat-test.exe ]; then
    echo "FAIL: build/rasat-test.exe yok. Once: RASAT_TEST_HOOKS=1 bash tools/build.sh"
    exit 2
fi
if [ ! -f build/rasat.exe ]; then
    echo "FAIL: build/rasat.exe yok. Once: RASAT_TEST_HOOKS=1 bash tools/build.sh"
    exit 2
fi
echo "python: $PY / derleyici: $CXX"

echo
echo "== 1) saf birim testleri: tests/test_http.cpp =="
mkdir -p build/obj
if ! "$CC" -std=c99 -Os -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 \
    -c src/platform/xp_compat.c -o build/obj/xp_compat_test.o; then
    check "birim testi: xp_compat derlemesi" 1
elif "$CXX" -std=c++17 -Os -Wall -Wextra -static \
    -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 -Wl,--subsystem,console:5.0 -Isrc -Isrc/core \
    -o build/test_http.exe tests/test_http.cpp src/core/http.cpp src/core/text.cpp src/platform/winenv.cpp \
    build/obj/xp_compat_test.o; then
    if ./build/test_http.exe; then
        check "birim testleri (test_http.exe)" 0
    else
        check "birim testleri (test_http.exe)" 1
    fi
    if bash tools/audit_imports.sh build/test_http.exe >/dev/null 2>&1; then
        check "birim testi import denetimi (XP)" 0
    else
        check "birim testi import denetimi (XP)" 1
    fi
else
    check "birim test derlemesi" 1
fi

echo
echo "== 2) yerel TLS mock sunucu =="
CERTDIR="tests/net/testcerts"
mkdir -p "$CERTDIR"
if [ ! -s "$CERTDIR/server.crt" ] || [ ! -s "$CERTDIR/server.key" ]; then
    echo "test sertifikasi uretiliyor (localhost, EC P-256)..."
    if ! "$OPENSSL" req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
        -keyout "$CERTDIR/server.key" -out "$CERTDIR/server.crt" -days 365 \
        -subj "//CN=localhost" -addext "subjectAltName=DNS:localhost" \
        -addext "basicConstraints=critical,CA:TRUE" >/dev/null 2>&1; then
        echo "FAIL: openssl test sertifikasi uretemedi"
        exit 2
    fi
fi

tmp="$(mktemp -d)"
srv_pid=""
cleanup() {
    if [ -n "$srv_pid" ] && kill -0 "$srv_pid" 2>/dev/null; then
        kill "$srv_pid" 2>/dev/null
    fi
    rm -rf "$tmp"
}
trap cleanup EXIT

cp build/rasat-test.exe "$tmp/rasat-test.exe"
cp build/rasat.exe "$tmp/rasat.exe"
cp "$CERTDIR/server.crt" "$tmp/ca.pem" # test CA'si (exe klasorundeki ca.pem gomulu kokleri ezer)

# Y3/O5: BearSSL pemdec ad tamponu kusurunu tetikleyen uzun yabanci nesne +
# CRLF sertifika ve sertifika sonrasinda END'siz yabanci nesne.
"$PY" - "$CERTDIR/server.crt" "$tmp/ca-crlf.pem" "$tmp/ca-trunc.pem" <<'PY' || exit 2
import pathlib
import sys
cert = pathlib.Path(sys.argv[1]).read_bytes().decode("ascii").replace("\r\n", "\n")
foreign = ("-----BEGIN ENCRYPTED PRIVATE KEY-----\nAAAA\n"
           "-----END ENCRYPTED PRIVATE KEY-----\n")
pathlib.Path(sys.argv[2]).write_bytes((foreign + cert).replace("\n", "\r\n").encode("ascii"))
truncated = cert + "-----BEGIN PRIVATE KEY-----\nAAAA\n"
pathlib.Path(sys.argv[3]).write_bytes(truncated.encode("ascii"))
PY

port_file="$tmp/port"
"$PY" tests/net/mock_server.py --cert "$CERTDIR/server.crt" --key "$CERTDIR/server.key" \
    --port-file "$port_file" >"$tmp/server.log" 2>&1 &
srv_pid=$!
for _ in $(seq 1 100); do
    [ -s "$port_file" ] && break
    sleep 0.1
done
if [ ! -s "$port_file" ]; then
    echo "FAIL: mock sunucu baslamadi"
    cat "$tmp/server.log"
    exit 2
fi
PORT="$(cat "$port_file")"
echo "mock sunucu: 127.0.0.1:$PORT"

run_case() { # ad url beklenen_exit desen max_ms [yok_deseni] [read_timeout_ms]
    local name="$1" url="$2" want="$3" pat="$4" maxms="$5"
    local absent="${6:-}" rto="${7:-3000}"
    local start end out rc dur bad=0
    start=$(date +%s%3N)
    out=$(cd "$tmp" && RASAT_BASE_URL="$url" RASAT_TEST_READ_TIMEOUT_MS="$rto" \
        ./rasat-test.exe --test net 2>&1)
    rc=$?
    end=$(date +%s%3N)
    dur=$((end - start))
    printf '%s\n' "$out" | sed 's/^/    /'
    [ "$rc" -eq "$want" ] || { echo "    -> exit $rc (beklenen $want)"; bad=1; }
    printf '%s\n' "$out" | grep -qF -- "$pat" || { echo "    -> desen yok: $pat"; bad=1; }
    if [ -n "$absent" ] && printf '%s\n' "$out" | grep -qF -- "$absent"; then
        echo "    -> beklenmeyen desen: $absent"
        bad=1
    fi
    if [ "$dur" -gt "$maxms" ]; then
        echo "    -> cok yavas: ${dur} ms > ${maxms} ms"
        bad=1
    fi
    check "$name (exit=$rc, ${dur} ms)" "$bad"
}

run_case "normal 200 + Content-Length" "https://localhost:$PORT/normal/v1" \
    0 "HTTP durum kodu: 200" 15000
run_case "chunked 200" "https://localhost:$PORT/chunked/v1" \
    0 "HTTP durum kodu: 200" 15000
run_case "kisa govde + baglanti kesme" "https://localhost:$PORT/short/v1" \
    1 "govde eksik" 15000
run_case "yarim baslik + kesme" "https://localhost:$PORT/halfhead/v1" \
    1 "basligi tamamlanmadi" 15000
run_case "100 Continue + 200" "https://localhost:$PORT/continue/v1" \
    0 "HTTP durum kodu: 200" 15000
run_case "asili sunucu (okuma zaman asimi 3 sn)" "https://localhost:$PORT/hang/v1" \
    1 "zaman asimi" 8000 "" 3000
run_case "9 MB chunked govde (akis siniri)" "https://localhost:$PORT/bigchunk/v1" \
    1 "8 MB" 30000 "" 20000
run_case "9 MB Content-Length (baslik siniri)" "https://localhost:$PORT/bigcl/v1" \
    1 "8 MB" 15000
run_case "bozuk chunk (parca sonu CRLF yok)" "https://localhost:$PORT/badchunk/v1" \
    1 "CRLF" 15000
run_case "gecersiz Content-Length" "https://localhost:$PORT/badcl/v1" \
    1 "Content-Length gecersiz" 15000
run_case "kapali port connect (O1, <3 sn)" "https://127.0.0.1:1/v1" \
    1 "TCP" 3000 "connect zaman asimi"
run_case "el sikismasi sonrasi erken kapanma" "https://localhost:$PORT/closearly/v1" \
    1 "[FAIL] HTTP" 15000 "[SKIP] HTTP"

# O6: standart disi portta Host basligi "localhost:PORT" olmali (mock sunucu kaydi).
sleep 0.2
if grep -qF "host=localhost:$PORT" "$tmp/server.log"; then
    check "Host basligi portu iceriyor (O6)" 0
else
    check "Host basligi portu iceriyor (O6)" 1
    tail -5 "$tmp/server.log"
fi

echo
echo "== 2b) akisli HTTPS tasima (test_transport.exe) =="
TDIR="build/tests/transport"
mkdir -p "$TDIR/obj"
tr_bad=0
"$CC" -std=c99 -Os -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 \
    -c src/platform/xp_compat.c -o "$TDIR/xp_compat.o" || tr_bad=1
"$CC" -std=c99 -Os -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 \
    -Ithird_party/bearssl/inc -c src/platform/trust_anchors.c -o "$TDIR/trust_anchors.o" || tr_bad=1
"$CC" -std=c99 -Os -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 \
    -Ithird_party/cjson -c third_party/cjson/cJSON.c -o "$TDIR/cJSON.o" || tr_bad=1
bear_objs=()
while IFS= read -r src; do
    obj="$TDIR/obj/$(printf '%s' "$src" | sed 's|[/\\.]|_|g').o"
    bear_objs+=("$obj")
    if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ]; then
        "$CC" -std=c99 -Os -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 \
            -Ithird_party/bearssl/inc -Ithird_party/bearssl/src \
            -c "$src" -o "$obj" || tr_bad=1
    fi
done < <(find third_party/bearssl/src -name '*.c' | sort)
if [ "$tr_bad" -ne 0 ]; then
    check "akisli tasima derlemesi (BearSSL/cJSON/xp_compat)" 1
elif "$CXX" -std=c++17 -Os -Wall -Wextra -static -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 \
    -Wl,--subsystem,console:5.0 -DRASAT_BUILD_EPOCH="$(date +%s)" \
    -Ithird_party/bearssl/inc -Ithird_party/cjson -Isrc -Isrc/platform -Isrc/core \
    -o "$TDIR/test_transport.exe" tests/test_transport.cpp \
    src/platform/chat_transport_https.cpp src/platform/net_tls.cpp \
    src/platform/winenv.cpp src/platform/fs_win32.cpp src/core/config.cpp src/core/provider.cpp src/core/model_list.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/sse.cpp src/core/yaml_min.cpp src/core/text.cpp src/core/http.cpp \
    "$TDIR/xp_compat.o" "$TDIR/trust_anchors.o" "$TDIR/cJSON.o" "${bear_objs[@]}" \
    -lws2_32 -ladvapi32 -lshell32; then
    if RASAT_TEST_ORIGIN="https://localhost:$PORT" RASAT_TEST_CA="$tmp/ca.pem" \
        RASAT_TEST_CRLF_CA="$tmp/ca-crlf.pem" RASAT_TEST_TRUNC_CA="$tmp/ca-trunc.pem" \
        "$TDIR/test_transport.exe"; then
        check "akisli tasima testleri (test_transport.exe)" 0
    else
        check "akisli tasima testleri (test_transport.exe)" 1
    fi
    if bash tools/audit_imports.sh "$TDIR/test_transport.exe" >/dev/null 2>&1; then
        check "akisli tasima import denetimi (XP)" 0
    else
        check "akisli tasima import denetimi (XP)" 1
    fi
else
    check "akisli tasima derlemesi (test_transport.exe)" 1
fi

echo
echo "== 2c) connect hazirlik karari (test_net_internal.exe) =="
if [ "$tr_bad" -ne 0 ]; then
    check "connect ic test derlemesi (ortak nesneler)" 1
elif "$CXX" -std=c++17 -Os -Wall -Wextra -static -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 \
    -Wl,--subsystem,console:5.0 -DRASAT_BUILD_EPOCH="$(date +%s)" \
    -Ithird_party/bearssl/inc -Ithird_party/cjson -Isrc -Isrc/platform -Isrc/core \
    -o "$TDIR/test_net_internal.exe" tests/net/test_net_internal.cpp \
    src/platform/winenv.cpp src/core/text.cpp src/core/http.cpp \
    "$TDIR/xp_compat.o" "$TDIR/trust_anchors.o" "${bear_objs[@]}" \
    -lws2_32 -ladvapi32 -lshell32; then
    if "$TDIR/test_net_internal.exe"; then
        check "connect ic testleri (test_net_internal.exe)" 0
    else
        check "connect ic testleri (test_net_internal.exe)" 1
    fi
    if bash tools/audit_imports.sh "$TDIR/test_net_internal.exe" >/dev/null 2>&1; then
        check "connect ic test import denetimi (XP)" 0
    else
        check "connect ic test import denetimi (XP)" 1
    fi
else
    check "connect ic test derlemesi" 1
fi

echo
echo "== 3) test kancasi / uretim exe ayrimi =="
if grep -aq "RASAT_FAKE_TIME" build/rasat.exe; then
    check "uretim rasat.exe icinde RASAT_FAKE_TIME yok" 1
else
    check "uretim rasat.exe icinde RASAT_FAKE_TIME yok" 0
fi
if grep -aq "RASAT_TEST_READ_TIMEOUT_MS" build/rasat.exe; then
    check "uretim rasat.exe icinde RASAT_TEST_READ_TIMEOUT_MS yok" 1
else
    check "uretim rasat.exe icinde RASAT_TEST_READ_TIMEOUT_MS yok" 0
fi
if grep -aq "RASAT_FAKE_TIME" build/rasat-test.exe; then
    check "rasat-test.exe test kancasini iceriyor" 0
else
    check "rasat-test.exe test kancasini iceriyor" 1
fi

out=$(cd "$tmp" && RASAT_DEBUG=1 RASAT_FAKE_TIME=2001 RASAT_TEST_READ_TIMEOUT_MS=3000 \
    RASAT_BASE_URL="https://localhost:$PORT/normal/v1" ./rasat-test.exe --test net 2>&1)
printf '%s\n' "$out" | sed 's/^/    /'
hook_bad=0
printf '%s\n' "$out" | grep -qF "sertifika zamani" || hook_bad=1
printf '%s\n' "$out" | grep -qF "gun=" || hook_bad=1
printf '%s\n' "$out" | grep -qF "saniye=" || hook_bad=1
printf '%s\n' "$out" | grep -qF "fake_time=2001" || hook_bad=1
printf '%s\n' "$out" | grep -qF "floor=tetiklendi" || hook_bad=1
check "kancali exe: RASAT_DEBUG=1 sertifika gun/saniye + floor yaziyor" "$hook_bad"

# Y11: canli aga cikmayan, gercekten yerel TLS/HTTP 200 alan uretim istegi.
# Yalniz debug izinin yoklugu DNS hatasinda da olustugu icin tek basina kanit degildir.
out=$(cd "$tmp" && RASAT_DEBUG=1 RASAT_FAKE_TIME=2001 \
    RASAT_BASE_URL="https://localhost:$PORT/normal/v1" ./rasat.exe --test net 2>&1)
prod_rc=$?
printf '%s\n' "$out" | sed 's/^/    /'
prod_bad=0
[ "$prod_rc" -eq 0 ] || prod_bad=1
printf '%s\n' "$out" | grep -qF "HTTP durum kodu: 200" || prod_bad=1
if printf '%s\n' "$out" | grep -qF "sertifika zamani"; then
    prod_bad=1
fi
check "uretim exe: yerel HTTP 200 + RASAT_FAKE_TIME izi yok" "$prod_bad"

echo
echo "SONUC: $pass PASS, $fail FAIL"
[ "$fail" -eq 0 ]
