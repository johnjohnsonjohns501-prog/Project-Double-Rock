# Mega Man 10 — CNT hook profile

**Target:** MM10 WiiWare, title ID `0001000577525845`  
**DOL fingerprint:** FNV-1a 64 `14546A109E60631E`  
**Status:** Static analysis profile; not yet registered in the native runtime.

## High-confidence guest entries

| Guest address | API | Direct call sites | Observed argument contract |
|---|---|---|---|
| `0x801D75D0` | `CNTInit` | `0x8001C99C` | No guest arguments observed; one-time initializer |
| `0x801D7F00` | `CNTInitHandle` | `0x8001CE78`, `0x8001D91C`, `0x8001DC40` | r3 content index, r4 guest handle storage, r5 allocator/context |
| `0x801D7F10` | `CNTCloseHandle` | `0x8001CFC8`, `0x8001DA9C`, `0x8001DDB0`, `0x8001E748` | r3 guest handle pointer |
| `0x801D7F80` | `CNTOpen` | `0x8001DF64`, `0x8001E968` | r3 handle, r4 path, r5 file-info storage |
| `0x801D82C0` | `CNTRead` | `0x8001E134`, `0x8001EC7C` | r3 file-info, r4 destination, r5 requested bytes; sequential cursor |
| `0x801D83E0` | `CNTGetLength` | `0x8001E120`, `0x8001EC64` | r3 file-info |
| `0x801D8410` | `CNTClose` | `0x8001E2F0`, `0x8001EC90` | r3 file-info |

These addresses were resolved by scanning the MM10 DOL's executable sections for linked PowerPC branch instructions and then inspecting the target bodies. The call-site references are direct `bl` references, not guessed offsets.

## Important layout observations

- `CNTHandle` type is inspected at byte offset `+0x24` (decimal 36).
- `CNTFileInfo` type is inspected at byte offset `+0x40` (decimal 64).
- `CNTRead` uses a sequential cursor at `+0x0C` for type 1 and `+0x3C` for type 2.
- `CNTGetLength` returns the length at `+0x08` for type 1 or `+0x34` for type 2.
- `CNTInitHandle` at `0x801D7F00` is a short public wrapper that sets the type flag on the r4 handle storage and branches to common initializer `0x801D7630`.
- `CNTClose` is `0x801D8410`. `0x801D8470` is a distinct handle-related operation and is not assigned a public API name in this profile.

## Deliberately not treated as public hooks

The 13 pointers at guest `0x80332598` form an internal stream-operation dispatch table. They are handlers used inside the stream dispatcher, not 13 public CNT API functions. Registering them as public hooks would be incorrect.

The binary also contains the string `CNTInitHandleTitle(): directory '%s' is not found under '/'`. Its code references exist in title code, but a standalone public entry address has not been established. It remains an unresolved API candidate, not a registered hook.

## Integration boundary

The current `runtime/cnt` module provides the generic TMD-backed content store, U8 parser, guest adapter, and an MM9-only bridge. This file does not implement an MM10 bridge or wire the map into the New 3DS launcher. The next coding step is to add a separate MM10 hook table/bridge and synthetic guest-state tests, using these addresses and the MM10-specific layout above. Keep the MM9 address table untouched.

The generic adapter's return values are host-shim conventions. A title-specific bridge still needs to validate any SDK error-code differences and the auxiliary/Title API behavior before claiming full ABI compatibility.

## Reference

Nintendo's Wii SDK identifies CNT as the title-content API; the WiiWare tutorial illustrates the standard `CNTInitHandle`, `CNTOpen`, `CNTGetLength`, `CNTRead`, and `CNTClose` operation sequence. These references corroborate API names and high-level usage; the exact guest addresses and argument findings in this profile come from the supplied MM10 DOL.

- https://wiibrew.org/wiki/SDK
- https://pokeacer.xyz/wii/pdf/WiiWare%20Tutorial.pdf
