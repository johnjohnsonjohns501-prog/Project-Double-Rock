#!/usr/bin/env python3
"""Verify the checked-in MM10 title profile against the supplied DOL/TMD/APPs."""
from __future__ import annotations

import hashlib
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROFILE_DIR = Path(__file__).resolve().parent
DOL_PATH = ROOT / "game/base/mm10-game.dol"
TMD_PATH = ROOT / "game/dlc/mm10/0001000577525845.tmd"
APP_DIR = ROOT / "game/dlc/mm10"
HOOKS_PATH = PROFILE_DIR / "cnt_hook_map.json"
FUNCTION_MAP_PATH = PROFILE_DIR / "function_map.txt"

EXPECTED_DOL_SIZE = 3_486_176
EXPECTED_DOL_SHA256 = "93f83931e926afcf97032d2c49077a745bbb5df702a4c7f7cdfc5bb4b4072101"
EXPECTED_DOL_FNV1A64 = 0x14546A109E60631E
EXPECTED_ENTRY = 0x80004050
EXPECTED_TITLE_ID = 0x0001000577525845
EXPECTED_TMD_SHA256 = "d4399e9e439d9e108c31668c4581918bf66d043280729fbb85d4fe7e4d517eca"
EXPECTED_CALLS = {
    0x801D75D0: {0x8001C99C},
    0x801D7F00: {0x8001CE78, 0x8001D91C, 0x8001DC40},
    0x801D7F10: {0x8001CFC8, 0x8001DA9C, 0x8001DDB0, 0x8001E748},
    0x801D7F80: {0x8001DF64, 0x8001E968},
    0x801D82C0: {0x8001E134, 0x8001EC7C},
    0x801D83E0: {0x8001E120, 0x8001EC64},
    0x801D8410: {0x8001E2F0, 0x8001EC90},
}


def fail(message: str) -> None:
    raise RuntimeError(message)


