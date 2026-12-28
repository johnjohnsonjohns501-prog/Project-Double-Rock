#!/usr/bin/env bash
# Mega Man 10's translated code with the entries that co-op hooks (mega_coop.hpp).
# Goes to build/mm10-v19-aot; the regular build/mm10-aot is not touched.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
dol="${1:-romfs/games/mm10/game.dol}"; out="${2:-build/mm10-v19-aot}"; mkdir -p "$out"
args=(--seed-data-section 0x802d0020 --seed-data-section 0x802d0080
      --seed-data-section 0x80678c40 --seed-data-section 0x8067d7a0
      --max-functions 65536 --max-instructions 1200000 --linked --no-link 0x80040394
      --no-link 0x8003E830 --no-link 0x80064CC0 --no-link 0x8004C440 --no-link 0x8002B4E4 --no-link 0x80021B50 --no-link 0x800043D4 --no-link 0x800044B0 --no-link 0x80004524 --first-blocks scripts/layout/mm10.txt
      --no-link 0x80064564 --seed-entry 0x80064568 --no-link 0x800941D8 --no-link 0x8009444C
      --no-link 0x80079218 --seed-entry 0x8007921C)
# Listing the functions takes half a minute; kept until the game file or the script changes.
list="$out/entries.txt"
if [[ ! -s "$list" || "$dol" -nt "$list" || scripts/find_function_entries.py -nt "$list" ]]; then
    python3 scripts/find_function_entries.py "$dol" > "$list.new" && mv "$list.new" "$list"
fi
while IFS= read -r e; do args+=(--seed-entry "$e"); done < "$list"
while IFS= read -r e; do [[ "$e" == 0x* ]] && args+=(--no-link "$e"); done < scripts/no_link_mm10.txt
"${PPC_RECOMPILE:-compiler/ppc/build/ppc_recompile}" "$dol" "$out" "${args[@]}" > "$out/log.txt"
grep -q 'Status: NO DISCOVERED BLOCK FAILURES' "$out/recomp_report.txt"
[[ -n "${DR_NO_VERIFY:-}" ]] || python3 scripts/find_function_entries.py "$dol" --verify "$out/aot_blocks.hpp"
