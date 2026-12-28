# Native PPC runtime bootstrap (Stage 22.3C)

`NativeRuntimeSession` composes the existing DOL parser, guest-memory mapper,
PPC recompiler, translated-block table, target callback binding, and optional
MM9 WR9E CNT HLE bridge.

## Lifecycle

1. For New 3DS, use the host-side AOT packer (`ppc_recompile`) and link its
   `aot_code.S` object into the application's executable `.text` section. The
   assembly input section is explicitly marked `AX`; the 3DS linker places it
   inside the executable `.text` load segment. `OpenNew3dsLinkedExecutableArena`
   accepts only these linker-defined begin/end symbols and performs 32-bit
   range/alignment checks. It does not make a redundant `svcQueryMemory` call
   or alter permissions. `ValidateNew3dsExecutableRange` remains available for
   dynamically supplied ranges and enforces readable+executable, non-writable
   mappings. Ordinary `svcControlMemory` cannot grant execute permission, so
   this target path does not allocate RWX memory or write into `.text`.
2. If needed, run `RecompileDol` first and size the arena with
   `NativeRuntimeSession::RequiredExecutableBytes`.
3. Fill `NativeRuntimeConfig` with `precompiled_executable_storage`, the AOT
   block descriptors, code size, and DOL fingerprint from `aot_blocks.hpp`, then
   call `Prepare`. In AOT mode it parses/maps the DOL and installs read-only block
   metadata without recompiling or writing the linked code section. The writable
   arena fields remain available for host tests or platforms that genuinely
   support writable+executable storage.
4. The MM9 WR9E profile verifies the exact DOL's FNV-1a fingerprint. It uses the
   memory/SDA values recorded in `ports/mm9/mm9.yml`; by default it reserves a
   1 MiB guest stack at the top of the declared 24 MiB RAM window and initializes
   r1, r2, and r13. The default stack is `0x81700000..0x817FFFFF`, with r1 set
   to `0x817FFFE0`.
5. For MM9 WR9E CNT support, set `title_profile` to `Mm9Wr9e`, provide the
   **base game** content store for title ID `0001000157523945`, and set
   `enable_cnt_hooks`. The base DOL calls `CNTInitHandle(2)` while building its
   startup resource table. Do not mount the DLC title (`0001000577523945`) for
   these calls: its content index 2 is a DLC challenge archive, not the base
   expected base archive for startup files such as `font_jp.bin`. The app
   preflights TMD content index 2 as a U8 archive and requires `font_jp.bin`
   before starting the guest; the host QEMU harness performs the same check.
6. Call `Activate` in a 32-bit ARM target process. It binds guest-memory,
   floating-point/paired-single, and exception callbacks atomically into a
   staged PPC state.
7. Call `RunOneBlock` repeatedly from the platform main loop. The caller must
   handle non-success dispatch statuses, pending Wii system calls, and device
   events; this bootstrap does not emulate the Wii OS or devices.
8. Call `Shutdown` before releasing the executable arena or unmounting the
   content store.

## Build and host validation

`make -C compiler clean all test` also builds/tests this module. Alternatively:

```sh
make -C runtime/native clean all test
make -C runtime/native test-mm9
```

`test` runs the synthetic bootstrap tests. `test-mm9` runs a real MM9 WR9E DOL
preparation probe. The probe uses ordinary host storage and does not execute
the generated ARM code; it explicitly prints
`execution=NOT_RUN_HOST_ARENA_NOT_EXECUTABLE`.

For the bundled MM9 DOL, the current recompiler reports 23,688 compiled blocks
out of 23,688 discovered and requires 5,499,600 bytes of ARMv6K translated code.
This code is linked into `.text` by the AOT assembly output. The section is
read-only at runtime; its bytes are not copied or patched after load. This size
does not include PPC guest memory, DOL/BSS storage, stack, content archives, or
other runtime overhead.

## Current limits

This is runtime composition and a bootstrap, not a playable WiiWare runtime.
It does not implement the Wii OS/HOLLY services, IOS IPC, DVD/FS subsystems
outside the extracted base-title CNT path, GX graphics, audio, controller devices,
VI timing, or every hardware/MMIO register. The New 3DS static linked-code-section path is implemented, while the app/main.cpp
launch integration and device-side execution test remain platform work. MM10 needs its own
DOL identity, memory profile, and CNT entry profile.
