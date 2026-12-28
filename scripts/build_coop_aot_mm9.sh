#!/usr/bin/env bash
# Mega Man 9's translated code with the entries that co-op hooks (mega_coop.cpp).
# Goes to build/mm9-v19-aot; the regular build/mm9-aot is not touched. The entries
# are those of rebuild_aot_images.sh.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
dol="${1:-romfs/games/mm9/game.dol}"; out="${2:-build/mm9-v19-aot}"; mkdir -p "$out"
args=(--seed-data-section 0x80253620 --seed-data-section 0x80253680
      --seed-data-section 0x804ec660 --seed-data-section 0x804ef4a0
      --max-functions 65536 --max-instructions 1200000 --linked
      --no-link 0x8008134C --no-link 0x8007DD30 --no-link 0x800ABA48 --no-link 0x8008C07C --no-link 0x800316C8 --no-link 0x800E6FC8 --no-link 0x800062DC --no-link 0x800063B8 --no-link 0x8000642C --first-blocks scripts/layout/mm9.txt
      --no-link 0x800AA050 --seed-entry 0x800AA054 --no-link 0x800E9810 --no-link 0x800E9A84
      --no-link 0x800B9F74 --seed-entry 0x800B9F78)
for e in 0x800F59C4 0x800F5A44 0x800F5AC4 0x800F5BA4 0x800F5C84 0x800F5D30 0x800F5E10 \
         0x800F5EBC 0x8000D854 0x8000D858 0x8000E148 0x8000DDA4 0x8010B8F0; do
    args+=(--seed-entry "$e")
done
while IFS= read -r e; do args+=(--seed-entry "$e"); done \
    < <(sed -nE 's/^(0x[0-9A-Fa-f]+) .*/\1/p' ports/mm9/function_map.txt)
list="$out/entries.txt"
if [[ ! -s "$list" || "$dol" -nt "$list" || scripts/find_function_entries.py -nt "$list" ]]; then
    python3 scripts/find_function_entries.py "$dol" > "$list.new" && mv "$list.new" "$list"
fi
while IFS= read -r e; do args+=(--seed-entry "$e"); done < "$list"
while IFS= read -r e; do [[ "$e" == 0x* ]] && args+=(--no-link "$e"); done < scripts/no_link_mm9.txt
printf '%s\n' "${args[@]}" > "$out/arguments.txt"
"${PPC_RECOMPILE:-compiler/ppc/build/ppc_recompile}" "$dol" "$out" "@$out/arguments.txt" > "$out/log.txt"
grep -q 'Status: NO DISCOVERED BLOCK FAILURES' "$out/recomp_report.txt"
[[ -n "${DR_NO_VERIFY:-}" ]] || python3 scripts/find_function_entries.py "$dol" --verify "$out/aot_blocks.hpp"
