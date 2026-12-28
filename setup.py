#!/usr/bin/env python3
"""Builds Mega Man 9 or 10 with two-player mode for your own New Nintendo 3DS.

  python3 setup.py mm10 <folder with the game> <folder with the DLC>
  python3 setup.py mm9  <folder with the game> <folder with the DLC>

The game and its DLC are both needed: your own copies, the North American WiiWare
versions, as decrypted contents (a .tmd and .app files, as in the NAND folder of the
Dolphin emulator). All files are found and checked by checksum. Nothing of a game is in
this source, and the result contains your game: it is for your own console only.

The pictures of a character holding up the other one are not in the Wii games. They are
made here from the pictures your own game has (tools/make_carry_poses.py), so CARRY needs
nothing else from you.

The result: release/<version>/<game>/<game>-<version>.cia and .3dsx.
Needs Python 3.8, make, a C++17 compiler, git and cmake, and devkitPro or podman/docker.
"""
import argparse
import hashlib
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "tools"))
import prepare_game as prepare  # noqa: E402

DLC_NEEDED = 1  # the content with the second character's data: Proto Man, Bass


def run(what, *command):
    print(f"\n== {what}", flush=True)
    if subprocess.run(command, cwd=ROOT).returncode:
        prepare.stop(f"this step did not work: {what}")


def title(files, title_id, what):
    tmd = files.title(title_id)
    if tmd is None:
        prepare.stop(f"no {what} ({title_id}) in the given folders")
    return tmd, {n: files.content(size, sha1) for n, size, sha1 in prepare.records(tmd)}


def unpacked_program(folder, sha1):
    """The game's program, when the builder has it unpacked as a .dol already."""
    for path in sorted(Path(folder).expanduser().rglob("*.dol")):
        data = path.read_bytes()
        if hashlib.sha1(data).hexdigest() == sha1:
            return data
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("game", choices=sorted(prepare.GAMES))
    parser.add_argument("game_folder")
    parser.add_argument("dlc_folder")
    parser.add_argument("--check", action="store_true", help="only check the files, build nothing")
    args = parser.parse_args()
    key, game = args.game, prepare.GAMES[args.game]

    # Everything is checked before anything is written.
    files = prepare.Files(prepare.search_folders([args.game_folder, args.dlc_folder]))
    tmd, found = title(files, game["title"], game["name"])
    dol = unpacked_program(args.game_folder, game["dol_sha1"])
    needed = {*game["contents"]} | ({game["program"]} if dol is None else set())
    missing = [f"{n:08x}.app" for n in sorted(needed) if not found.get(n)]
    if missing:
        prepare.stop("missing or damaged game files: " + ", ".join(missing))
    if dol is None:
        dol = prepare.decompress(found[game["program"]].read_bytes())
    if hashlib.sha1(dol).hexdigest() != game["dol_sha1"]:
        prepare.stop("this is another version of the game; only the North American one works")
    dlc_tmd, dlc = title(files, game["dlc"], f"DLC of {game['name']}, which is needed")
    if not dlc.get(DLC_NEEDED):
        prepare.stop(f"the DLC is not complete: {DLC_NEEDED:08x}.app is missing or damaged")
    print(f"{game['name']}: game files correct, DLC {sum(p is not None for p in dlc.values())} of {len(dlc)} files", flush=True)
    if args.check:
        return

    target = ROOT / "romfs/games" / key
    target.mkdir(parents=True, exist_ok=True)
    (target / "game.dol").write_bytes(dol)
    (target / f"{game['title']}.tmd").write_bytes(tmd)
    for number in game["contents"]:
        shutil.copyfile(found[number], target / f"{number:08x}.app")
    target = ROOT / "romfs/dlc" / key
    target.mkdir(parents=True, exist_ok=True)
    (target / f"{game['dlc']}.tmd").write_bytes(dlc_tmd)
    for number, path in dlc.items():
        if path is not None:
            shutil.copyfile(path, target / f"{number:08x}.app")
        else:
            print(f"DLC: {number:08x}.app is not there, left out; the game shows it as not owned")
    prepare.translator()
    run("Translating the game code (about a minute)", "bash",
        "scripts/build_coop_aot_mm9.sh" if key == "mm9" else "scripts/build_coop_aot.sh")
    run("The tools for CIA files", "bash", "scripts/build_release.sh", "--tools")
    run("The application", "bash", "scripts/build_coop_full.sh", key)
    print("\nDone. The .cia and .3dsx are in release/. They contain your game: do not share them.")


if __name__ == "__main__":
    main()
