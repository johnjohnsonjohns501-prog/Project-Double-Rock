#!/usr/bin/env python3
"""Artwork of the applications.

make_art.py icons      draw packaging/icon-mm9.png, icon-mm10.png and the plain
                       banners. The results are part of the source, so this is
                       only needed after changing the design.
make_art.py covers     the icon from the locally supplied covers, the banner
                       from mm9v.png and mm10v.png there or from the covers in newcovers/ into the
                       artwork of the CIAs (build-packaging/). Covers are
                       copyrighted by their owners and are not part of the source.
                       Prints which games have one; the others keep the plain art.

Needs Pillow (python3-pil).
"""
import sys
from pathlib import Path

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    sys.exit("make_art.py needs Pillow (Debian/Ubuntu: python3-pil, Arch: python-pillow)")

ROOT = Path(__file__).resolve().parent.parent
HERE = ROOT / "packaging"
OUT = ROOT / "build-packaging"
SCALE = 8
FONTS = ("DejaVuSans-Bold.ttf", "NotoSans-Black.ttf", "NotoSans-Bold.ttf", "arialbd.ttf")
THEMES = {
    "mm9": dict(number="9", top=(26, 104, 214), bottom=(6, 28, 92), rock=(120, 200, 255)),
    "mm10": dict(number="10", top=(176, 44, 92), bottom=(52, 12, 74), rock=(255, 176, 110)),
}
# Cover files, best name first, and the parts of them that are used, as
# fractions of width and height: (left, top, right, bottom).
COVERS = {
    "mm9": (("mm9.png", "mm9.jpg", "mm9.webp", "images"), (.30, .30, .80, None), (0, 0, 1, None)),
    "mm10": (("mm10.png", "mm10.jpg", "mm10.webp"), (.37, .26, .63, None), (0, 0, 1, None)),
}

# Each CIA has two pictures: the icon is part of the game's cover (above), the
# banner on the top screen is this one, whole, undistorted, transparent around it: the
# first that is there and has transparent parts. It fills its 256x128 picture; the shape it
# has on the screen goes to banner-<game>.shape, for scripts/shape_banner.py.
BANNERS = {"mm9": ("mm9v.png", "mm9.png"), "mm10": ("mm10v.png", "mm10.png")}
BANNER_HEIGHT = 180  # pixels of the 240 of the screen


def banner_file(game):
    for name in BANNERS[game]:
        path = ROOT / "newcovers" / name
        if path.is_file() and Image.open(path).convert("RGBA").getchannel("A").getextrema()[0] < 128:
            return path
    return None


def top_banner(game):
    path = banner_file(game)
    if path is None:
        return None
    image = Image.open(path).convert("RGBA")
    art = image.crop(image.getchannel("A").getbbox())
    scale = min(BANNER_HEIGHT / art.height, 330 / art.width)
    (OUT / f"banner-{game}.shape").write_text(f"{art.width * scale:.1f} {art.height * scale:.1f}\n")
    # One clear pixel around it, so that its edges stay smooth.
    banner = Image.new("RGBA", (256, 128), (0, 0, 0, 0))
    banner.paste(art.resize((254, 126), Image.Resampling.LANCZOS), (1, 1))
    return banner


def font(size):
    for name in FONTS:
        for path in (name, "/usr/share/fonts/noto/" + name,
                     "/usr/share/fonts/truetype/dejavu/" + name):
            try:
                return ImageFont.truetype(path, size)
            except OSError:
                pass
    sys.exit("no usable bold font found; see FONTS in make_art.py")


def background(theme, w, h):
    image = Image.new("RGB", (w, h))
    for y in range(h):
        t = y / (h - 1)
        image.paste(tuple(round(a + (b - a) * t) for a, b in zip(theme["top"], theme["bottom"])),
                    (0, y, w, y + 1))
    return image


