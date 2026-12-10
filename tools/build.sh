#!/usr/bin/env bash
# Tek komutla derleme:
#   bash tools/build.sh                     -> build/rasat.exe      (test kancalari KAPALI)
#   RASAT_TEST_HOOKS=1 bash tools/build.sh  -> ayrica build/rasat-test.exe (kancalar ACIK)
# Her iki exe de sonunda zorunlu import denetiminden gecer (fail-closed).
#
# O7: uygulama kaynaklari ACIK listeden derlenir (wildcard yok) ve uygulama
# kaynaklarina -Wall -Wextra verilir; uyari gizleme (-w) yok.
#
# Ortam: RASAT_TOOLCHAIN, CC, CXX, OBJDUMP ile gecersiz kilinabilir.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

TC="${RASAT_TOOLCHAIN:-/c/projeler/toolchains/mingw32/bin}"
if [ -d "$TC" ]; then
    export PATH="$TC:$PATH"
fi

CC="${CC:-i686-w64-mingw32-gcc}"
CXX="${CXX:-i686-w64-mingw32-g++}"
WINDRES="${WINDRES:-windres}"
export OBJDUMP="${OBJDUMP:-objdump}"

BUILD=build
OBJDIR="$BUILD/obj"          # third_party (varyanttan bagimsiz, paylasimli)
APPDIR="$BUILD/obj-app"      # normal uygulama nesneleri
TESTDIR="$BUILD/obj-test"    # kancali (RASAT_ENABLE_TEST_HOOKS) uygulama nesneleri

mkdir -p "$OBJDIR" "$APPDIR"

# Derleme zamani: RASAT_BUILD_EPOCH verilirse o kullanilir (tools/release.sh son
# commit tarihini verir -> ayni kaynak ayni ikili). Verilmezse simdiki zaman.
EPOCH="${RASAT_BUILD_EPOCH:-$(date +%s)}"
DEFS="-D_WIN32_WINNT=0x0501 -DWINVER=0x0501 -DRASAT_BUILD_EPOCH=$EPOCH"
INCS="-Ithird_party/bearssl/inc -Ithird_party/bearssl/src -Ithird_party/cjson -Isrc -Isrc/platform -Isrc/core"
CFLAGS="-Os $DEFS $INCS"
CXXFLAGS="-Os -std=c++17 -finput-charset=UTF-8 -fexec-charset=UTF-8 $DEFS $INCS"
APP_WARN="-Wall -Wextra"
# --no-insert-timestamp: PE basligina gercek zaman yazilmaz (yeniden uretilebilir
# surum paketi). XP/Win2000 icin davranis farki yoktur.
LDFLAGS="-static -s -Wl,--no-insert-timestamp -Wl,--subsystem,console:5.0"
LIBS="-lws2_32 -ladvapi32 -lshell32 -luser32 -lgdi32 -lcomctl32 -lole32"

# O7: v0.0.1 uygulama kaynaklari (acik liste). Yeni modul eklenecekse buraya
# bilerek yazilir; src/core/*.cpp gibi wildcard derleme yoktur.
APP_CXX=(
    src/main.cpp
    src/core/text.cpp
    # v1-i18n: kullaniciya donuk metin dili + OS dili (platform)
    src/core/i18n.cpp
    src/platform/os_lang.cpp
    src/core/http.cpp
    src/core/config.cpp
    src/core/chat.cpp
    src/core/provider.cpp
    src/core/model_list.cpp
    # v0.1: kablo ceviricileri
    src/core/wire_common.cpp
    src/core/reasoning.cpp
    src/core/wire_anthropic.cpp
    src/core/wire_responses.cpp
    src/platform/net_tls.cpp
    src/platform/net_text.cpp
    src/platform/console.cpp
    src/platform/winenv.cpp
    # v0.0.2: agent loop + araclar
    src/core/sse.cpp
    src/core/stream_accum.cpp
    src/core/approval.cpp
    src/core/agent_loop.cpp
    src/tools/registry.cpp
    src/tools/terminal_tool.cpp
    src/tools/file_tools.cpp
    src/platform/proc_win32.cpp
    src/platform/fs_win32.cpp
    src/platform/ctrlc.cpp
    src/platform/chat_transport_https.cpp
    # v0.0.3: ortak uygulama katmani (CLI + GUI)
    src/app/app_common.cpp
    # v0.1: hazir beceri (bundled skills) senkronu
    src/app/skills_bundle.cpp
    # v0.1: oturum arsivi (liste + kaldigi yerden surdurme)
    src/app/session_archive.cpp
    # v0.1: slash komutlari (CLI + GUI ortak)
    src/app/slash.cpp
    # v0.0.3 / v0.1: Win32 GUI
    src/gui/transcript_model.cpp
    src/gui/theme.cpp
    src/gui/transcript_view.cpp
    src/gui/sidebar.cpp
    src/gui/attach_read.cpp
    src/gui/main_window.cpp
    src/gui/ui_bridge.cpp
    # v0.0.4: Hermes uyumluluk + budama + retry + oturum JSONL
    src/core/memory_store.cpp
    src/tools/memory_tool.cpp
    src/core/skills.cpp
    src/tools/skills_tools.cpp
    src/core/session_log.cpp
    src/core/redact.cpp
    src/platform/session_file.cpp
    src/core/prune.cpp
    src/core/retry.cpp
    src/core/yaml_min.cpp
    src/core/prompt_builder.cpp
    src/gui/setup_dialog.cpp
)
APP_C=(
    src/platform/trust_anchors.c
    src/platform/xp_compat.c
)

