# Stage 22 — Extracted Wii CNT content service

This module provides a portable, file-backed content store for the title-content
operations needed by the game's CNT access path. It reads a TMD, maps TMD
content **indices** to content IDs, and opens the corresponding extracted
`<content-id>.app` file. It supports normal (`0x0001`) and optional DLC
(`0x4001`) records. Optional DLC must be explicitly enabled at open time.

## API

`ContentStore::mount(tmd_path, app_directory, expected_title_id)` validates the
TMD signature layout, bounded record table, unique content IDs/indices, and
optional expected title ID. The mount is transactional: a failed remount leaves
the prior mount usable.

`open(index, allow_optional_dlc, &handle)`, `content_size`, `read`, and `close`
provide bounded file operations. Each open also checks that the extracted APP
file size exactly matches the TMD-declared plaintext size. Reads are clipped at
EOF and reject offsets beyond EOF. Handles are invalidated by close/unmount.

## Build and tests

Run `make -C runtime/cnt test`, or `make -C compiler test` to include this module
in the host validation suite.

## Important limits

- This is a CNT-like content-store backend, **not** a drop-in ABI implementation
  of Nintendo's CNT library functions found in the original Wii executable.
- It consumes already-extracted, readable APP files. It does not decrypt WAD
  content, recover title keys, resolve shared-content databases, or verify TMD
  SHA-1 hashes at open time. The prior Stage 21 audit checked hashes for the
  currently extracted DLC files.
- It is not yet connected to the PPC guest syscall/HLE dispatcher or the New 3DS
  application. The archived `app/main.cpp` is still a game-selection shell and
  the archive does not contain a native MM9/MM10 game runtime. This patch makes
  the content service real and host-tested; it does not claim DLC gameplay is
  integrated or bootable.

## Probe the two extracted DLC packages

Build the portable service and probe:

```sh
make -C runtime/cnt all
bash runtime/cnt/run_dlc_probe.sh \
  "$HOME/Downloads/DoubleRock_WAD_Extractor/extracted/PROJECT-DOUBLE-ROCK"
```

The script first mounts each DLC TMD, opens every TMD content index (including
optional `0x4001` content), reads up to 16 bytes, and closes the handle. It then
parses each optional APP as a U8 archive and reports its member count. It checks
TMD title IDs, exact APP file sizes, and the U8 node/data ranges. A successful
probe proves the extracted optional APPs are readable U8 archives; it does not
prove that the original game's CNT calls are intercepted or that DLC gameplay
works.

## Stage 22.2 — U8 member access and guest CNT HLE adapter

`u8_archive.hpp` adds a bounded reader for the U8 archive format found in the
extracted DLC APP payloads. It validates the archive header, node/string tables,
directory nesting, path names, and each file-data range before exposing paths
relative to the archive root.

`cnt_u8_probe` and `run_dlc_probe.sh` can validate the real extracted optional
APPs against the new U8 parser. The shell script runs both the original APP
readability probe and this new U8 parse probe for MM9 and MM10.

`cnt_guest_api.hpp` adds a host-testable adapter for the CNT call sequence used
by the WiiWare tutorial: `CNTInit`, `CNTInitHandle`, `CNTOpen`, `CNTGetLength`,
`CNTRead`, and `CNTClose`. The adapter receives call identity from its caller,
uses PowerPC EABI integer arguments in GPRs r3-r6, and writes results to r3.
It treats `CNTHandle*` and `CNTFileInfo*` as opaque guest addresses; it does not
assume or overwrite undocumented SDK structure layouts. The allocator argument
to `CNTInitHandle` is accepted but unused because this HLE keeps its data in the
host runtime.

The adapter's normalized host-shim behavior is: status 0 on successful init,
open, and close; -1 on those operation failures; `CNTGetLength` returns the
member size (or zero for an unknown file-info pointer); and `CNTRead` returns
the number of bytes copied, clipped at EOF, or -1 on failure. These are the
adapter's defined bridge results, **not a claim that every Nintendo SDK error
code is reproduced**.

### Integration boundary

