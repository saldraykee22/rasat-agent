#!/usr/bin/env bash
# v0.1 surum paketi (tek komut):
#   bash tools/release.sh
#
# Adimlar
#   1. TEMIZ derleme: build/obj-app ve build/rasat.exe silinir; RASAT_TEST_HOOKS
#      kapali (build.sh'nin uretim yolu -> build/rasat.exe).
#   2. Import denetimi (tools/audit_imports.sh, fail-closed) + import sayisi kontrolu.
#   3. strip (ikili zaten strip'liyse atlanir).
#   4. dist/rasat-v<surum>-win32/ : rasat.exe + skills\ + README.md + LICENSE + NOTICE.md
#      (eksik belge UYARI uretir, paketi durdurmaz; skills\ yoksa HATA).
#      Kopyadan once skills agaci reparse/hassas ad icin taranir (R27-U3).
#   5. dist/rasat-v<surum>-win32.zip (zip yoksa Python zipfile).
#   6. dist/SHA256SUMS.txt (exe + zip).
#
# Yeniden uretilebilirlik: RASAT_BUILD_EPOCH = son commit tarihi (git log -1
# --format=%ct). build.sh'de ayni EPOCH + -Wl,--no-insert-timestamp kullanildigi
# icin ayni kaynakta iki calistirma AYNI rasat.exe SHA256'sini verir.
# RASAT_BUILD_EPOCH TLS saat yedegi (sertifika tabani) olarak da kullanilir; son
# commit tarihi taban olarak anlamli kalir (taban yalniz geri kalan saati duzeltir).
#
# Ortam: RASAT_TOOLCHAIN, STRIP, ZIP, PYTHON, RASAT_BUILD_EPOCH,
#        RASAT_EXPECTED_IMPORTS ile gecersiz kilinabilir.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

TC="${RASAT_TOOLCHAIN:-/c/projeler/toolchains/mingw32/bin}"
if [ -d "$TC" ]; then
    export PATH="$TC:$PATH"
fi
STRIP="${STRIP:-i686-w64-mingw32-strip}"
if ! command -v "$STRIP" >/dev/null 2>&1; then
    STRIP="strip" # toolchain klasorunde adsiz strip
fi
export OBJDUMP="${OBJDUMP:-objdump}"
PYTHON="${PYTHON:-python}"

# --- 1. temiz, kancasiz derleme --------------------------------------------------
unset RASAT_TEST_HOOKS || true
EPOCH="${RASAT_BUILD_EPOCH:-$(git log -1 --format=%ct 2>/dev/null || date +%s)}"
export RASAT_BUILD_EPOCH="$EPOCH"

echo "== [1/6] temiz derleme (RASAT_BUILD_EPOCH=$EPOCH) =="
rm -rf build/obj-app build/rasat.exe
bash tools/build.sh

[ -f build/rasat.exe ] || { echo "HATA: build/rasat.exe uretilmedi"; exit 1; }

# --- 2. import denetimi ----------------------------------------------------------
echo "== [2/6] import denetimi =="
audit_out="$(bash tools/audit_imports.sh build/rasat.exe)"
printf '%s\n' "$audit_out"
grep -q '^PASS' <<<"$audit_out" || { echo "HATA: import denetimi PASS degil"; exit 1; }
imports="$(awk '/Import say/ {print $NF}' <<<"$audit_out" | tail -1)"
expected="${RASAT_EXPECTED_IMPORTS:-305}"
if [ "$imports" != "$expected" ]; then
    echo "HATA: import sayisi $imports, beklenen $expected."
    echo "      (Kaynak eklemek import eklemez. Bilincli degisiklikse"
    echo "       RASAT_EXPECTED_IMPORTS=$imports ile calistirin ve nedenini yazin.)"
    exit 1
fi
echo "import sayisi: $imports (beklenen $expected) - degismedi"

# --- 3. strip --------------------------------------------------------------------
echo "== [3/6] strip =="
if "$OBJDUMP" -h build/rasat.exe | grep -q '\.symtab'; then
    "$STRIP" build/rasat.exe
    echo "strip uygulandi"
else
    echo "atlandi: ikili zaten strip'li (.symtab yok)"
fi

# --- surum (exe'nin kendi ciktisindan) -------------------------------------------
ver_line="$(./build/rasat.exe --version)"
echo "surum ciktisi: $ver_line"
VER="$(printf '%s\n' "$ver_line" | awk '{print $2}')"
[ -n "$VER" ] || { echo "HATA: surum dizesi okunamadi"; exit 1; }
PKG="rasat-v$VER-win32"
DIST="dist/$PKG"
ZIP="dist/$PKG.zip"

# --- 3.5. skills agaci denetimi (R27-U3) ------------------------------------------
# Kopyadan ONCE: skills/ agacinda reparse noktasi/junction ve hassas ad
# (.env*, *.pem, *.key, id_rsa*, credentials*, secrets*; buyuk/kucuk harf
# duyarsiz) taranir; bulunursa paket uretilmez. Temiz agacta cikti degismez.
echo "== skills denetimi (reparse + hassas ad) =="
"$PYTHON" - "$ROOT/skills" <<'PY'
import os, sys
root = sys.argv[1]
FILE_ATTRIBUTE_REPARSE_POINT = 0x400

def is_reparse(path):
    if os.path.islink(path):
        return True
    try:
        return bool(os.lstat(path).st_file_attributes & FILE_ATTRIBUTE_REPARSE_POINT)
    except AttributeError:
        return False

