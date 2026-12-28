# PPC control flow, IR, ARMv6K code generation, and DOL block compiler

This module reads big-endian PPC instructions from DOL text sections, discovers reachable basic blocks from the DOL entry point, tracks direct calls, splits caller continuations at linked branches, and compiles a supported instruction subset to ARMv6K ARM-state code.

## Build and test

```sh
make -C compiler/ppc clean all test
```

## Control-flow report

```sh
compiler/ppc/build/ppc_analyze /path/to/main.dol
compiler/ppc/build/ppc_analyze /path/to/main.dol --entry 0x80004000
```

## Recompile reachable DOL blocks

```sh
compiler/ppc/build/ppc_recompile /path/to/main.dol out/mm9
cat out/mm9/recomp_report.txt
```

The driver writes `code.bin`, `blocks.tsv`, and `recomp_report.txt`. It follows statically known direct call targets. It also recognizes one bounded local switch-table idiom: `lis` / `slwi` / `addi` / `lwzx` / `mtctr` / `bctr` (or `bctrl`). It reads candidate entries only from file-backed, non-executable DOL sections, accepts aligned targets inside executable text and within 0x1000 bytes of the dispatch block, and stops after at most 256 entries per table. The global discovered-indirect-target budget defaults to 8192. Accepted targets are queued as basic-block entries and included in the static block table. The report records resolved tables, discovered targets, unresolved indirect dispatches, and whether the target budget was reached.

This is deliberately conservative rather than general jump-table recovery. Other indirect calls/branches, pointer tables with different instruction sequences, tables outside the local span, and computed targets not represented in file-backed DOL data remain unresolved and exit through the runtime dispatcher. Blocks containing unsupported PPC instructions are listed as failed in the report. A report with no discovered block failures is not proof that every dynamic code path has been found.

`code.bin` is a stream of ARM-state block bodies; it is not a bootable 3DSX and does not contain a New 3DS runtime. The runtime still must place code at the addresses expected by the block table, maintain instruction cache, initialize the PPC state and guest memory callbacks, and run a bounded dispatch loop.

## Current limits

The PPC subset is incomplete. Indexed word operations (`lwzx`, `lwzux`, `stwx`, `stwux`) and `rlwimi` are now included, and D-form/indexed byte/halfword operations (`lbz`, `lbzu`, `stb`, `stbu`, `lhz`, `lhzu`, `sth`, `sthu`, `lbzx`, `lbzux`, `stbx`, `stbux`, `lhzx`, `lhzux`, `sthx`, `sthux`) are included; `rlwnm`, general jump-table recovery beyond the one bounded idiom above, full CR/SPR/XER semantics, system-call/HLE handling, exceptions, floating-point/paired-single support, and many other instruction families remain unsupported. GX/PICA rendering, audio, and game-specific runtime integration are also not finished.

See `compiler/STAGE8_REPORT.md` for exact implementation and validation scope.


Stage 20.1 PVR write compatibility
---------------------------------
The recompiler recognizes `mtspr 287,RS` (PVR write). On the Broadway/750-class
processor, a supervisor-state write to the read-only PVR is ignored; a
problem-state access raises a Program exception. The generated block therefore
checks MSR[PR], continues without modifying guest state in supervisor mode,
and invokes the Program-exception callback in problem state. The runtime must
bind all exception callbacks before executing translated blocks.


## Stage 22.3A — guest function hook dispatch

`guest_function_hooks.hpp` provides a runtime-owned table of exact guest PPC
function-entry addresses. `DispatchOneBlock` optionally consults this table
before translated-block lookup. A matching callback receives the live `PPCState`
and opaque context, can implement a host HLE routine, and must set `state.pc`
to a new 4-byte-aligned guest address (normally the saved LR for a returning
PPC EABI function). Callback failures are reported distinctly from translation
lookup failures. Unmatched PCs continue through the original block dispatcher.

This is infrastructure only: no MM9 or MM10 CNT function addresses are
registered. Never populate a title hook map from guessed addresses or from a
string cross-reference alone. The uploaded Stage 22.3 source snapshot contains
MM9's DOL but no MM10 DOL, and the available CNT string evidence does not yet
prove the addresses and ABI of all six CNT functions. The New 3DS application
entry point also remains the game-selection shell; this work does not create a
bootable guest runtime or enable DLC gameplay.

## New 3DS AOT code section (Stage 22.3D)

A normal New 3DS homebrew process must not assume it can allocate writable+
executable memory at runtime. `svcControlMemory` rejects `MEMPERM_EXECUTE`, and
`svcControlProcessMemory` is not a general current-process JIT permission API.
The current target path therefore links precompiled ARMv6K blocks into the
application's executable `.text` section instead of writing code into a heap
buffer.

After compiling `ppc_recompile`, run:

```sh
compiler/ppc/build/ppc_recompile game/base/mm9-game.dol build/mm9-aot
```

For a complete DOL, the output directory now contains `code.bin`,
`aot_code.S`, `aot_blocks.hpp`, and `aot_manifest.txt`. From that directory,
assemble `aot_code.S` with devkitARM's `arm-none-eabi-gcc -c aot_code.S -o
aot_code.o`; link `aot_code.o` into the 3DS application. The assembly places the
blob in an AX `.text.double_rock_aot` section and aligns its start to 4 KiB.

At runtime, use `OpenNew3dsLinkedExecutableArena` on the generated begin/end
symbols. It checks the current process mapping is readable+executable and not
writable. Populate `NativeRuntimeConfig::precompiled_*` from `aot_blocks.hpp`;
`NativeRuntimeSession::Prepare` verifies the DOL fingerprint and registers
metadata without modifying the linked bytes. Host tests cover the immutable
precompiled path, descriptor overlap checks, and W^X validation. A real New 3DS
link/load/execute test is still required before claiming console execution.
