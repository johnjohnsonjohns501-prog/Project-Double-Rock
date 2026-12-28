#!/usr/bin/env python3
"""Prepare your own copy of Mega Man 9 or 10 (WiiWare) for Project Double Rock.

  prepare_game.py mm9 <folder with the game> [<folder with the DLC>] [-o OUTPUT]

The folders hold the decrypted contents of the title: title.tmd (or any *.tmd)
and the *.app files, as in the NAND folder of the Dolphin emulator. All files
are found by checksum, so a whole NAND folder works too. DLC is optional.

The result is a folder "3ds" to copy to the root of the SD card (default
OUTPUT: sdcard/). It contains your game, translated for the 3DS. It is for your
own use: do not pass it on.

Needs Python 3.8, make and a C++17 compiler. Nothing is downloaded.
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import find_function_entries  # noqa: E402

# contents: what the application reads; program: the compressed executable.
GAMES = {
    "mm9": dict(
        name="Mega Man 9", title="0001000157523945", dlc="0001000577523945",
        contents=(3, 4, 5, 6, 7, 8, 9, 0xD), program=0xC,
        dol_sha1="8a7c0c2daa65fb3dcd5176922335cf3b999cd940",
        data_sections=(0x80253620, 0x80253680, 0x804EC660, 0x804EF4A0),
        # Reached only through SRR0 or tables; see scripts/rebuild_aot_images.sh
        entries=(0x800F59C4, 0x800F5A44, 0x800F5AC4, 0x800F5BA4, 0x800F5C84, 0x800F5D30,
                 0x800F5E10, 0x800F5EBC, 0x8000D854, 0x8000D858, 0x8000E148, 0x8000DDA4,
                 0x8010B8F0),
        function_map="ports/mm9/function_map.txt"),
    "mm10": dict(
        name="Mega Man 10", title="0001000157525845", dlc="0001000577525845",
        contents=(3, 4, 5, 6, 7, 8, 9, 0xA, 0xC, 0xD), program=0xC,
        dol_sha1="d71a6f42a9b33e8fa7e730dfedde9912ba591580",
        data_sections=(0x802D0020, 0x802D0080, 0x80678C40, 0x8067D7A0),
        entries=(), function_map=None),
}


def stop(message):
    sys.exit("ERROR: " + message)


def decompress(src):
    """Nintendo LZ11, the format of the executable inside the title."""
    if len(src) < 8 or src[0] != 0x11:
        stop("the program file is not in the expected format")
    size, pos = int.from_bytes(src[1:4], "little"), 4
    if size == 0:
        size, pos = int.from_bytes(src[4:8], "little"), 8
    out = bytearray()
    try:
        while len(out) < size:
            flags = src[pos]
            pos += 1
            for bit in range(7, -1, -1):
                if len(out) >= size:
                    break
                if not flags >> bit & 1:
                    out.append(src[pos])
                    pos += 1
                    continue
                a = src[pos]
                if a >> 4 == 0:
                    length = ((a & 15) << 4 | src[pos + 1] >> 4) + 0x11
                    pos += 1
                elif a >> 4 == 1:
                    length = ((a & 15) << 12 | src[pos + 1] << 4 | src[pos + 2] >> 4) + 0x111
                    pos += 2
                else:
                    length = (a >> 4) + 1
                back = ((src[pos] & 15) << 8 | src[pos + 1]) + 1
                pos += 2
                if back > len(out):
                    stop("the program file is damaged")
                for _ in range(length):
                    out.append(out[-back])
    except IndexError:
        stop("the program file is damaged")
    return bytes(out[:size])


def search_folders(folders):
    """The given folders, and the shared contents when they lie in a Wii NAND."""
    result = []
    for folder in folders:
        folder = Path(folder).expanduser().resolve()
        if not folder.is_dir():
            stop(f"not a folder: {folder}")
        result.append(folder)
        for parent in folder.parents:
            if parent.name == "title" and (parent.parent / "shared1").is_dir():
                result.append(parent.parent / "shared1")
                break
    return result


class Files:
    def __init__(self, folders):
        self.by_size, self.tmds, self.sums = {}, [], {}
        for folder in folders:
            for path in sorted(folder.rglob("*")):
                if path.suffix.lower() == ".app" and path.is_file():
                    self.by_size.setdefault(path.stat().st_size, []).append(path)
                elif path.suffix.lower() == ".tmd" and path.is_file():
                    self.tmds.append(path)

    def title(self, title_id):
        for path in self.tmds:
            data = path.read_bytes()
            if len(data) >= 0x1E4 and data[0x18C:0x194].hex() == title_id:
                return data
        return None

    def content(self, size, sha1):
        for path in self.by_size.get(size, ()):
            if path not in self.sums:
                self.sums[path] = hashlib.sha1(path.read_bytes()).digest()
            if self.sums[path] == sha1:
                return path
        return None


def records(tmd):
    count = struct.unpack_from(">H", tmd, 0x1DE)[0]
    if len(tmd) < 0x1E4 + 36 * count:
        stop("the title metadata (.tmd) is damaged")
    for i in range(count):
        number, _, _, size = struct.unpack_from(">IHHQ", tmd, 0x1E4 + 36 * i)
        yield number, size, tmd[0x1E4 + 36 * i + 16:0x1E4 + 36 * i + 36]


def translator():
    """Build the recompiler for this computer."""
    make = shutil.which("make") or shutil.which("mingw32-make")
    if make is None:
        stop("make was not found; see BUILD-LINUX.md or BUILD-WINDOWS.md")
    name = "ppc_recompile"
    print("Building the translator ...", flush=True)
    if subprocess.run([make, "-s", "-C", str(ROOT / "compiler/ppc"), "build/" + name]).returncode:
        stop("the translator could not be built")
    for suffix in (".exe", ""):
        path = ROOT / "compiler/ppc/build" / (name + suffix)
        if path.is_file():
            return path
    stop("the translator was not built")


def translate(game, key, dol, target, more_entries=(), goes_on_at=()):
    words = []
    for address in game["data_sections"]:
        words += ["--seed-data-section", f"0x{address:x}"]
    entries = list(game["entries"])
    if game["function_map"]:
        for line in (ROOT / game["function_map"]).read_text().splitlines():
            if line.startswith("0x"):
                entries.append(int(line.split()[0], 16))
    entries += find_function_entries.entries(dol)
    entries += goes_on_at
    for address in entries:
        words += ["--seed-entry", f"0x{address:X}"]
    words += ["--max-functions", "65536", "--max-instructions", "1200000", "--linked"]
    for line in (ROOT / "scripts" / f"no_link_{key}.txt").read_text().split():
        if line.startswith("0x"):
            words += ["--no-link", line]
    for address in more_entries:
        words += ["--no-link", f"0x{address:X}"]
    program = translator()
    print("Translating the game code; this takes about a minute ...", flush=True)
    with tempfile.TemporaryDirectory(prefix="double-rock-") as work:
        work = Path(work)
        (work / "game.dol").write_bytes(dol)
        (work / "arguments.txt").write_text("\n".join(words))
        out = work / "out"
        done = subprocess.run([str(program), str(work / "game.dol"), str(out),
                               "@" + str(work / "arguments.txt")])
        if done.returncode or not (out / "game.drcode").is_file():
            stop("the game code could not be translated completely")
        shutil.copyfile(out / "game.drcode", target)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("game", choices=sorted(GAMES))
    parser.add_argument("folder", nargs="+", help="folder with the game, and with the DLC")
    parser.add_argument("-o", "--output", default="sdcard", help="where to put the 3ds folder")
    parser.add_argument("--coop", action="store_true",
                        help="Mega Man 10: also make coop.drcode for the co-op application")
    args = parser.parse_args()
    if args.coop and args.game != "mm10":
        parser.error("--coop is for mm10")
    game = GAMES[args.game]
    files = Files(search_folders(args.folder))

    tmd = files.title(game["title"])
    if tmd is None:
        stop(f"no title metadata of {game['name']} ({game['title']}, North American WiiWare "
             "version) in the given folder")
    found = {number: files.content(size, sha1) for number, size, sha1 in records(tmd)}
    missing = [f"{n:08x}.app" for n in {*game["contents"], game["program"]} if not found.get(n)]
    if missing:
        stop("missing or damaged game files: " + ", ".join(sorted(missing)))
    dol = decompress(found[game["program"]].read_bytes())
    if hashlib.sha1(dol).hexdigest() != game["dol_sha1"]:
        stop("this is another version of the game; only the North American one is supported")
    print(f"{game['name']}: all game files found and correct")

    base = Path(args.output).expanduser() / "3ds/double-rock"
    target = base / "games" / args.game
    target.mkdir(parents=True, exist_ok=True)
    translate(game, args.game, dol, target / "game.drcode")
    if args.coop:
        # The entries that runtime/native/include/double_rock/mega_coop.hpp hooks.
        translate(game, args.game, dol, target / "coop.drcode",
                  (0x80040394, 0x8003E830, 0x80064CC0, 0x80064564, 0x800941D8, 0x8009444C,
                   0x80079218),
                  (0x80064568, 0x8007921C))
    (target / "game.dol").write_bytes(dol)
    (target / f"{game['title']}.tmd").write_bytes(tmd)
    for number in game["contents"]:
        shutil.copyfile(found[number], target / f"{number:08x}.app")

    tmd = files.title(game["dlc"])
    if tmd is None:
        print("DLC: none found (optional)")
    else:
        # Only what was bought is there; the game shows the rest as not owned.
        target = base / "dlc" / args.game
        target.mkdir(parents=True, exist_ok=True)
        (target / f"{game['dlc']}.tmd").write_bytes(tmd)
        copied = 0
        for number, size, sha1 in records(tmd):
            path = files.content(size, sha1)
            if path is None:
                print(f"DLC: {number:08x}.app is not there or damaged, left out")
                continue
            shutil.copyfile(path, target / f"{number:08x}.app")
            copied += 1
        print(f"DLC: {copied} files")
    print(f"\nDone. Copy the folder {Path(args.output).resolve() / '3ds'}\n"
          "to the root of the SD card. It contains your own game: do not share it.")


if __name__ == "__main__":
    main()