obj_path() { # $1 = nesne dizini, $2 = onek (c/cxx), $3 = kaynak yolu
    printf '%s/%s_%s.o' "$1" "$2" "$(printf '%s' "$3" | sed 's|[/\\.]|_|g')"
}

# third_party: yalniz kaynak zamani (src basliklari ilgilendirmez).
stale_tp() { # $1 = kaynak, $2 = nesne
    [ -f "$2" ] || return 0
    [ "$1" -nt "$2" ]
}

# uygulama: kaynak ya da src altindaki herhangi bir baslik daha yeniyse yeniden derle.
stale_app() { # $1 = kaynak, $2 = nesne
    [ -f "$2" ] || return 0
    [ "$1" -nt "$2" ] && return 0
    [ -n "$(find src -name '*.h' -newer "$2" -print -quit 2>/dev/null)" ]
}

TP_OBJS=()

c_tp() {
    local src="$1"
    local obj
    obj="$(obj_path "$OBJDIR" c "$src")"
    TP_OBJS+=("$obj")
    if stale_tp "$src" "$obj"; then
        echo "CC  $src"
        "$CC" $CFLAGS -c "$src" -o "$obj"
    fi
}

echo "== BearSSL =="
while IFS= read -r src; do
    c_tp "$src"
done < <(find third_party/bearssl/src -name '*.c' | sort)

echo "== cJSON =="
c_tp third_party/cjson/cJSON.c

# VERSIONINFO: yalniz kaynak (.rsrc); import tablosuna dokunmaz. Yoksa atlanir
# (kaynak dosyasi silinmeden derleme bozulmasin) ama uyari basilir.
RES_OBJ="$OBJDIR/rasat_res.o"
if [ -f src/rasat.rc ]; then
    if [ ! -f "$RES_OBJ" ] || [ src/rasat.rc -nt "$RES_OBJ" ]; then
        echo "WINDRES src/rasat.rc"
        "$WINDRES" -O coff -i src/rasat.rc -o "$RES_OBJ"
    fi
else
    echo "UYARI: src/rasat.rc yok - VERSIONINFO eklenmedi"
fi

# Uygulama varyantini derler, linkler ve import denetiminden gecirir.
# $1 = cikti exe, $2 = uygulama nesne dizini, $3 = ek tanimlar (-D...)
build_app() {
    local exe="$1" appdir="$2" extra="$3"
    local src obj
    local -a app_objs=()
    mkdir -p "$appdir"
    # VERSIONINFO nesnesi iki varyantta da aynidir (paylasimli, OBJDIR'de).
    [ -f "$RES_OBJ" ] && app_objs+=("$RES_OBJ")
    for src in "${APP_C[@]}"; do
        obj="$(obj_path "$appdir" c "$src")"
        app_objs+=("$obj")
        if stale_app "$src" "$obj"; then
            echo "CC  $src"
            "$CC" $CFLAGS $extra $APP_WARN -c "$src" -o "$obj"
        fi
    done
    for src in "${APP_CXX[@]}"; do
        obj="$(obj_path "$appdir" cxx "$src")"
        app_objs+=("$obj")
        if stale_app "$src" "$obj"; then
            echo "CXX $src"
            "$CXX" $CXXFLAGS $extra $APP_WARN -c "$src" -o "$obj"
        fi
    done
    echo "== link: $exe =="
    "$CXX" $LDFLAGS -o "$exe" "${TP_OBJS[@]}" "${app_objs[@]}" $LIBS
    echo "== import denetimi: $exe =="
    bash tools/audit_imports.sh "$exe"
}

echo "== uygulama (kancasiz) =="
build_app "$BUILD/rasat.exe" "$APPDIR" ""

if [ "${RASAT_TEST_HOOKS:-0}" = "1" ]; then
    echo "== uygulama (test kancalari: RASAT_ENABLE_TEST_HOOKS) =="
    build_app "$BUILD/rasat-test.exe" "$TESTDIR" "-DRASAT_ENABLE_TEST_HOOKS"
fi
