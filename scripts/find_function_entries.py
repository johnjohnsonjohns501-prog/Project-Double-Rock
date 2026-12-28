#!/usr/bin/env python3
"""List likely function entries of a Wii DOL that has no symbol map.

Threads, callbacks and virtual functions are reached only through pointers, so
following direct calls misses them. In compiled code the next function starts
after an instruction that never falls through (blr, b, bctr, rfi) and optional
zero padding, unless a branch leads there: then it is the middle of a function.
Bytes that do not decode as code up to the next such instruction are data.

usage: find_function_entries.py game.dol [--check symbols.txt | --verify aot_blocks.hpp]
--verify fails when a function found here has no translated block.
"""
import re
import struct
import sys


def sections(data):
    h = struct.unpack(">54I", data[:216])
    for i in range(18):
        if h[36 + i]:
            yield i < 7, h[18 + i], data[h[i]:h[i] + h[36 + i]]


def entries(data):
    text = [(a, struct.unpack(">%dI" % (len(d) // 4), d[:len(d) // 4 * 4]))
            for is_text, a, d in sections(data) if is_text]

    def inside(address):
        return address % 4 == 0 and any(
            a <= address < a + 4 * len(w) and w[(address - a) // 4] for a, w in text)

    ends = (0x4E800020, 0x4E800420, 0x4C000064)

    def is_code(address):
        for a, w in text:
            if a <= address < a + 4 * len(w):
                for word in w[(address - a) // 4:]:
                    if word & 0xFC000002 == 0x48000002:  # absolute branch: a vector stub
                        return False
                    if word >> 26 in (0, 1, 5, 6, 9, 22, 30, 57, 58, 61, 62):
                        return False
                    if word >> 26 == 18 or word in ends:
                        return True
        return False

    found, after, targets = set(), set(), set()
    for base, words in text:
        after_end = True
        high = {}
        for i, w in enumerate(words):
            here = base + 4 * i
            if w == 0:
                continue
            op = w >> 26
            if after_end:
                after.add(here)
            if op == 16:
                targets.add(here + (w & 0xFFFC) - ((w & 0x8000) << 1))
            if op == 18 and not w & 1:
                targets.add(here + (w & 0x03FFFFFC) - ((w & 0x02000000) << 1))
            after_end = (op == 18 and not w & 1) or w in ends
            if op == 18 and w & 1:  # bl
                offset = w & 0x03FFFFFC
                offset -= (offset & 0x02000000) << 1
                if inside(here + offset):
                    found.add(here + offset)
            # lis rX,hi ... addi rY,rX,lo that forms a code address
            rd, ra, low = w >> 21 & 31, w >> 16 & 31, (w & 0x7FFF) - (w & 0x8000)
            if op == 15 and ra == 0:
                high[rd] = (w & 0xFFFF) << 16
            elif op == 14 and ra in high and inside(high[ra] + low):
                found.add(high[ra] + low)
    for is_text, _, d in sections(data):  # code pointers in data
        if not is_text:
            for (w,) in struct.iter_unpack(">I", d[:len(d) // 4 * 4]):
                if inside(w):
                    found.add(w)
    return {a for a in found | (after - targets) if is_code(a)}


if __name__ == "__main__":
    result = entries(open(sys.argv[1], "rb").read())
    if len(sys.argv) > 3 and sys.argv[2] == "--check":
        known = {int(m, 16) for m in re.findall(
            r"= \.(?:init|text):(0x[0-9A-Fa-f]+);.*type:function", open(sys.argv[3]).read())}
        print("known %d, found %d, missed %d" % (len(known), len(result), len(known - result)))
        print(" ".join("%08X" % a for a in sorted(known - result)[:20]))
    elif len(sys.argv) > 3 and sys.argv[2] == "--verify":
        starts = {int(m, 16) for m in re.findall(
            r"^ *\{0x([0-9A-Fa-f]{8})u, 0x", open(sys.argv[3]).read(), re.M)}
        missing = sorted(result - starts)
        if missing:
            sys.exit("%d functions have no translated block: %s" % (
                len(missing), " ".join("%08X" % a for a in missing[:20])))
    else:
        print("\n".join("0x%08X" % a for a in sorted(result)))
