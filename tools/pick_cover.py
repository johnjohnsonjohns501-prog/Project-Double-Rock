#!/usr/bin/env python3
"""Pick your own cover for the CIA of a game.

    python3 tools/pick_cover.py                        asks for everything
    python3 tools/pick_cover.py mm9 icon.png           one picture for both places
    python3 tools/pick_cover.py mm9 icon.png top.png   icon and top screen banner
    python3 tools/pick_cover.py mm9 --plain            back to the plain artwork

A CIA shows two pictures: the small square icon on the HOME Menu's lower screen
and a wide banner on the top screen. Any PNG, JPG or WebP will do. Nothing is
stretched: the icon is cut to a square, the banner is shown whole.
Afterwards run ./build-cias. The result is release/apps/<game>-my-cover.cia.
Only pass such a CIA on if you have the rights to the pictures in it.

Needs Pillow (Debian/Ubuntu: python3-pil, Arch: python-pillow).
"""
import shlex
import sys
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "build-packaging" / "my-cover"


def ask(question):
    try:
        answer = input(question).strip()
    except EOFError:
        sys.exit("\nNothing picked.")
    try:  # a file dropped onto the terminal arrives in quotes
        parts = shlex.split(answer)
    except ValueError:
        parts = []
    return parts[0] if len(parts) == 1 else answer


def load(name):
    from PIL import Image
    path = Path(name).expanduser()
    if not path.is_file():
        sys.exit(f"ERROR: there is no file {path}")
    try:
        return Image.open(path).convert("RGBA")
    except OSError as error:
        sys.exit(f"ERROR: {path} is not a picture that can be used: {error}")


def main():
    words = sys.argv[1:]
    if words and words[0] in ("-h", "--help"):
        sys.exit(__doc__)
    try:
        from PIL import Image, ImageOps
    except ImportError:
        sys.exit("ERROR: this needs Pillow (Debian/Ubuntu: sudo apt install python3-pil)")
    game = words[0] if words else ask("Which game, mm9 or mm10? ")
    if game not in ("mm9", "mm10") or len(words) > 3:
        sys.exit("ERROR: the game must be mm9 or mm10\n" + __doc__)
    files = [OUT / f"{kind}-{game}.png" for kind in ("icon", "banner")]
    if words[1:] == ["--plain"]:
        for path in files:
            path.unlink(missing_ok=True)
        print(f"{game}: the plain project artwork is used again.")
        return
    icon = words[1] if len(words) > 1 else ask("Picture for the icon (path of the file): ")
    if len(words) > 1:
        top = words[2] if len(words) > 2 else icon
    else:
        top = ask("Picture for the top screen (Enter: the same one): ") or icon
    first, second = load(icon), load(top)

    small = ImageOps.fit(first, (48, 48), Image.Resampling.LANCZOS)
    square = Image.new("RGBA", (48, 48), (0, 0, 0, 255))
    square.alpha_composite(small)
    wide = ImageOps.contain(second, (256, 128), Image.Resampling.LANCZOS)
    banner = Image.new("RGBA", (256, 128), (0, 0, 0, 0))
    banner.paste(wide, ((256 - wide.width) // 2, (128 - wide.height) // 2))
    OUT.mkdir(parents=True, exist_ok=True)
    square.convert("RGB").save(files[0])
    banner.save(files[1])
    print(f"{game}: cover picked. Now run ./build-cias")


if __name__ == "__main__":
    main()
