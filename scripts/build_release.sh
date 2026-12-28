#!/usr/bin/env bash
# build_release.sh [--cia] [--mine] mm9|mm10 ...: build applications.
#   Into release/apps, with the project's plain artwork, to pass on. A cover picked
#   with tools/pick_cover.py goes into <game>-my-cover.cia instead.
#   --mine: into release/my-v9.1/<game>, CIAs with the covers from newcovers/, for
#   the builder's own console.
#   --bundle: with --mine --cia, puts the builder's own game and DLC (romfs/ and
#   the translated code in build/, both not in the source) into the CIA. For the
#   builder's own console only: such a file must never be passed on.
# Used by build-mm9, build-mm10, build-all and build-cias in the main folder.
#
# Uses the devkitPro installation in $DEVKITARM. Without one it runs in the
# devkitPro container (podman or docker), the setup releases are made with.
set -Eeuo pipefail
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="docker.io/devkitpro/devkitarm:20260610"
# CIA tools, built from their official source at these exact versions.
MAKEROM_URL="https://github.com/3DSGuy/Project_CTR"
MAKEROM_COMMIT="d52c2b0e788c2d085763d7c5dcc4b2edd9ffb7d8"
BANNERTOOL_URL="https://github.com/carstene1ns/3ds-bannertool"
BANNERTOOL_COMMIT="734d33be79fd3f8c29c6296158f06ac7c5ca9dcb"
TOOLS="$ROOT/build-packaging/tools"
ART="$ROOT/build-packaging"

fail() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

cia=0
mine=0
bundle=0
tools_only=0 # --tools: only makerom and bannertool, for build_coop_full.sh
games=()
for word in "$@"; do
    case "$word" in
        --cia) cia=1 ;;
        --mine) mine=1 ;;
        --bundle) bundle=1 ;;
        --tools) tools_only=1 ;;
        mm9|mm10) games+=("$word") ;;
        *) fail "unknown argument: $word" ;;
    esac
