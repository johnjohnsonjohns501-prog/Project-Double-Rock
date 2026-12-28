#!/usr/bin/env python3
"""Checks a finished CIA against what it was built from.

  check_cia.py FILE.cia --elf APP.elf --icon ICON.png --banner BANNER.png
               --title-id 000400000D0B0900 [--files ROMFS_FOLDER]

The emulator does not enforce memory permissions, system call lists or service
lists, so mistakes there only show on a console. This looks at them directly.
Pictures are compared when Pillow is installed.
"""
import argparse
import hashlib
import struct
import sys
from pathlib import Path

DSP_MEMORY = ((0x1FF50000, 0x1FF58000), (0x1FF70000, 0x1FF78000))
failures = 0


def check(what, ok, detail=""):
    global failures
    failures += not ok
    print(f"  {'ok  ' if ok else 'FAIL'} {what}{': ' + str(detail) if detail != '' else ''}")


def aligned(value, to=64):
    return (value + to - 1) // to * to


def unpack_code(data):
    """The console's format for compressed code: LZ from the end backwards."""
    ends, extra = struct.unpack_from("<II", data, len(data) - 8)
    out = bytearray(data) + bytearray(extra)
    source, stop = len(data) - (ends >> 24), len(data) - (ends & 0xFFFFFF)
    target = len(out)
    while source > stop:
        source -= 1
        flags = out[source]
        for bit in range(7, -1, -1):
            if source <= stop:
                break
            if flags >> bit & 1:
                source -= 2
                value = out[source] | out[source + 1] << 8
                for _ in range((value >> 12) + 3):
                    target -= 1
                    out[target] = out[target + (value & 0xFFF) + 3]
            else:
                source -= 1
                target -= 1
                out[target] = out[source]
    return bytes(out)


def unpack_lz11(src):
    size, pos, out = int.from_bytes(src[1:4], "little"), 4, bytearray()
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
            a, kind = src[pos], src[pos] >> 4
            if kind == 0:
                n, d, step = ((a & 15) << 4 | src[pos + 1] >> 4) + 0x11, src[pos + 1:pos + 3], 3
            elif kind == 1:
                n = ((a & 15) << 12 | src[pos + 1] << 4 | src[pos + 2] >> 4) + 0x111
                d, step = src[pos + 2:pos + 4], 4
            else:
                n, d, step = kind + 1, src[pos:pos + 2], 2
            distance = ((d[0] & 15) << 8 | d[1]) + 1
            pos += step
            for _ in range(n):
                out.append(out[-distance])
    return bytes(out)


