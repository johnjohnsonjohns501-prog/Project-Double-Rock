# Architecture

    PC                                          New 3DS
    your game (.app, .tmd)                      app/            start, threads, screen
      └ setup.py                                  ├ runtime/native   Wii session, hooks, block dispatch
          └ compiler/ppc  PowerPC → ARMv6K        ├ runtime/ios      files, saves, devices, DLC
              └ code.bin ── in the app ─────────► ├ runtime/cnt      WiiWare content archives
                                                  ├ runtime/gx       graphics commands → PICA200
                                                  ├ runtime/audio    AX sound mixer → NDSP
                                                  └ compiler/memory  Wii memory and hardware registers

## Translating the game (PC)

- `compiler/dol` reads the game's executable.
- `compiler/ppc` finds all code that can be reached and translates it block by
  block: `ppc_control_flow` → `ppc_ir` → `armv6k_codegen`; `recompiler` joins
  blocks with direct jumps ("linked").
- Functions reached only through pointers are found by
  `scripts/find_function_entries.py` and `ports/mm9/function_map.txt`.
- `scripts/no_link_*.txt` lists the addresses the runtime replaces or watches.
  Blocks there are always entered through the dispatcher.
- The output `game.drcode` is described in
  `compiler/ppc/include/double_rock/game_code_file.hpp`.

## Running it (console)

- `app/game_code_loader.cpp` reads `game.drcode` into page-aligned memory, checks
  it, and makes it executable and read-only with `svcControlProcessMemory`.
- `runtime/native/src/native_runtime.cpp` runs blocks, delivers interrupts and
  replaces some game functions with native code. The addresses for each game
  are in `kMm9Addresses` and `kMm10Addresses`.
- `compiler/memory` is the Wii's memory map, big endian as on the Wii.
- Guest time follows the clock but is limited per block, so that a slow console
  slows the game instead of starving it with interrupts.

## Graphics

`gx_fifo` and `gx_stream_scanner` read the Wii's graphics commands, `gx_vertex`,
`gx_texture` and `gx_pass` convert them, and `app/gx_pass_c3d.cpp` draws them
with citro3d. `gx_efb` is the software renderer, kept as reference and fallback.

## Sound

`wii_dsp_ax_hle` does the work of the Wii's sound processor program (AX):
decoding, resampling and mixing voices. `ndsp_pcm_output` hands the result to the
3DS DSP through NDSP.

## When the picture stops

The game, the drawing and the watch over both run on threads of their own.

- `watchWorker` (`app/main.cpp`) reads the touch screen and draws the lower
  screen without help from the game or its graphics. RECOVER GAME and its own
  finding that pictures are lost both set a request.
- `recoverGame` carries it out on the game's thread, between two pieces of game
  code: drawing rests, the graphics chip and everything made for it is set up
  anew, sound is restarted. The game's processor state and memory stay as they are.
- `GxPassC3d::WaitForChip` gives up after 1.5 seconds. If the chip is late twice
  in a row, the software renderer takes over.
- `NativeRuntimeSession::TryGxRestart` agrees with the drawing thread on a place
  to go on from after an error in the graphics commands.
- After the HOME Menu or sleep, `returnToGame` does the same as `recoverGame`,
  once the libraries have restored their part.

## Building

`setup.py` and the three scripts it calls put the builder's own game, DLC and translated
code into the application. Such a build contains the game and must not be passed on.

## Two players

- `runtime/native/src/mega_coop.cpp`: player 2 as a second character of the game's own, with
  weapons, colours, rooms for pictures, and CARRY.
- `runtime/net`: `coop_link` exchanges buttons step by step and compares checksums,
  `coop_session` begins and ends stages, `party` is the party of two, `world_parties` the list.
- `app/uds_transport.cpp`: local wireless. `app/net_worker.cpp`: the network's own thread.

## Tests

`scripts/run_tests.sh` runs the tests of all modules on the PC. They do not need
the game.