The provided source bundle contains no title DOL, CNT function entry addresses,
function-hook table, or top-level PPC HLE dispatcher. Consequently this stage
provides the tested call adapter but cannot yet route the original game's
actual CNT function calls to it. The future runtime must identify each CNT
entry point in the target DOL and invoke `GuestCntApi::dispatch` with the
matching `GuestCntCall` value and the live guest GPR array. This stage therefore
does not claim original-binary CNT interception or DLC gameplay integration.

`CNTInitHandle` currently opens and parses the selected APP as a complete U8
archive in host memory (maximum 64 MiB per APP). This matches the U8 DLC payload
profile identified in the Stage 21 inventory, but should be confirmed against
the actual APP content selected by each game's runtime call before enabling it
for arbitrary content indices.

## Stage 22.3B — MM9 WR9E PPC CNT hooks

`cnt_ppc_hook_bridge.hpp` adds an MM9-specific hook profile for seven CNT
function entries confirmed in the WR9E DOL/function map:

| Guest entry | HLE operation |
| --- | --- |
| `0x801E1EB0` | `CNTInit` |
| `0x801E263C` | `CNTInitHandle` |
| `0x801E2648` | `CNTCloseHandle` |
| `0x801E26B4` | `CNTOpen` |
| `0x801E27AC` | `CNTRead` (sequential file-info cursor) |
| `0x801E28C4` | `CNTGetLength` |
| `0x801E28F8` | `CNTClose` |

The bridge sends the live PPC GPR array to `GuestCntApi` and returns to the
caller through LR. MM9's `CNTRead` entry maintains its read cursor in the file
info object and takes the destination and requested size in r4/r5; the MM9
bridge therefore uses `GuestCntCall::ReadSequential` and ignores r6. The
pre-existing generic offset-based `GuestCntCall::Read` remains available for
other ABI profiles. `CNTCloseHandle` removes the host-side content handle and
any remaining file-info mappings associated with it.

This profile is **MM9 WR9E only**. Do not reuse these addresses for MM10. The
bridge is tested with synthetic guest state and guest memory; it is not yet
instantiated by `app/main.cpp`, and the current menu still does not load or
execute the original game DOL. The host `ContentStore` must also be mounted on
the correct title/content set before guest calls are dispatched.

## Stage 22.3C — MM9 U8 directory enumeration

The MM9 WR9E resource-cache builder enumerates the selected CNT/U8 root before
it constructs its filename/offset table. In addition to the file operations
above, the retail path calls three directory operations at these DOL entries:

| Guest entry | HLE operation |
| --- | --- |
| `0x801E2958` | `CNTOpenDir` |
| `0x801E29EC` | `CNTReadDir` |
| `0x801E2A38` | `CNTCloseDir` |

`U8Archive::list_directory` exposes immediate child entries from the parsed
archive. The MM9 bridge returns the retail directory-entry fields at offsets
`+0x08` (type) and `+0x0C` (name pointer): type zero is a file and nonzero is a
directory. Directory names are skipped by the retail caller. For file entries,
the bridge writes a NUL-terminated filename into the guest's MM9 filename table
at `0x80383E70 + 0x2430 + slot * 0x50`, beginning at the current global file
count (`0x80383E70 + 0x2028`). This matches the table layout used by the retail
resource-cache builder and allows repeated/base-plus-DLC enumeration to append
without overwriting earlier names.

The hook uses the same guest handle pointer passed to `CNTInitHandle`, the
directory path (retail passes `"."` for the root), and the guest directory-state pointer. `CNTReadDir`
returns one for an entry and zero at end-of-directory; `CNTCloseDir` returns
nonzero on success, like `DVDCloseDir`. These semantics and the guest structure offsets are MM9
WR9E-specific, not a general Nintendo CNT ABI promise.

The host regression suite covers immediate root and nested listing, directory
versus file entries, the retail filename table pointer, end-of-directory,
close semantics, and PPC hook dispatch. This closes a previously unimplemented
part of MM9's actual content enumeration call path; the next QEMU run must
confirm that the real title's filename/offset table is now populated and that
resource reads stay within their U8 member bounds. It does not by itself prove
P1 boot completion or GX/audio output.