def untile(data, w, h):
    """16-bit pixels of a picture stored in the graphics chip's 8x8 tiles."""
    values = struct.unpack(f"<{w * h}H", data[:w * h * 2])
    rows = [[0] * w for _ in range(h)]
    for i, value in enumerate(values):
        tile, n = divmod(i, 64)
        x = (n & 1) | (n >> 1 & 2) | (n >> 2 & 4)
        y = (n >> 1 & 1) | (n >> 2 & 2) | (n >> 3 & 4)
        rows[tile // (w // 8) * 8 + y][tile % (w // 8) * 8 + x] = value
    return rows


def same_picture(rows, path, mode, bits):
    from PIL import Image
    image = Image.open(path).convert(mode)
    if image.size != (len(rows[0]), len(rows)):
        return False
    worst, pixels = 0, image.load()
    for y, row in enumerate(rows):
        for x, value in enumerate(row):
            parts, shift = [], 16
            for n in bits:
                shift -= n
                parts.append((value >> shift & (1 << n) - 1) << 8 - n)
            if mode == "RGBA" and pixels[x, y][3] < 16:
                parts, wanted = parts[3:], pixels[x, y][3:]
            else:
                wanted = pixels[x, y]
            worst = max(worst, *(abs(a - b) for a, b in zip(parts, wanted)))
    return worst < 1 << 8 - min(bits)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("cia", type=Path)
    for name in ("elf", "icon", "banner"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--title-id", required=True)
    parser.add_argument("--files", type=Path)
    parser.add_argument("--coop-code", type=Path, help="translated code with the two-player entries")
    args = parser.parse_args()
    data, elf = args.cia.read_bytes(), args.elf.read_bytes()
    wanted_id = args.title_id.lower()
    print(args.cia)

    header, _, _, certs, ticket, tmd_size, _, content_size = struct.unpack_from("<IHHIIIIQ", data)
    ticket_at = aligned(header) + aligned(certs)
    tmd = ticket_at + aligned(ticket)
    content = tmd + aligned(tmd_size)
    body = tmd + 0x140  # after the RSA-2048 signature
    version = struct.unpack_from(">H", data, body + 0x9C)[0]
    print(f"  version {version >> 10}.{version >> 4 & 63}.{version & 15}, {len(data)} bytes")
    check("title ID in ticket and TMD", data[ticket_at + 0x1DC:ticket_at + 0x1E4].hex() ==
          data[body + 0x4C:body + 0x54].hex() == wanted_id, wanted_id)
    chunk = body + 0xC4 + 64 * 36
    check("content is whole (SHA-256 of the TMD)",
          hashlib.sha256(data[content:content + content_size]).digest() == data[chunk + 16:chunk + 48])

    ncch = data[content:content + content_size]
    check("NCCH, not encrypted", ncch[0x100:0x104] == b"NCCH" and ncch[0x18F] & 4 != 0)
    check("title ID of the program", ncch[0x118:0x120][::-1].hex() == wanted_id)
    ex = ncch[0x200:0x200 + 0x800]
    check("exheader hash", hashlib.sha256(ex[:0x400]).digest() == ncch[0x160:0x180])

    flags = ex[0x20C - 0x200 + 0x200:0x210]
    check("New 3DS: 804 MHz, L2 cache", flags[0] & 3 == 3, flags.hex())
    check("New 3DS: 124 MB", flags[1] & 15 == 1)

    calls, maps = set(), []
    words = list(struct.unpack_from("<28I", ex, 0x370))
    while words:
        word = words.pop(0)
        if word >> 27 == 0x1E:
            calls |= {(word >> 24 & 7) * 24 + n for n in range(24) if word >> n & 1}
        elif word >> 21 == 0x7FC:
            end = words.pop(0)
            maps.append(((word & 0xFFFFF) << 12, (end & 0xFFFFF) << 12, not word >> 20 & 1, not end >> 20 & 1))
    for start, end, write, device in maps:
        print(f"       {start:08X}-{end - 1:08X} {'read/write' if write else 'read-only'}, "
              f"{'device' if device else 'memory'}")
    for start, end in DSP_MEMORY:
        check(f"DSP memory {start:08X} writable, as device",
              any(a <= start and end <= b and w and d for a, b, w, d in maps))

    segments = [struct.unpack_from("<8I", elf, struct.unpack_from("<I", elf, 28)[0] + 32 * i)
                for i in range(struct.unpack_from("<H", elf, 44)[0])]
    load = [s for s in segments if s[0] == 1]
    # System calls: the "svc n" in libctru's functions of that name.
    sections = [struct.unpack_from("<10I", elf, struct.unpack_from("<I", elf, 32)[0] + 40 * i)
                for i in range(struct.unpack_from("<H", elf, 48)[0])]
    used = set()
    for table in (s for s in sections if s[1] == 2):
        names = sections[table[6]][4]
        for at in range(table[4], table[4] + table[5], 16):
            name, address = struct.unpack_from("<II", elf, at)
            if elf[names + name:names + name + 3] != b"svc" or elf[at + 12] & 15 != 2:
                continue
            start = load[0][1] + address - load[0][2]
            for i in range(start, start + 128, 4):  # they state no size
                if elf[i + 1:i + 4] == b"\0\0\xef":
                    used.add(elf[i])
                    break
    check("system calls allowed", used and used <= calls,
          f"{len(used)} used" + (f", missing {sorted(used - calls)}" if used - calls else ""))
    services = {ex[0x250 + 8 * i:0x258 + 8 * i].rstrip(b"\0").decode("ascii", "replace") for i in range(34)}
    needed = {s for s in ("APT:U", "cfg:u", "dsp::DSP", "fs:USER", "gsp::Gpu", "hid:USER", "ir:rst", "ptm:sysm", "nwm::UDS", "soc:U")
              if s.encode() + b"\0" in elf}
    check("services allowed", needed <= services, ", ".join(sorted(needed)))

    # What is left of the 124 MB after the program goes to the heap, which has room for
    # 96 MB. libctru's own start-up asks for more than that and stops; app/heaps.cpp does
    # not. It is there if the strong symbol is (see docs/COOP-CRASH-REPORT.md).
    strong = None
    for table in (s for s in sections if s[1] == 2):
        names = sections[table[6]][4]
        for at in range(table[4], table[4] + table[5], 16):
            name = struct.unpack_from("<I", elf, at)[0]
            if elf[names + name:names + name + 23] == b"__system_allocateHeaps\0":
                strong = elf[at + 12] >> 4 == 1
    program = sum(struct.unpack_from("<I", ex, at)[0] for at in (0x14, 0x24, 0x34)) * 0x1000
    left = 0x7C00000 - program - struct.unpack_from("<I", ex, 0x3C)[0] - 0xB00000
    check("heap fits its 96 MB", strong or left <= 0x6000000,
          f"about {left / 1048576:.1f} MB left" + (", limited by the program" if strong else ""))

    exefs = struct.unpack_from("<I", ncch, 0x1A0)[0] * 0x200
    parts = {}
    for i in range(10):
        name, offset, size = struct.unpack_from("<8sII", ncch, exefs + 16 * i)
        if size:
            parts[name.rstrip(b"\0").decode()] = part = ncch[exefs + 0x200 + offset:exefs + 0x200 + offset + size]
            check(f"{name.rstrip(bytes(1)).decode()}: hash", hashlib.sha256(part).digest() ==
                  ncch[exefs + 0x200 - 32 * (i + 1):exefs + 0x200 - 32 * i], f"{size} bytes")
    code = parts[".code"]
    if ex[0x0D] & 1:
        check("compressed code fits the format", len(code) < 1 << 24)
        code = unpack_code(code)
    at, whole = 0, True
    for index, (field, segment) in enumerate(zip((0x10, 0x20, 0x30), load)):
        address, pages, size = struct.unpack_from("<III", ex, field)
        original = elf[segment[1]:segment[1] + segment[4]]
        whole &= address == segment[2] and code[at:at + len(original)] == original
        at += pages * 0x1000
    check("program is the ELF's", whole, f"{len(code)} bytes")

    if args.coop_code:
        check("two-player game code inside", args.coop_code.read_bytes() in code,
              f"{args.coop_code.stat().st_size} bytes")

    icon = parts["icon"]
    check("icon: SMDH, 48x48 and 24x24", icon[:4] == b"SMDH" and len(icon) == 0x36C0)
    title = icon[8 + 0x200:8 + 0x280].decode("utf-16-le").rstrip("\0")
    check("name on the HOME Menu", title != "", title)
    banner = parts["banner"]
    cgfx = unpack_lz11(banner[struct.unpack_from("<I", banner, 8)[0]:]) if banner[:4] == b"CBMD" else b""
    check("banner: CBMD with CGFX", cgfx[:4] == b"CGFX")
    check("banner has sound", banner[struct.unpack_from("<I", banner, 0x84)[0]:][:4] == b"CWAV")
    try:
        import PIL  # noqa: F401
    except ImportError:
        print("       pictures not compared (Pillow is not installed)")
    else:
        check("large icon is " + args.icon.name, same_picture(untile(icon[0x24C0:], 48, 48), args.icon, "RGB", (5, 6, 5)))
        check("banner is " + args.banner.name + ", 256x128 RGBA4444",
              same_picture(untile(cgfx[-256 * 128 * 2:], 256, 128), args.banner, "RGBA", (4, 4, 4, 4)))

    romfs = ncch[struct.unpack_from("<I", ncch, 0x1B0)[0] * 0x200:] if struct.unpack_from("<I", ncch, 0x1B4)[0] else b""
    if args.files:
        files = sorted(p for p in args.files.rglob("*") if p.is_file() and p.name != ".stamp")
        missing = [p.name for p in files if p.read_bytes() not in romfs]
        check("game and DLC files", files and not missing, f"{len(files) - len(missing)} of {len(files)}")
    else:
        check("no game files inside", not romfs)
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
