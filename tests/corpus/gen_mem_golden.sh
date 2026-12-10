#!/bin/bash
# r23 ALTIN DOSYA ureteci.
#
# Ayni derlemleri (tests/corpus/mem_corpus.txt + mem_poc_cases.txt) eski
# surumlerin memory_store.cpp kopyalariyla ayri ayri derlenen kucuk bir
# surucuyle kosar, sonuclari birlestirir:
#   ALTIN = BIRLESIM: herhangi bir surumun "read_secrets" verdigi her vaka
#   tests/corpus/mem_golden.txt icinde "maskeli olmali" olarak isaretlenir.
#
# r23: 4 surum (03e6ed7, 5cdc6a5, 7a2894c, 77182a6) ve PoC girdileri dahil.
#
# Kullanim: bash tests/corpus/gen_mem_golden.sh
# Cikti   : tests/corpus/mem_golden.txt, build/mono/out_<sha>_<derlem>.txt
cd "$(dirname "$0")/../.." || exit 1
export PATH="/c/projeler/toolchains/mingw32/bin:$PATH"
F="-std=c++17 -Os -static -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 -finput-charset=UTF-8 -fexec-charset=UTF-8 -Ithird_party/cjson -Isrc -Wall -Wextra"
O="build/verify/cJSON.o build/verify/xp_compat.o"
L="-luser32 -ladvapi32 -lshell32"
SHAS="03e6ed7 5cdc6a5 7a2894c 77182a6 5cd27f9 7f31b1e 81bfaaf"
CORPORA="mem_corpus mem_poc_cases"

mkdir -p build/mono build/verify
[ -f build/verify/cJSON.o ] || i686-w64-mingw32-gcc -Os -D_WIN32_WINNT=0x0501 -Ithird_party/cjson -c third_party/cjson/cJSON.c -o build/verify/cJSON.o || exit 1
[ -f build/verify/xp_compat.o ] || i686-w64-mingw32-gcc -Os -D_WIN32_WINNT=0x0501 -Isrc -c src/platform/xp_compat.c -o build/verify/xp_compat.o || exit 1

for sha in $SHAS; do
  git show "$sha:src/core/memory_store.cpp" > "build/mono/memory_store_$sha.cpp" || exit 1
  i686-w64-mingw32-g++ $F -o "build/mono/mem_scan_$sha.exe" tests/corpus/mem_scan_driver.cpp \
    "build/mono/memory_store_$sha.cpp" src/core/text.cpp src/platform/winenv.cpp $O $L || exit 1
  for corpus in $CORPORA; do
    "build/mono/mem_scan_$sha.exe" "tests/corpus/$corpus.txt" > "build/mono/out_${sha}_$corpus.txt" || exit 1
    echo "$sha/$corpus: maskeli=$(awk -F'\t' '$2==1' "build/mono/out_${sha}_$corpus.txt" | wc -l)/$(wc -l < "build/mono/out_${sha}_$corpus.txt")"
  done
done

{
  echo "# r26 mem ALTIN: 7 surumun BIRLESIMI ($SHAS), r16-r26 PoC dahil"
  echo "# BIRLESIM: herhangi bir surumun read_secrets verdigi vaka = maskeli olmali"
  echo "# Derlemler: mem_corpus.txt + mem_poc_cases.txt"
  echo "# Uretici: tests/corpus/gen_mem_golden.sh (yeniden uretilebilir)"
  for sha in $SHAS; do
    for corpus in $CORPORA; do
      awk -F'\t' '$2==1{print $1}' "build/mono/out_${sha}_$corpus.txt"
    done
  done | LC_ALL=C sort -u
} > tests/corpus/mem_golden.txt

echo "altin vaka=$(grep -vc '^#' tests/corpus/mem_golden.txt)"
for sha in $SHAS; do
  for corpus in $CORPORA; do
    awk -F'\t' '$2==1{print $1}' "build/mono/out_${sha}_$corpus.txt"
  done | LC_ALL=C sort -u > "build/mono/masked_$sha.txt"
done
cat build/mono/masked_*.txt | LC_ALL=C sort -u > build/mono/masked_all.txt
for sha in $SHAS; do
  others=""
  for o in $SHAS; do [ "$o" = "$sha" ] || others="$others build/mono/masked_$o.txt"; done
  cat $others | LC_ALL=C sort -u > build/mono/masked_others_$sha.txt
  only=$(comm -23 "build/mono/masked_$sha.txt" "build/mono/masked_others_$sha.txt" | wc -l)
  echo "$sha: maskeli=$(wc -l < "build/mono/masked_$sha.txt") yalniz-bu-surum=$only"
done
