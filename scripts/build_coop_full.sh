#!/usr/bin/env bash
# build_coop_full.sh mm9|mm10 ...: the complete games with the two-player modes in them:
# release/v1/<game>/<game>-coop-final.cia, .3dsx and .smdh, and the program with
# its symbols in release/v1/symbols. The title IDs are those of the regular
# applications: installing one replaces the regular one, and the other way round.
# The builder's own game and DLC are inside, so the results are for the builder's own
# console only and must never be passed on. setup.py does all of it from the start.
# Needs build/<game>-v19-aot (build_coop_aot.sh, build_coop_aot_mm9.sh), the CIA tools
# build_release.sh --cia makes, and the artwork of make_art.py covers.
set -Eeuo pipefail
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ -z "${DEVKITARM:-}" || ! -d "${DEVKITARM:-}" ]]; then
    engine="$(command -v podman || command -v docker)"
    exec "$engine" run --rm --security-opt label=disable -v "$ROOT:$ROOT" -w "$ROOT" \
        docker.io/devkitpro/devkitarm:20260610 bash scripts/build_coop_full.sh "$@"
fi
cd "$ROOT"
art="$ROOT/build-packaging"
makerom="$(ls "$art"/tools/makerom-* | head -1)"; bannertool="$(ls "$art"/tools/bannertool-* | head -1)"
for game in "$@"; do
    [[ $game == mm9 || $game == mm10 ]] || { echo "unknown game: $game" >&2; exit 1; }
    number="${game#mm}"; name="$game-coop-final"; file="$game-v1"; id="D0B$(printf '%02d' "$number")"
    work="$art/coop-$game"; out="$ROOT/release/v1/$game"; symbols="$ROOT/release/v1/symbols"
    mkdir -p "$work" "$out" "$symbols"
    # Covers are the builder's own matter (tools/pick_cover.py); without them the plain pictures.
    icon="$art/my-cover/icon-$game.png"; banner="$art/my-cover/banner-$game.png"
    if [[ ! -s $icon || ! -s $banner ]]; then icon="$art/icon-$game.png"; banner="$art/banner-$game.png"; fi
    if [[ ! -s $icon || ! -s $banner ]]; then icon="packaging/icon-$game.png"; banner="packaging/banner-$game.png"; fi
    make -j3 GAME="$game" COOP=1
    "$bannertool" makebanner -i "$banner" -a packaging/banner.wav -o "$work/banner.bnr"
    python3 scripts/shape_banner.py "$work/banner.bnr" "${banner%.png}.shape" "$bannertool"
    "$bannertool" makesmdh -s "Mega Man $number" -l "Mega Man $number - Project Double Rock V1" \
        -p "Double Rock Team" -i "$icon" -f visible,allow3d,recordusage -o "$work/icon.icn"
    files="build-coop-full-$game/romfs-$game"
    # The poses for carrying, made from the game's own pictures.
    restored="$work/restored"; rm -rf "$restored"; mkdir -p "$restored/games" "$restored/dlc"
    carry() { # mm9|mm10|mm9-dlc <content> <result>
        local from=coop-work/original/media/bin
        if [[ -s tools/restore_carry_poses.py && -s $from/obj_fnt.bin && -s $from/obj_dat.bin ]]; then
            python3 tools/restore_carry_poses.py "$1" $from/obj_fnt.bin $from/obj_dat.bin "$2" "$3"
        else python3 tools/make_carry_poses.py "$1" "$2" "$3"; fi
    }
    carry "$game" "romfs/games/$game/0000000d.app" "$restored/games/0000000d.app"
    cp --remove-destination "$restored"/games/* "$files/games/$game/"
    if [[ $game == mm9 && -s romfs/dlc/mm9/00000001.app ]]; then
        carry mm9-dlc romfs/dlc/mm9/00000001.app "$restored/dlc/00000001.app"
        cp --remove-destination "$restored"/dlc/* "$files/dlc/$game/"
    fi
    rm -rf "$restored"; echo 1 > "$files/carry-poses"
    # The wireless service, which the regular applications do not ask for.
    sed 's/^    - ndm:u$/    - ndm:u\n    - nwm::UDS\n    - soc:U\n    - ps:ps/' packaging/app.rsf > "$work/app.rsf"
    grep -q 'soc:U' "$work/app.rsf"; grep -q 'ps:ps' "$work/app.rsf"; grep -q 'nwm::UDS' "$work/app.rsf"
    printf '\nRomFs:\n  RootPath: %s\n' "$files" >> "$work/app.rsf"
    "$makerom" -f cia -target t -exefslogo -o "$out/$file.cia" -elf "$name.elf" \
        -rsf "$work/app.rsf" -DAPP_COMPRESS=false -icon "$work/icon.icn" -banner "$work/banner.bnr" \
        -major 17 -minor 0 -micro 0 -DAPP_TITLE="Mega Man $number" \
        -DAPP_PRODUCT_CODE="CTR-P-DR$(printf '%02d' "$number")" \
        -DAPP_UNIQUE_ID="0x$id" -DAPP_TITLE_ID="0x000400000${id}00"
    "$DEVKITPRO/tools/bin/3dsxtool" "$name.elf" "$out/$file.3dsx" --smdh="$work/icon.icn" --romfs="$files"
    cp "$work/icon.icn" "$out/$file.smdh"
    python3 scripts/check_cia.py "$out/$file.cia" --elf "$name.elf" --icon "$icon" \
        --banner "$banner" --title-id "000400000${id}00" --files "$files" \
        --coop-code "build/$game-v19-aot/code.bin"
    cp "$name.elf" "$symbols/"
    find "build-coop-full-$game" -maxdepth 1 -name '*.map' -exec cp {} "$symbols/" \;
done
