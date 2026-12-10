#!/usr/bin/env bash
# Surum dizesi + VERSIONINFO testi (v0.1). Cikti: son satir "N/N PASS".
#
# Denetlenenler
#   1. Surum TEK yerde: "0.1.0-beta" dizgesi yalniz src/app/app_common.cpp icinde.
#   2. app_user_agent surumden turer (ayri elle yazilmis surum yok).
#   3. src/rasat.rc FileVersion/ProductVersion 0.1.0.0 = surumun 4 parcali karsiligi.
#   4. build/rasat.exe --version ciktisi: "rasat 0.1.0-beta (derleme: YYYY-AA-GG)".
#   5. Exe'de VERSIONINFO kaynagi var (UTF-16LE ProductName/FileVersion/MIT).
#
# Exe yoksa ya da kaynaklardan eskiyse bir kez derlenir (tools/build.sh).
# Ag cagrisi yok; yalniz worktree build/ altina yazar.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

TC="${RASAT_TOOLCHAIN:-/c/projeler/toolchains/mingw32/bin}"
if [ -d "$TC" ]; then
    export PATH="$TC:$PATH"
fi

pass=0
fail=0
ok() { pass=$((pass + 1)); }
no() { fail=$((fail + 1)); echo "FAIL: $1"; }

VERSION_EXPECTED="0.1.0-beta"
VERSION="$(sed -n 's/.*kAppVersion\[\] = "\(.*\)";.*/\1/p' src/app/app_common.cpp | head -1)"
if [ "$VERSION" != "$VERSION_EXPECTED" ]; then
    no "kaynak surum dizgesi '$VERSION' (beklenen '$VERSION_EXPECTED')"
fi
if printf '%s' "$VERSION" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?$'; then ok; else
    no "surum dizgesi bicimi gecersiz: '$VERSION'"
fi

# --- 1. tek yer ---------------------------------------------------------------
if [ "$(grep -c "\"$VERSION\"" src/app/app_common.cpp)" = "1" ]; then ok; else
    no "surum dizgesi src/app/app_common.cpp icinde tam bir kez gecmiyor"
fi
others="$(grep -rl "\"$VERSION\"" src --include=*.cpp --include=*.h --include=*.c | grep -v '^src/app/app_common.cpp$' || true)"
if [ -z "$others" ]; then ok; else no "surum dizgesi baska dosyada da tanimli: $others"; fi
if grep -q 'return std::string("rasat/") + kAppVersion;' src/app/app_common.cpp; then ok; else
    no "app_user_agent surumden turemiyor (ayri elle yazilmis olabilir)"
fi

# --- 2. rc tutarliligi --------------------------------------------------------
major="$(printf '%s' "$VERSION" | cut -d. -f1)"
minor="$(printf '%s' "$VERSION" | cut -d. -f2)"
patch="$(printf '%s' "$VERSION" | cut -d. -f3 | sed 's/[^0-9].*$//')"
quad="$major,$minor,$patch,0"
dotted="$major.$minor.$patch.0"
[ -f src/rasat.rc ] && ok || no "src/rasat.rc yok"
grep -q "FILEVERSION[[:space:]]*$quad" src/rasat.rc && ok || no "rasat.rc FILEVERSION $quad degil"
grep -q "PRODUCTVERSION[[:space:]]*$quad" src/rasat.rc && ok || no "rasat.rc PRODUCTVERSION $quad degil"
grep -q "VALUE \"FileVersion\",[[:space:]]*\"$dotted\"" src/rasat.rc && ok || no "rasat.rc FileVersion $dotted degil"
grep -q 'VALUE "ProductName",[[:space:]]*"Rasat Agent"' src/rasat.rc && ok || no "rasat.rc ProductName 'Rasat Agent' degil"
grep -q 'VALUE "LegalCopyright",[[:space:]]*"MIT"' src/rasat.rc && ok || no "rasat.rc LegalCopyright MIT degil"

# --- 3. exe: guncel mi, gerekirse derle ---------------------------------------
EXE=build/rasat.exe
stale=0
if [ ! -f "$EXE" ]; then
    stale=1
elif [ -n "$(find src -name '*.h' -newer "$EXE" -print -quit 2>/dev/null)" ]; then
    stale=1
elif [ -n "$(find src -name '*.cpp' -o -name '*.c' -o -name '*.rc' | while read -r f; do [ "$f" -nt "$EXE" ] && echo "$f" && break; done)" ]; then
    stale=1
fi
if [ "$stale" = "1" ]; then
    echo "bilgi: $EXE yok/eski - tools/build.sh calisiyor"
    if bash tools/build.sh > build/verify/t_version.build.log 2>&1; then
        ok
    else
        no "tools/build.sh basarisiz (build/verify/t_version.build.log)"
    fi
fi

if [ -f "$EXE" ]; then
    ver_line="$("$EXE" --version 2>&1)"
    if printf '%s\n' "$ver_line" | grep -Eq "^rasat ${VERSION//./\\.} \(derleme: [0-9]{4}-[0-9]{2}-[0-9]{2}\)$"; then
        ok
    else
        no "exe --version bicimi beklenenden farkli: '$ver_line'"
    fi
    # Derleme tarihi gercek bir tarih olmali (1970 = EPOCH tanimsiz demektir).
    if printf '%s\n' "$ver_line" | grep -Eq '\(derleme: (19[7-9][0-9]|20[0-9]{2})-(0[1-9]|1[0-2])-(0[1-9]|[12][0-9]|3[01])\)$'; then
        ok
    else
        no "exe --version derleme tarihi gecerli degil: '$ver_line'"
    fi

    # --- 4. VERSIONINFO kaynagi gercekten gomulu mu (UTF-16LE) ----------------
    if command -v python >/dev/null 2>&1; then
        if python - "$EXE" "$dotted" <<'PY'
import sys
exe, version = sys.argv[1], sys.argv[2]
data = open(exe, "rb").read()
def u16(s):
    return s.encode("utf-16-le")
need = [u16("ProductName"), u16("Rasat Agent"), u16(version), u16("MIT"),
        u16("OriginalFilename"), u16("rasat.exe")]
missing = [n for n in need if n not in data]
if missing:
    print("eksik VERSIONINFO dizgeleri: %r" % (missing,))
    sys.exit(1)
sys.exit(0)
PY
        then ok; else no "exe icinde VERSIONINFO dizgeleri yok (windres adimi calismamis olabilir)"; fi
    else
        echo "bilgi: python yok - VERSIONINFO icerik denetimi atlandi"
    fi
else
    no "$EXE uretilmedi"
fi

total=$((pass + fail))
echo "$pass/$total PASS"
[ "$fail" -eq 0 ]
