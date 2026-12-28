#!/usr/bin/env bash
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
EXTRACTION_ROOT="${1:-$HOME/Downloads/DoubleRock_WAD_Extractor/extracted/PROJECT-DOUBLE-ROCK}"
PROBE="$PROJECT_ROOT/runtime/cnt/build/cnt_content_probe"
U8_PROBE="$PROJECT_ROOT/runtime/cnt/build/cnt_u8_probe"

if [[ ! -x "$PROBE" || ! -x "$U8_PROBE" ]]; then
    echo "CNT probe not built: $PROBE" >&2
    echo "Run: make -C '$PROJECT_ROOT/runtime/cnt' all" >&2
    exit 2
fi

run_one() {
    local label="$1" title_id="$2" directory="$3"
    local tmd
    if [[ ! -d "$directory" ]]; then
        echo "=== $label ==="
        echo "MISSING_DIRECTORY: $directory"
        return 1
    fi
    tmd="$(find "$directory" -maxdepth 1 -type f -iname '*.tmd' -print -quit)"
    if [[ -z "$tmd" ]]; then
        echo "=== $label ==="
        echo "MISSING_TMD: $directory"
        return 1
    fi
    echo
    echo "=== $label ==="
    "$PROBE" "$tmd" "$directory" "$title_id"
    "$U8_PROBE" "$tmd" "$directory" "$title_id"
}

root="$EXTRACTION_ROOT"
run_one "MM9 DLC"  "0001000577523945" "$root/Mega Man 9 (USA) (WiiWare) (DLC)"
run_one "MM10 DLC" "0001000577525845" "$root/Mega Man 10 (USA) (WiiWare) (DLC)"
