# Double Rock DOL image reader

This is the first host-side input stage for the New Nintendo 3DS compiler
pipeline. It reads the standard big-endian 0x100-byte DOL header and validates
section file ranges, guest address ranges, inter-section overlap, invalid BSS/text
overlap (while allowing BSS to span initialized data sections), and the entry point before any later loader or translator consumes metadata.

It does not extract or decrypt WAD content and does not modify a DOL. Give it a
locally available, already-extracted DOL file.

## Build and self-test

```sh
make -C compiler/dol
make -C compiler/dol test
```

## Inspect a local DOL

```sh
compiler/dol/build/dol_inspect /path/to/main.dol
compiler/dol/build/dol_inspect --json /path/to/main.dol
```

Exit status is 0 for a structurally valid DOL, 1 for an invalid/unreadable file,
and 2 for command-line usage errors.

The tests construct synthetic DOL byte arrays and need no game data.
