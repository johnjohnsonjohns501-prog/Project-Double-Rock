# Help make it faster, and co-op better

These two games were never made for this console, and they run on it, with two players. The
next step is full speed, and **you can be the one who gets it there**. You do not need to
understand the whole project: one function, one test or one good report is real help.

Not a programmer? Play your own build and tell us what happens. Two consoles, an internet game
between two homes, and full stages are what we have tested least.

## Where it stands

New 3DS XL, Mega Man 10, Endless Attack, builds before V1. Full speed is 60.

| | Pictures a second |
|---|---|
| Two players, one console | 33-34 |
| Two consoles | 17-19, with about half of the time spent waiting for the partner |

V1 runs about 25% less game code per step there. Nobody has measured it on a console yet:
**the first speed log of V1 is a contribution by itself.**

## Measure first

Leave the game normally, and it adds to `sdmc:/3ds/double-rock/mm9-speed.txt` or
`mm10-speed.txt`. Each line is ten seconds of play; the first line explains the columns.

| What you see | What limits the speed |
|---|---|
| Translated code high | The game's own code, on the main core. This was the limit in our logs |
| Drawing or showing high | Graphics, which has a core of its own |
| Waiting for the partner high | The connection, or the other console is slower. The line `connection:` says whether the partner waited too |

Compare the same stage for the same time, before and after. An emulator on a PC tells you
whether it works, not how fast a 3DS is.

## Ideas for more speed

Starting points, not promises. Easier ones first.

1. **Replace a busy game function with native code.** This has helped most so far. In
   `runtime/native/src/native_runtime.cpp`, `DrawLines`, `LoadPaletteRows` and
   `DispatchMoveLoop` are examples to copy. A new address also has to be in
   `kMm9Addresses` or `kMm10Addresses` and in `scripts/no_link_mm9.txt` or `no_link_mm10.txt`;
   then run `setup.py` again so the game is translated anew.
2. **Find what is busy** in stages we did not study. Most work went into Endless Attack.
   Commando Man's sandstorm in Mega Man 10 is a good hard case.
3. **Better translated code.** `compiler/ppc/src/armv6k_codegen.cpp`: fewer loads and stores
   of Wii registers, better handling of flags, longer blocks. A gain here helps everything.
4. **Cheaper memory access.** `compiler/memory`: the Wii is big endian, so values are swapped.
5. **Better order of code.** `scripts/layout/` puts busy blocks side by side for the
   processor's cache. A list made from more stages may do better.

## Ideas for better co-op

Both consoles run the whole game and exchange only buttons, so the slower one sets the pace.
More speed on one console is therefore also better co-op.

1. **Less waiting.** `Adapt()` in `runtime/net/src/coop_link.cpp` picks how many steps the
   buttons are sent ahead. More hides a slow connection but makes the controls feel later.
2. **Try what we have not:** Time Attack and Challenges with two consoles, long sessions, and
   an internet game between two homes.
3. **Reconnecting** after a short loss of Wi-Fi.
4. **More routers.** Some do not let two consoles connect directly. Ideas that need no paid
   server are very welcome (`runtime/net/src/world_parties.cpp`).
5. **Better CARRY pictures:** `tools/make_carry_poses.py` and `tools/carry_recipe.txt`.

## Rules that keep it honest

- **Real speed only.** Do not count pictures twice, and do not remove effects, enemies or
  sounds to get a higher number.
- **Both consoles must compute the same.** Anything that changes the game's memory has to do
  so equally on both, or the game ends with a difference. If it changes how the two
  work together, raise `kVersion` in `coop_link.hpp`.
- **Never risk a save.**
- **No game files,** and no built `.cia` or `.3dsx`, in issues or pull requests.

## Send it

1. Fork the project and make a branch.
2. Change one thing at a time.
3. Run `scripts/run_tests.sh`. It needs no game and no console.
4. Open a pull request: what you changed, which game and stage, and the numbers before and
   after. No console? Say so, and somebody who has one can measure it.

Something did not work out? Open an issue and tell us anyway: it saves the next person the
time. Small, unfinished and first-ever contributions are welcome. Thank you for helping!
