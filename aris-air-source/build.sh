#!/bin/bash
# Builds public/aris-air.wasm: the C of ARIS and radio/src, unchanged. Needs Zig (pip install ziglang, or ZIG=/path/to/zig).
# The result is GPL-2.0-or-later, like its sources. Nothing is written in ARIS_HOME: it belongs to another team.
set -e
cd "$(dirname "$0")"
ARIS_HOME=${ARIS_HOME:-$HOME/aris/lib-protoarisr-c}; ZIG=${ZIG:-python3 -m ziglang}
SRC=(); for f in arisr_frame arisr_node arisr_region arisr_sec lib_arisr lib_arisr_aes lib_arisr_crypt; do SRC+=("$ARIS_HOME/source/$f.c"); done
# The table sizes of radio/Makefile
$ZIG cc -target wasm32-wasi -mexec-model=reactor -std=gnu11 -Oz -flto -s -Wall -Wextra \
  -DARISR_MAX_PEERS=128 -DARISR_TX_SLOTS=4 -DARISR_RX_SLOTS=6 -DARISR_AIRQ=12 \
  -I "$ARIS_HOME/include" -I ../../../radio/src line.c chunks.c "${SRC[@]}" -o ../public/aris-air.wasm
cp ../../../radio/LICENSE ../public/aris-air.LICENSE.txt
git -C "$ARIS_HOME" rev-parse HEAD > ARIS-COMMIT
grep -q "$(cat ARIS-COMMIT)" ../PUBLIC.md || echo "PUBLIC.md has another commit of ARIS: write $(cat ARIS-COMMIT)"
ls -l ../public/aris-air.wasm
