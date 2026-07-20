#!/usr/bin/env bash
# Build the shared Caissa engine as NovaChess's low-RAM + extension-bank image.
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$HERE/src"
NOVA="$HERE/apps/nova"
LLVM_MOS_ROOT="${LLVM_MOS:-$HOME/Git/llvm-mos/build}"
CC="$LLVM_MOS_ROOT/bin/mos-clang"
MOS_COMMON="$LLVM_MOS_ROOT/mos-platform/common"
OUT="${1:-$HERE/build/CHESSENG.BIN}"
MODE="${2:-full}"

mkdir -p "$(dirname "$OUT")"

DEFS="-DCREF_PROFILE_NOVA -DCREF_NOVA_BANKED_CODE=1"
SEARCH="$SRC/search_fullwidth.c"
if [[ "$MODE" == "rules" ]]; then
    DEFS="$DEFS -DCREF_NOVA_RULES_ONLY=1"
    SEARCH=""
elif [[ "$MODE" != "full" ]]; then
    echo "usage: $0 [output] [full|rules]" >&2
    exit 2
fi

# These generator overrides are bit-exact with their C bodies under Nova's ZP
# map and recover the ROM needed by full search. The remaining C64 overrides
# stay gated to their proven target until separately profiled on Nova; the
# portable make/unmake/attacked path is covered by Nova's runtime smoke.
ASM="-DCREF_ASM_GEN_PSEUDO  $SRC/gen_pseudo_6502.s \
     -DCREF_ASM_GEN_LEGAL   $SRC/gen_legal_6502.s"

# Generic mos-clang adds `-Tlink.ld`; the explicit SDK include/library paths give
# it libc while -L Nova resolves that linker-script name to our memory layout.
# shellcheck disable=SC2086
"$CC" -Os -flto -nostartfiles -Wa,-defsym,CREF_PROFILE_NOVA=1 -isystem "$MOS_COMMON/include" \
    -I "$MOS_COMMON/asminc" -L "$NOVA" -L "$MOS_COMMON/lib" \
    -I "$SRC" -I "$NOVA" \
    $DEFS $ASM \
    "$SRC/board.c" "$SRC/movegen.c" "$SRC/eval.c" $SEARCH \
    "$NOVA/caissa_nova.c" "$NOVA/nova_abi_6502.s" "$NOVA/nova_bank1_6502.s" \
    -o "$OUT" -Wl,-Map="${OUT%.*}.map"

if [[ "$MODE" == "rules" ]]; then
    low_end=0
    while read -r section_start_hex section_size_hex; do
        section_end=$((16#$section_start_hex + 16#$section_size_hex))
        if (( section_end > low_end )); then
            low_end=$section_end
        fi
    done < <(awk '$5 == ".nova_low2" || $5 == ".nova_abi" || \
                      $5 == ".text" || $5 == ".rodata" { print $1, $3 }' \
               "${OUT%.*}.map")
    if (( low_end == 0 )); then
        echo "error: Nova map is missing low engine sections" >&2
        exit 1
    fi
    printf -v low_end_hex '%04x' "$low_end"
    if (( low_end > 0x6000 )); then
        echo "error: rules engine ends at \$$low_end_hex and overlaps the \$6000 network overlay" >&2
        exit 1
    fi
fi

size=$(wc -c < "$OUT")
if [[ "$size" -ne 43410 ]]; then
    echo "error: Nova image is $size bytes, expected 43410" >&2
    exit 1
fi

# NovaChess uses the low image as a normal PRG and asks the resident low-bank
# loader to XPAGE the raw extension file. Keep the combined image as the layout
# audit artifact and publish both transport slices beside it.
dd if="$OUT" of="${OUT%.*}.LOW" bs=1 count=27026 status=none
dd if="$OUT" of="${OUT%.*}.BANK" bs=1 skip=27026 count=16384 status=none
echo "built $OUT ($MODE, 27024-byte low payload + 16 KiB bank 1; .LOW/.BANK slices)"
