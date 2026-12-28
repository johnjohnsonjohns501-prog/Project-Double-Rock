#!/usr/bin/env python3
"""Makes the pictures of a character holding up the other one, from the builder's own game.

    make_carry_poses.py mm10|mm9 <0000000d.app> <result>
    make_carry_poses.py mm9-dlc <00000001.app> <result>

The Wii games have no pictures for carrying. This puts them together from the pictures
they do have: the head, body and legs of standing, walking, jumping and being hit, and
the raised arms and hands from small parts of the others. carry_recipe.txt says which part
goes where; it holds positions only, no picture. Nothing of a game is in this project,
and the result is for the builder's own console only.

Mega Man 10 has the poses and their animations, but painted over: only pixels change.
Mega Man 9 has neither: ten poses and ten animations are added after the game's own.
A longer content also needs its new length in the title's list of contents (.tmd), which
is written beside the result under its own name.
"""
import struct
import sys
from pathlib import Path

FIRST_ID, POSES = 320, 10
# Character pictures -> first carrying pose, as Mega Man 10 numbers them.
CARRY = {320: 29, 321: 29, 322: 33, 323: 29}
CARRY_ANIMATIONS = range(27, 37)


def u32(data, at):
    return struct.unpack_from(">I", data, at)[0]


def u16(data, at):
    return struct.unpack_from(">H", data, at)[0]


class Archive:
    """The game's U8 archive inside its content file."""

    def __init__(self, data):
        self.data = bytearray(data)
        self.at = self.data.find(b"\x55\xaa\x38\x2d")
        if self.at < 0:
            sys.exit("no archive in this file")
        root = self.at + u32(data, self.at + 4)
        count = u32(data, root + 8)
        names = root + 12 * count
        self.nodes = {}
        for i in range(count):
            node = root + 12 * i
            name_at = names + (u32(data, node) & 0xFFFFFF)
            if data[node] == 0:
                self.nodes[bytes(data[name_at:data.index(b"\0", name_at)]).decode()] = node

    def read(self, name):
        node = self.nodes[name]
        start = self.at + u32(self.data, node + 4)
        return bytes(self.data[start:start + u32(self.data, node + 8)])

    def write(self, name, content):
        node = self.nodes[name]
        if len(content) != u32(self.data, node + 8):
            # Longer than before: at the end, where nothing else is.
            self.data += bytes(-(len(self.data) - self.at) % 32)
            struct.pack_into(">II", self.data, node + 4, len(self.data) - self.at, len(content))
            self.data += content
            self.data += bytes(-(len(self.data) - self.at) % 32)
        else:
            start = self.at + u32(self.data, node + 4)
            self.data[start:start + len(content)] = content


def span(data, number):
    """The table has twice the offset of every numbered block."""
    return u32(data, 4 + 4 * number) // 2, u32(data, 8 + 4 * number) // 2


def block(data, number):
    start, end = span(data, number)
    return data[start:end]


def poses(shapes):
    table = 8 + u32(shapes, 8)
    count = u16(shapes, table) // 4
    result = []
    for i in range(count):
        at, pieces = u16(shapes, table + 4 * i), shapes[table + 4 * i + 2]
        result.append([struct.unpack_from(">HBBbb", shapes, table + at + 6 * p) for p in range(pieces)])
    return result