def fnv1a64(data: bytes) -> int:
    value = 0xCBF29CE484222325
    for byte in data:
        value = ((value ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return value


def dol_segments(data: bytes):
    if len(data) < 0x100:
        fail("DOL header is truncated")
    text_offsets = struct.unpack_from(">7I", data, 0x00)
    data_offsets = struct.unpack_from(">11I", data, 0x1C)
    text_addresses = struct.unpack_from(">7I", data, 0x48)
    data_addresses = struct.unpack_from(">11I", data, 0x64)
    text_sizes = struct.unpack_from(">7I", data, 0x90)
    data_sizes = struct.unpack_from(">11I", data, 0xAC)
    segments = []
    for kind, offsets, addresses, sizes in (
        ("text", text_offsets, text_addresses, text_sizes),
        ("data", data_offsets, data_addresses, data_sizes),
    ):
        for file_off, guest_addr, size in zip(offsets, addresses, sizes):
            if not guest_addr or not size:
                continue
            if file_off + size > len(data):
                fail(f"DOL {kind} segment exceeds file at offset 0x{file_off:X}")
            segments.append((kind, guest_addr, size, file_off))
    return segments


def is_executable(address: int, segments) -> bool:
    return any(kind == "text" and base <= address < base + size for kind, base, size, _ in segments)


def direct_branch_xrefs(data: bytes, segments, target: int) -> set[int]:
    refs: set[int] = set()
    for kind, base, size, file_off in segments:
        if kind != "text":
            continue
        for off in range(file_off, file_off + size - 3, 4):
            instruction = struct.unpack_from(">I", data, off)[0]
            if instruction >> 26 != 18 or not (instruction & 1):
                continue
            displacement = instruction & 0x03FFFFFC
            if displacement & 0x02000000:
                displacement -= 0x04000000
            pc = base + off - file_off
            destination = displacement if (instruction & 2) else ((pc + displacement) & 0xFFFFFFFF)
            if destination == target:
                refs.add(pc)
    return refs


def verify_dol():
    data = DOL_PATH.read_bytes()
    if len(data) != EXPECTED_DOL_SIZE:
        fail(f"DOL size mismatch: got {len(data)}, expected {EXPECTED_DOL_SIZE}")
    sha256 = hashlib.sha256(data).hexdigest()
    if sha256 != EXPECTED_DOL_SHA256:
        fail(f"DOL SHA-256 mismatch: {sha256}")
    fingerprint = fnv1a64(data)
    if fingerprint != EXPECTED_DOL_FNV1A64:
        fail(f"DOL FNV-1a fingerprint mismatch: {fingerprint:016X}")
    entry = struct.unpack_from(">I", data, 0xE0)[0]
    if entry != EXPECTED_ENTRY:
        fail(f"DOL entry mismatch: 0x{entry:08X}")
    segments = dol_segments(data)
    print(f"[PASS] MM10 DOL identity, size, SHA-256, FNV-1a, and entry 0x{entry:08X}")
    return data, segments


def verify_tmd():
    tmd = TMD_PATH.read_bytes()
    sha256 = hashlib.sha256(tmd).hexdigest()
    if sha256 != EXPECTED_TMD_SHA256:
        fail(f"TMD SHA-256 mismatch: {sha256}")
    if len(tmd) < 0x140 or struct.unpack_from(">I", tmd, 0)[0] != 0x00010001:
        fail("Unexpected TMD signature type/layout")
    payload = 0x140
    title_id = struct.unpack_from(">Q", tmd, payload + 0x4C)[0]
    count = struct.unpack_from(">H", tmd, payload + 0x9E)[0]
    if title_id != EXPECTED_TITLE_ID:
        fail(f"TMD title ID mismatch: {title_id:016X}")
    if count != 6:
        fail(f"TMD content count mismatch: {count}")
    seen = set()
    for i in range(count):
        off = payload + 0xA4 + i * 0x24
        if off + 0x24 > len(tmd):
            fail(f"TMD record {i} is truncated")
        content_id, index, content_type = struct.unpack_from(">IHH", tmd, off)
        size = struct.unpack_from(">Q", tmd, off + 8)[0]
        expected_sha1 = tmd[off + 16:off + 36].hex()
        if index in seen:
            fail(f"Duplicate TMD content index {index}")
        seen.add(index)
        app_path = APP_DIR / f"{content_id:08x}.app"
        if not app_path.is_file():
            fail(f"Missing APP for TMD index {index}: {app_path.name}")
        app_data = app_path.read_bytes()
        if len(app_data) != size:
            fail(f"APP size mismatch at index {index}: got {len(app_data)}, expected {size}")
        actual_sha1 = hashlib.sha1(app_data).hexdigest()
        if actual_sha1 != expected_sha1:
            fail(f"APP SHA-1 mismatch at index {index}: {actual_sha1}")
        expected_type = 0x0001 if index == 0 else 0x4001
        if content_type != expected_type:
            fail(f"Unexpected content type at index {index}: 0x{content_type:04X}")
    print(f"[PASS] MM10 TMD title ID and all {count} APP sizes/SHA-1 values")


def verify_hook_map(data: bytes, segments):
    hooks = json.loads(HOOKS_PATH.read_text())
    if hooks.get("title_id") != f"{EXPECTED_TITLE_ID:016X}":
        fail("CNT hook map title ID does not match MM10")
    if hooks.get("dol_fingerprint_fnv1a64") != f"{EXPECTED_DOL_FNV1A64:016X}":
        fail("CNT hook map DOL fingerprint does not match MM10")
    entries = hooks.get("entries", [])
    addresses = {int(item["address"], 16): item for item in entries}
    if set(addresses) != set(EXPECTED_CALLS):
        fail("CNT hook map entry set differs from the verified seven-entry profile")
    for address, expected_refs in EXPECTED_CALLS.items():
        if not is_executable(address, segments):
            fail(f"CNT hook target is not in a DOL text segment: 0x{address:08X}")
        actual_refs = direct_branch_xrefs(data, segments, address)
        missing = expected_refs - actual_refs
        if missing:
            fail(f"Missing direct call xrefs to 0x{address:08X}: " + ", ".join(hex(x) for x in sorted(missing)))
        print(f"[PASS] {addresses[address]['name']} @ 0x{address:08X}: {len(actual_refs)} direct call site(s), expected references present")

    function_map = FUNCTION_MAP_PATH.read_text()
    for item in entries:
        needle = f"{item['address']} {item['name']}"
        if needle.lower() not in function_map.lower():
            fail(f"Function map is missing {needle}")
    print("[PASS] MM10 function map and CNT hook JSON agree")


def main() -> int:
    try:
        data, segments = verify_dol()
        verify_tmd()
        verify_hook_map(data, segments)
    except (OSError, ValueError, KeyError, struct.error, RuntimeError, json.JSONDecodeError) as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1
    print("MM10 profile verification passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
