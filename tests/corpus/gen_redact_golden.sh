#!/bin/bash
# r23 ALTIN dosyasi: uretilmis + mekanik PoC derlemini dort ayri eski
# redact.cpp ikilisiyle kosar ve maskelenen vakalarin BIRLESIMINI yazar.
set -e
cd "$(dirname "$0")/../.." || exit 1
export PATH="/c/projeler/toolchains/mingw32/bin:$PATH"
F="-std=c++17 -Os -static -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 -finput-charset=UTF-8 -fexec-charset=UTF-8 -Ithird_party/cjson -Isrc -Wall -Wextra"
O="build/verify/cJSON.o build/verify/xp_compat.o"
L="-luser32 -ladvapi32 -lshell32"
SHAS="03e6ed7 5cdc6a5 7a2894c 77182a6 5cd27f9 7f31b1e 81bfaaf"

python tests/corpus/gen_redact_corpus.py generate
python tests/corpus/extract_poc_inputs.py
mkdir -p build/mono build/verify
[ -f build/verify/cJSON.o ] || i686-w64-mingw32-gcc -Os -D_WIN32_WINNT=0x0501 -Ithird_party/cjson -c third_party/cjson/cJSON.c -o build/verify/cJSON.o
[ -f build/verify/xp_compat.o ] || i686-w64-mingw32-gcc -Os -D_WIN32_WINNT=0x0501 -Isrc -c src/platform/xp_compat.c -o build/verify/xp_compat.o

for sha in $SHAS; do
  git show "$sha:src/core/redact.cpp" > "build/mono/redact_$sha.cpp"
  i686-w64-mingw32-g++ $F -DRASAT_REDACT_CORPUS_GOLDEN \
    -o "build/mono/redact_corpus_$sha.exe" tests/corpus/redact_corpus.cpp \
    "build/mono/redact_$sha.cpp" $O $L
  "build/mono/redact_corpus_$sha.exe" > "build/mono/out_$sha.txt"
  echo "$sha: maskeli=$(awk '$2==1' "build/mono/out_$sha.txt" | wc -l)/$(wc -l < "build/mono/out_$sha.txt") json_bozuk=$(awk '$3==0' "build/mono/out_$sha.txt" | wc -l)"
done

python tests/corpus/gen_redact_corpus.py golden \
  build/mono/out_03e6ed7.txt build/mono/out_5cdc6a5.txt \
  build/mono/out_7a2894c.txt build/mono/out_77182a6.txt build/mono/out_5cd27f9.txt build/mono/out_7f31b1e.txt build/mono/out_81bfaaf.txt