def rock(draw, x, y, s, colour):
    """One half of the double rock mark: a faceted stone standing on y."""
    dark = tuple(c * 5 // 10 for c in colour)
    mid = tuple(c * 3 // 4 for c in colour)
    p = lambda *points: [(x + a * s, y - b * s) for a, b in points]
    draw.polygon(p((0, 0), (.1, .55), (.42, .95), (.8, .7), (1, 0)), fill=mid)
    draw.polygon(p((0, 0), (.1, .55), (.42, .95), (.38, .45)), fill=colour)
    draw.polygon(p((.38, .45), (.8, .7), (1, 0), (.55, 0)), fill=dark)


def text(draw, centre, y, s, size, stroke):
    draw.text((centre, y), s, font=font(size), anchor="mm", fill="white",
              stroke_width=stroke, stroke_fill=(8, 12, 36))


def draw_icon(theme):
    n = 48 * SCALE
    image = background(theme, n, n)
    d = ImageDraw.Draw(image)
    rock(d, n * .02, n, n * .52, theme["rock"])
    rock(d, n * .46, n, n * .52, theme["rock"])
    text(d, n * .5, n * .17, "MEGA MAN", n * 15 // 100, n // 60)
    text(d, n * .5, n * .60, theme["number"], n * (62 if len(theme["number"]) == 1 else 54) // 100,
         n // 22)
    d.rectangle((0, 0, n - 1, n - 1), outline=(8, 12, 36), width=SCALE)
    return image.resize((48, 48), Image.Resampling.LANCZOS)


def draw_banner(theme):
    w, h = 256 * 4, 128 * 4
    image = background(theme, w, h)
    d = ImageDraw.Draw(image)
    rock(d, w * .60, h, h * .62, theme["rock"])
    rock(d, w * .77, h, h * .50, theme["rock"])
    text(d, w * .5, h * .34, "MEGA MAN " + theme["number"], h * 24 // 100, h // 45)
    text(d, w * .5, h * .72, "PROJECT DOUBLE ROCK", h * 13 // 100, h // 80)
    return image.resize((256, 128), Image.Resampling.LANCZOS)


def crop(image, part, ratio):
    left, top, right, _ = part
    w = (right - left) * image.width
    h = w / ratio
    if top * image.height + h > image.height:  # as wide as the picture allows
        top = max(0.0, 1 - h / image.height)
        h = min(h, image.height)
        middle = (left + right) / 2 * image.width
        w = h * ratio
        left = (middle - w / 2) / image.width
    x, y = left * image.width, top * image.height
    return image.crop(tuple(round(v) for v in (x, y, x + w, y + h)))


def main():
    what = sys.argv[1] if len(sys.argv) == 2 else ""
    if what == "icons":
        for game, theme in THEMES.items():
            draw_icon(theme).save(HERE / f"icon-{game}.png")
            draw_banner(theme).save(HERE / f"banner-{game}.png")
    elif what == "covers":
        OUT.mkdir(exist_ok=True)
        for game, (names, icon, banner) in COVERS.items():
            for kind in ("icon", "banner"):
                (OUT / f"{kind}-{game}.png").unlink(missing_ok=True)
            (OUT / f"banner-{game}.shape").unlink(missing_ok=True)
            files = [p for p in (ROOT / "newcovers" / n for n in names) if p.is_file()]
            # A picture made for the banner is the icon's only when there is no other.
            source = next((p for p in files if p != banner_file(game)), files[0] if files else None)
            if source is None:
                print(f"{game}: no cover in newcovers/, the CIA gets the plain project artwork")
                continue
            image = Image.open(source).convert("RGB")
            crop(image, icon, 1).resize((48, 48), Image.Resampling.LANCZOS).save(OUT / f"icon-{game}.png")
            top = top_banner(game)
            (top or crop(image, banner, 2).resize((256, 128), Image.Resampling.LANCZOS)).save(
                OUT / f"banner-{game}.png")
            print(f"{game}: icon from {source.name}, banner from {banner_file(game).name if top else source.name}")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
