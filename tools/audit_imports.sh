#!/usr/bin/env bash
# Fail-closed PE import denetimi: her import edilen sembol, gerçek XP SP3 (POSReady
# güncellemeli) ve Windows 2000 SP4 sistem DLL'lerinin export tablosunda bulunmalı.
# Export listeleri: tools/os_exports/{xp,w2k}/<dll>.txt (VM disklerinden çıkarıldı).
# Kullanım: bash tools/audit_imports.sh build/rasat.exe [--w2k-warn]
#   --w2k-warn : Win2000'de eksik sembol FAIL yerine uyarı olur (XP yine zorunlu).
set -u
exe="${1:?exe yolu ver}"
w2k_mode="fail"; [ "${2:-}" = "--w2k-warn" ] && w2k_mode="warn"
here="$(cd "$(dirname "$0")" && pwd)"
OBJDUMP="${OBJDUMP:-objdump}"

out="$("$OBJDUMP" -p "$exe" 2>&1)" || { echo "FAIL: objdump çalışmadı: $out"; exit 1; }
[ -n "$out" ] || { echo "FAIL: objdump çıktısı boş"; exit 1; }

fail=0
grep -q 'file format pei-i386' <<<"$out" || { echo "FAIL: pei-i386 (32-bit) değil"; fail=1; }

maj=$(awk '/MajorSubsystemVersion/{print $2}' <<<"$out")
min=$(awk '/MinorSubsystemVersion/{print $2}' <<<"$out")
if [ -z "$maj" ] || [ -z "$min" ]; then echo "FAIL: subsystem sürümü okunamadı"; fail=1
elif [ "$maj" -gt 5 ] || { [ "$maj" -eq 5 ] && [ "$min" -gt 1 ]; }; then
  echo "FAIL: subsystem $maj.$min > 5.1"; fail=1
else echo "OK: subsystem $maj.$min"; fi

# "dll sembol" çiftleri; ordinal importlar "dll #ord" olarak gelir
pairs=$(awk '
  /^The Import Tables/ { inimp=1; next }
  /^The Export Tables/ || /^PE File Base Relocations/ || /^The Function Table/ { inimp=0; dll=""; next }
  !inimp { next }
  /^[ 	]*DLL Name:/ { dll=tolower($3); next }
  /^[ 	]*vma:/ { next }
  # Import descriptor satırı (vma hint time fwd name thunk; 6 hex alan): DLL bağlamı biter.
  NF >= 6 && $1 ~ /^[0-9a-fA-F]+$/ && $2 ~ /^[0-9a-fA-F]+$/ && $6 ~ /^[0-9a-fA-F]+$/ { dll=""; next }
  dll == "" || NF < 2 { next }
  $2 == "<none>" && NF >= 4 { print dll, $4; next }
  $2 ~ /^[0-9]+$/ && $2 !~ /^0+$/ { print dll, "#" $2; next }
' <<<"$out" | sort -u)
[ -n "$pairs" ] || { echo "FAIL: import listesi okunamadı (çıktı biçimi değişmiş olabilir)"; fail=1; }
echo "DLL'ler: $(awk '{print $1}' <<<"$pairs" | sort -u | tr '\n' ' ')"
echo "Import sayısı: $(wc -l <<<"$pairs")"

w2k_miss=0
while read -r dll sym; do
  [ -z "$dll" ] && continue
  base="${dll%.dll}"
  for os in xp w2k; do
    lst="$here/os_exports/$os/$base.txt"
    if [ ! -f "$lst" ]; then
      if [ "$os" = xp ] || [ "$w2k_mode" = fail ]; then echo "FAIL: $os için $dll export listesi yok (izinsiz DLL)"; fail=1
      else echo "WARN: w2k için $dll export listesi yok"; fi
      continue
    fi
    case "$sym" in \#*) continue ;; esac   # ordinal: liste isim bazlı, atla (uyarı)
    if ! grep -qx -- "$sym" "$lst"; then
      if [ "$os" = xp ]; then echo "FAIL: XP'de yok: $dll!$sym"; fail=1
      elif [ "$w2k_mode" = fail ]; then echo "FAIL: Win2000'de yok: $dll!$sym"; fail=1
      else echo "WARN: Win2000'de yok: $dll!$sym"; w2k_miss=1; fi
    fi
  done
done <<<"$pairs"
grep -q ' #' <<<"$pairs" && echo "WARN: ordinal import var, isimle doğrulanamadı: $(grep ' #' <<<"$pairs" | tr '\n' ' ')"

if [ "$fail" -eq 0 ]; then echo "PASS: import denetimi (XP zorunlu, Win2000: $w2k_mode)"; exit 0
else echo "FAIL: import denetimi"; exit 1; fi