done
[[ ${#games[@]} -gt 0 || $tools_only == 1 ]] || fail "usage: build_release.sh [--cia] [--mine] mm9|mm10 ..."

[[ $bundle == 0 || ( $mine == 1 && $cia == 1 ) ]] || fail "--bundle needs --mine --cia: its result is not for others"

# Before entering the container, which has no Pillow.
if [[ $cia == 1 && $mine == 1 && -z "${DR_IN_CONTAINER:-}" && -d "$ROOT/newcovers" ]]; then
    python3 "$ROOT/packaging/make_art.py" covers || \
        echo "Covers not converted (Python Pillow is needed for that); using what is prepared."
fi

if [[ -z "${DEVKITARM:-}" || ! -d "${DEVKITARM:-}" ]]; then
    [[ -z "${DR_IN_CONTAINER:-}" ]] || fail "the container has no devkitARM"
    engine="$(command -v podman || command -v docker || true)"
    [[ -n "$engine" ]] || fail "devkitARM is not installed (DEVKITARM is not set) and neither podman nor docker is available. See BUILD-LINUX.md."
    echo "No local devkitARM; using the container $IMAGE"
    user=()
    # docker writes files as root otherwise; rootless podman already maps to you.
    [[ "$(basename "$engine")" == docker ]] && user=(--user "$(id -u):$(id -g)" -e HOME=/tmp)
    exec "$engine" run --rm "${user[@]}" -e DR_IN_CONTAINER=1 --security-opt label=disable \
        -v "$ROOT:$ROOT" -w "$ROOT" "$IMAGE" bash scripts/build_release.sh "$@"
fi

fetch() { # url commit folder
    [[ -d "$3/.git" ]] || git init -q "$3"
    git -C "$3" -c safe.directory='*' fetch -q --depth 1 "$1" "$2" || fail "cannot download $1"
    git -C "$3" -c safe.directory='*' checkout -q --detach "$2"
}

build_tools() {
    # The names carry the versions, so a changed version is built anew.
    makerom="$TOOLS/makerom-${MAKEROM_COMMIT:0:12}"
    bannertool="$TOOLS/bannertool-${BANNERTOOL_COMMIT:0:12}"
    mkdir -p "$TOOLS"
    if [[ ! -x "$makerom" ]]; then
        echo "Building makerom from source ..."
        fetch "$MAKEROM_URL" "$MAKEROM_COMMIT" "$TOOLS/src-makerom"
        if ! { make -C "$TOOLS/src-makerom/makerom" deps && make -C "$TOOLS/src-makerom/makerom"; } \
            > "$TOOLS/makerom.log" 2>&1; then
            tail -20 "$TOOLS/makerom.log" >&2; fail "makerom could not be built"
        fi
        cp "$(find "$TOOLS/src-makerom/makerom/bin" -maxdepth 1 -type f -name 'makerom*' | head -1)" "$makerom"
    fi
    if [[ ! -x "$bannertool" ]]; then
        echo "Building bannertool from source ..."
        fetch "$BANNERTOOL_URL" "$BANNERTOOL_COMMIT" "$TOOLS/src-bannertool"
        if ! { cmake -S "$TOOLS/src-bannertool" -B "$TOOLS/build-bannertool" -DCMAKE_BUILD_TYPE=Release \
               && cmake --build "$TOOLS/build-bannertool"; } > "$TOOLS/bannertool.log" 2>&1; then
            tail -20 "$TOOLS/bannertool.log" >&2; fail "bannertool could not be built"
        fi
        cp "$(find "$TOOLS/build-bannertool" -maxdepth 2 -type f \( -name bannertool -o -name bannertool.exe \) | head -1)" "$bannertool"
    fi
}

# Where a game's file goes: out <game> <extension>
out() {
    if [[ $mine == 1 ]]; then echo "$ROOT/release/my-v9.1/$1/$1-v9.1.$2"
    elif [[ $2 == cia && -f "$ART/my-cover/icon-$1.png" && -f "$ART/my-cover/banner-$1.png" ]]; then
        echo "$ROOT/release/apps/$1-my-cover.cia"
    else echo "$ROOT/release/apps/$1.$2"; fi
}

bundle_files() { # the Makefile's folder with one game's files, relative to $ROOT
    if [[ $1 == mm9 ]]; then echo "build/romfs-mm9"; else echo "build-embedded-mm10/romfs-mm10"; fi
}

build_cia() {
    local game="$1" number="${1#mm}" unique title_id icon banner
    # Unique per application; keep them, or updates install as a second title.
    case "$game" in
        mm9)  unique=0xD0B09 ;;
        mm10) unique=0xD0B10 ;;
    esac
    title_id="0x000400000${unique#0x}00"
    icon="$ART/icon-$game.png"; banner="$ART/banner-$game.png"
    if [[ $mine == 1 && -f "$icon" && -f "$banner" ]]; then
        echo "$game: cover artwork from newcovers/ (not yours to redistribute without permission)"
    elif [[ $mine == 0 && "$(out "$game" cia)" == *-my-cover.cia ]]; then
        icon="$ART/my-cover/icon-$game.png"; banner="$ART/my-cover/banner-$game.png"
        echo "$game: the cover you picked (tools/pick_cover.py mm9|mm10 --plain goes back)"
    else
        icon="$ROOT/packaging/icon-$game.png"; banner="$ROOT/packaging/banner-$game.png"
        echo "$game: plain project artwork"
    fi
    "$bannertool" makebanner -i "$banner" -a "$ROOT/packaging/banner.wav" -o "$ART/$game.bnr"
    python3 scripts/shape_banner.py "$ART/$game.bnr" "${banner%.png}.shape" "$bannertool"
    "$bannertool" makesmdh -s "Mega Man $number" -l "Mega Man $number - Project Double Rock V9.1" \
        -p "Double Rock Team" -i "$icon" -f visible,allow3d,recordusage -o "$ART/$game.icn"
    local elf="$ROOT/$game.elf" rsf="$ART/$game.rsf" compress=true
    cp "$ROOT/packaging/app.rsf" "$rsf"
    if [[ $bundle == 1 ]]; then
        elf="$ROOT/$game-v9.1-embedded.elf"
        # Compressed code can only be 16 MB; this is about 30.
        compress=false
        printf '\nRomFs:\n  RootPath: %s\n' "$(bundle_files "$game")" >> "$rsf"
    fi
    # This makerom writes only the major version: V9.1 is 9.0.0 too in the CIA.
    "$makerom" -f "${DR_FORMAT:-cia}" -target t -exefslogo -o "${DR_OUT:-$(out "$game" cia)}" \
        -elf "$elf" -rsf "$rsf" -DAPP_COMPRESS="$compress" \
        -icon "$ART/$game.icn" -banner "$ART/$game.bnr" -major 9 -minor 0 -micro 0 \
        -DAPP_TITLE="Mega Man $number" -DAPP_PRODUCT_CODE="CTR-P-DR$(printf '%02d' "$number")" \
        -DAPP_UNIQUE_ID="$unique" -DAPP_TITLE_ID="$title_id"
    local check=(--elf "$elf" --icon "$icon" --banner "$banner" --title-id "${title_id#0x}")
    [[ $bundle == 0 ]] || check+=(--files "$ROOT/$(bundle_files "$game")")
    [[ "${DR_FORMAT:-cia}" != cia ]] || python3 "$ROOT/scripts/check_cia.py" "$(out "$game" cia)" "${check[@]}" || \
        fail "$game: the CIA did not pass its checks"
}

cd "$ROOT"
if [[ $tools_only == 1 ]]; then build_tools; exit 0; fi
jobs="$(nproc 2>/dev/null || echo 2)"
for game in "${games[@]}"; do
    echo "== $game"
    make -j"$jobs" COMMUNITY=1 GAME="$game"
    mkdir -p "$(dirname "$(out "$game" 3dsx)")"
    cp "$game.3dsx" "$(out "$game" 3dsx)"
    [[ $mine == 0 ]] || cp "$game.smdh" "$(out "$game" smdh)"
    if [[ $bundle == 1 ]]; then
        [[ -f "romfs/games/$game/game.dol" && -f "build/$game-aot/code.bin" ]] || \
            fail "$game: no game files to bundle in romfs/ and build/$game-aot"
        make -j"$jobs" GAME="$game"
    fi
done
if [[ $cia == 1 ]]; then
    build_tools
    for game in "${games[@]}"; do build_cia "$game"; done
fi
echo
for game in "${games[@]}"; do ls -l "$(dirname "$(out "$game" 3dsx)")"; done
