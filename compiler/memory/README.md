# Guest memory and PPC callback bridge

`GuestMemory` maintains sparse, non-overlapping guest regions and implements
big-endian 8/16/32/64-bit accesses. DOL text, data, and BSS are mapped with
atomic validation.

`ppc_memory_bridge.*` exposes the Stage 5 word load/store callbacks consumed
by generated ARMv6K code. The generated ABI stores a 32-bit context pointer and
32-bit function addresses in `PPCState`. Bind them with
`BindPPCGuestMemory()` from the 32-bit New 3DS process. Binding from a 64-bit
host process fails cleanly without mutating state. The caller must keep the
`GuestMemory` object alive while generated blocks use the callbacks.

`memory_fault` values are 0 (clear), 1 (callback unavailable), and 2
(unmapped/invalid access). Clear the field before a new run and stop dispatch
when it becomes nonzero. This bridge covers DOL-backed RAM only, not MMIO.


DOL BSS may overlap initialized data sections. `GuestMemory::MapDol` preserves those loaded bytes and maps zero-filled BSS only in the uncovered address gaps. BSS overlap with executable text is rejected by the DOL parser.