def animations(shapes):
    start = u32(shapes, 4)
    table = start + u32(shapes, start)
    result = []
    for i in range(u16(shapes, table) // 2):
        at, steps = table + u16(shapes, table + 2 * i), []
        while True:
            value = u16(shapes, at)
            steps.append(value)
            at += 2
            if value in (0x00FF, 0x00FE):
                break
        result.append(steps)
    return result


def make_shapes(all_poses, all_animations):
    table, pieces = bytearray(), bytearray()
    for pose in all_poses:
        table += struct.pack(">HBB", len(all_poses) * 4 + len(pieces), len(pose), 0)
        for piece in pose:
            pieces += struct.pack(">HBBbb", *piece)
    first = struct.pack(">I", 4) + table + pieces
    first += bytes(-len(first) % 4)
    offsets, steps = bytearray(), bytearray()
    for animation in all_animations:
        offsets += struct.pack(">H", len(all_animations) * 2 + len(steps))
        steps += struct.pack(">%dH" % len(animation), *animation)
    second = struct.pack(">I", 4) + offsets + steps
    second += bytes(-len(second) % 4)
    return struct.pack(">II", 8, 8 + len(first)) + first + second


def tiles_of(piece):
    return (1 << (piece[1] & 3)) * (1 << (piece[1] >> 3 & 3))


def extend(shapes, pixels, more_shapes, more_pixels, first):
    """The ten poses, their tiles and animations after what is there."""
    head = u32(pixels, 0)
    own_poses, own_animations = poses(shapes), animations(shapes)
    tiles = bytearray(pixels[head:])
    source = more_pixels[u32(more_pixels, 0):]
    placed, base = {}, len(own_poses)
    added = []
    for pose in poses(more_shapes)[first:first + POSES]:
        new = []
        for tile, size, flags, x, y in pose:
            key = (tile, tiles_of((tile, size)))
            if key not in placed:
                placed[key] = len(tiles) // 32
                tiles += source[tile * 32:(tile + key[1]) * 32]
            new.append((placed[key], size, flags, x, y))
        added.append(new)
    for number in CARRY_ANIMATIONS:
        steps = []
        for value in animations(more_shapes)[number]:
            pose = value >> 8
            if value in (0x00FF, 0x00FE):
                steps.append(value)
            elif first <= pose < first + POSES:
                steps.append((base + pose - first) << 8 | value & 0xFF)
            else:  # the flash of a hit, or standing: the same numbers in both games
                steps.append(value)
        own_animations.append(steps)
    if len(own_animations) != CARRY_ANIMATIONS.stop or len(tiles) > 512 * 32:
        sys.exit("this game's characters are not as expected")
    new_head = bytearray(pixels[:head])
    # The count in the header is that of the tiles, times four.
    struct.pack_into(">H", new_head, 4, len(tiles) // 32 * 4)
    return make_shapes(own_poses + added, own_animations), bytes(new_head) + bytes(tiles)


def replace(data, changes):
    """The blocks from FIRST_ID on again, with some of them longer."""
    numbers = []
    n = 0
    while True:
        start, end = span(data, n)
        if not 0 < start <= end <= len(data):
            break
        if end > start:
            numbers.append(n)
        n += 1
    order = sorted((span(data, i) for i in changes))
    result = bytearray(data)
    for start, end in reversed(order):
        number = next(i for i in changes if span(data, i) == (start, end))
        grow = len(changes[number]) - (end - start)
        if grow % 8:
            changes[number] += bytes(8 - grow % 8)
            grow = len(changes[number]) - (end - start)
        result[start:end] = changes[number]
        for i in range(n + 1):
            offset = u32(result, 4 + 4 * i)
            if offset // 2 >= end:
                struct.pack_into(">I", result, 4 + 4 * i, offset + 2 * grow)
    return bytes(result)


def write(archive, source, result):
    Path(result).write_bytes(archive.data)
    number = int(Path(source).stem, 16)
    for tmd in Path(source).parent.glob("*.tmd"):
        data = bytearray(tmd.read_bytes())
        for i in range(u16(data, 0x1DE)):
            at = 0x1E4 + 36 * i
            if u32(data, at) == number:
                struct.pack_into(">Q", data, at + 8, len(archive.data))
        (Path(result).parent / tmd.name).write_bytes(data)


def tiles_wide(size):
    return 1 << (size >> 3 & 3)


def tiles_high(size):
    return 1 << (size & 3)


CANVAS, LEFT, TOP = 64, 32, 48  # a pose is drawn here; its own zero is at LEFT, TOP


def draw(pose, pixels):
    """One pose as rows of colour numbers, 0 where it is clear."""
    head = u32(pixels, 0)
    canvas = [bytearray(CANVAS) for _ in range(CANVAS)]
    for tile, size, _, left, top in reversed(pose):
        for n in range(tiles_wide(size) * tiles_high(size)):
            at = head + (tile + n) * 32
            across, down = n % tiles_wide(size) * 8, n // tiles_wide(size) * 8
            for i, pair in enumerate(pixels[at:at + 32]):
                for half, value in enumerate((pair >> 4, pair & 15)):
                    x, y = LEFT + left + across + i % 4 * 2 + half, TOP + top + down + i // 4
                    if value and 0 <= x < CANVAS and 0 <= y < CANVAS:
                        canvas[y][x] = value
    return canvas


def cut(canvas, pose, pixels):
    """The tiles of a pose from its picture, into place in the game's pixels."""
    head = u32(pixels, 0)
    for tile, size, _, left, top in pose:
        for n in range(tiles_wide(size) * tiles_high(size)):
            across, down = n % tiles_wide(size) * 8, n // tiles_wide(size) * 8
            for i in range(32):
                x, y = LEFT + left + across + i % 4 * 2, TOP + top + down + i // 4
                inside = 0 <= x < CANVAS and 0 <= y < CANVAS
                pixels[head + (tile + n) * 32 + i] = canvas[y][x] << 4 | canvas[y][x + 1] if inside else 0


class Recipe:
    """carry_recipe.txt: of each character its pieces, animations and parts."""

    def __init__(self):
        self.pieces, self.parts, self.animations = {}, {}, {}
        for line in Path(__file__).with_name("carry_recipe.txt").read_text().splitlines():
            words = line.split()
            if not words or words[0] == "#":
                continue
            kind, number, index = words[0], int(words[1]), int(words[2])
            to = getattr(self, kind).setdefault(number, {})
            if kind == "animations":
                to[index] = [int(w, 16) for w in words[3:]]
            else:
                to[index] = [tuple(map(int, w.split(","))) for w in words[3:]]

    def picture(self, number, index, own_poses, pixels, known):
        canvas = [bytearray(CANVAS) for _ in range(CANVAS)]
        for size, x, y, pose, mirrored, from_x, from_y in self.parts[number][index]:
            if pose not in known:
                known[pose] = draw(own_poses[pose], pixels)
            for i in range(size):
                row = known[pose][from_y + i]
                if mirrored:
                    row = row[::-1]
                canvas[y + i][x:x + size] = row[from_x:from_x + size]
        return canvas

    def painted(self, number, shapes, pixels):
        """Mega Man 10: the same block with its ten poses painted again."""
        own, result, known = poses(shapes), bytearray(pixels), {}
        for i in range(POSES):
            cut(self.picture(number, i, own, pixels, known), own[CARRY[number] + i], result)
        return bytes(result)

    def pack(self, number, shapes, pixels):
        """Mega Man 9: shapes and pixels with nothing but the ten poses, for extend()."""
        own, known = poses(shapes), {}
        new = [self.pieces[number][i] for i in range(POSES)]
        count = max(p[0] + tiles_of(p) for pose in new for p in pose)
        tiles = bytearray(struct.pack(">I", 4) + bytes(count * 32))
        for i in range(POSES):
            cut(self.picture(number, i, own, pixels, known), new[i], tiles)
        steps = [self.animations[number].get(i, [0xFF]) for i in range(CARRY_ANIMATIONS.stop)]
        return make_shapes([[]] * CARRY[number] + new, steps), bytes(tiles)


def main():
    if len(sys.argv) != 4 or sys.argv[1] not in ("mm9", "mm10", "mm9-dlc"):
        sys.exit(__doc__)
    game, archive, recipe = sys.argv[1], Archive(Path(sys.argv[2]).read_bytes()), Recipe()
    if game == "mm9-dlc":
        shapes, pixels = archive.read("o180.bin"), archive.read("f180.bin")
        shapes, pixels = extend(shapes, pixels, *recipe.pack(322, shapes, pixels), CARRY[322])
        archive.write("o180.bin", shapes)
        archive.write("f180.bin", pixels)
    else:
        own_pixels, own_shapes = archive.read("obj_fnt.bin"), archive.read("obj_dat.bin")
        new_shapes, new_pixels = {}, {}
        for number in CARRY if game == "mm10" else (320, 321):
            shapes, pixels = block(own_shapes, number), block(own_pixels, number)
            if game == "mm10":
                new_pixels[number] = recipe.painted(number, shapes, pixels)
            else:
                new_shapes[number], new_pixels[number] = extend(
                    shapes, pixels, *recipe.pack(number, shapes, pixels), CARRY[number])
        if new_shapes:
            archive.write("obj_dat.bin", replace(own_shapes, new_shapes))
        archive.write("obj_fnt.bin", replace(own_pixels, new_pixels))
    write(archive, sys.argv[2], sys.argv[3])
    print(f"{game}: carrying poses, made from the game's own pictures, are in {sys.argv[3]}")


if __name__ == "__main__":
    main()