def is_sensitive(name):
    low = name.lower()
    return (low.startswith(".env") or low.endswith(".pem") or low.endswith(".key")
            or low.startswith("id_rsa") or low.startswith("credentials")
            or low.startswith("secrets"))

bad = []
for dirpath, dirnames, filenames in os.walk(root):
    for name in dirnames + filenames:
        path = os.path.join(dirpath, name)
        rel = os.path.relpath(path, root)
        if is_reparse(path):
            bad.append("reparse/junction: " + rel)
        elif is_sensitive(name):
            bad.append("hassas ad: " + rel)
if bad:
    for line in sorted(bad):
        print("HATA: skills denetimi: " + line)
    sys.exit(1)
print("skills denetimi temiz")
PY
# Ek guvence: MSYS find ile symlink birakilan baglantilar (junctionlari Python yakalar).
link_hits="$(find "$ROOT/skills" -type l -print 2>/dev/null || true)"
if [ -n "$link_hits" ]; then
    echo "HATA: skills agacinda symlink bulundu:"
    printf '%s\n' "$link_hits"
    exit 1
fi

# --- 4. paket dizini -------------------------------------------------------------
echo "== [4/6] paket: $DIST =="
rm -rf "$DIST" "$ZIP" dist/SHA256SUMS.txt
mkdir -p "$DIST"
cp build/rasat.exe "$DIST/rasat.exe"
for f in README.md LICENSE NOTICE.md; do
    if [ -f "$ROOT/$f" ]; then
        cp "$ROOT/$f" "$DIST/$f"
    else
        echo "UYARI: $f bulunamadi - pakete eklenmedi (baska isci ekliyor olabilir)"
    fi
done
# Hazir beceriler: exe'nin yaninda skills\ (bkz. src/app/skills_bundle.h).
# Kaynak agac degistirilmeden tasinir; icerik listesi ve hash'ler skills/BUNDLED.md'de.
if [ -f "$ROOT/skills/BUNDLED.md" ]; then
    mkdir -p "$DIST/skills"
    cp -R "$ROOT/skills/." "$DIST/skills/"
    sk_files="$(find "$DIST/skills" -type f | wc -l)"
    sk_dirs="$(find "$DIST/skills" -name SKILL.md -type f | wc -l)"
    echo "hazir beceriler: $sk_dirs beceri, $sk_files dosya -> $DIST/skills"
    [ "$sk_dirs" -ge 1 ] || { echo "HATA: skills/ bos - hazir beceri paketlenemedi"; exit 1; }
else
    echo "HATA: skills/BUNDLED.md yok - hazir beceri klasoru paketlenemedi"
    exit 1
fi

# Zip tekrarlanabilirligi: tum zaman damgalari sabitlenir (1980-01-01, zip epoch).
# Boylece ayni girdiden ayni zip, dolayisiyla ayni SHA256 cikar (zip araci yolu da
# Python zipfile yolu da sabit tarih yazar). rasat.exe zaten --no-insert-timestamp.
find "$DIST" -exec touch -t 198001010000.00 {} +

# --- 5. zip ----------------------------------------------------------------------
echo "== [5/6] zip: $ZIP =="
if command -v "${ZIP_BIN:-zip}" >/dev/null 2>&1; then
    ( cd dist && "${ZIP_BIN:-zip}" -qr -X "$PKG.zip" "$PKG" )
    echo "zip araciyla olusturuldu"
elif command -v "$PYTHON" >/dev/null 2>&1; then
    # Sabit zaman damgasi (1980-01-01): zip de tekrar tekrar ayni cikar.
    "$PYTHON" - "$DIST" "$ZIP" <<'PY'
import os, sys, zipfile
src, out = sys.argv[1], sys.argv[2]
base = os.path.dirname(src)
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for root, dirs, files in os.walk(src):
        dirs.sort()
        for name in sorted(files):
            path = os.path.join(root, name)
            arc = os.path.relpath(path, base).replace(os.sep, "/")
            info = zipfile.ZipInfo(arc, date_time=(1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            with open(path, "rb") as f:
                z.writestr(info, f.read())
PY
    echo "Python zipfile ile olusturuldu (zip araci yok)"
else
    echo "HATA: zip araci ve python yok - zip olusturulamadi"
    exit 1
fi

# --- 6. SHA256SUMS ---------------------------------------------------------------
echo "== [6/6] SHA256SUMS =="
(
    cd dist
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$PKG/rasat.exe" "$PKG.zip" > SHA256SUMS.txt
    else
        "$PYTHON" - "$PKG" <<'PY'
import hashlib, sys
pkg = sys.argv[1]
lines = []
for rel in (pkg + "/rasat.exe", pkg + ".zip"):
    h = hashlib.sha256()
    with open(rel, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    lines.append("%s  %s\n" % (h.hexdigest(), rel))
with open("SHA256SUMS.txt", "w", newline="\n") as f:
    f.writelines(lines)
PY
    fi
)

echo
echo "== ozet =="
echo "surum      : $VER ($ver_line)"
echo "paket      : $DIST"
echo "zip        : $ZIP"
sed 's/^/  /' dist/SHA256SUMS.txt
echo
echo "Yeniden uretilebilirlik denetimi: bu komutu ikinci kez calistirip"
echo "dist/SHA256SUMS.txt icindeki rasat.exe satirinin ayni kaldigini gorun."
