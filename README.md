# Project Double Rock

Mega Man 9 and Mega Man 10 (the WiiWare versions) as native homebrew for the
**New Nintendo 3DS**, with a two-player mode the originals never had.

A fan project, not affiliated with or endorsed by Capcom or Nintendo. Mega Man is a
trademark of Capcom.

**No game is included: no WAD, no DOL, no game files, no pictures or sounds from them.**
This is the source. You build the application on a PC from **your own copy of the game and
its DLC**. Both are needed. Please do not ask for games or post them.

**Want to make it faster or improve co-op? [Start here](CONTRIBUTING.md).**

## Both games are in here

| | Mega Man 9 | Mega Man 10 |
|---|---|---|
| Build with | `python3 setup.py mm9 ...` | `python3 setup.py mm10 ...` |
| You get | `release/v1/mm9/mm9-v1.cia` | `release/v1/mm10/mm10-v1.cia` |
| Characters | Mega Man, Proto Man | Mega Man, Proto Man, Bass |
| Two players, touch screen, CARRY | yes | yes |

The two share one source: the same download builds both. What belongs to one game only is in
`ports/mm9`, `ports/mm10`, `app/aot_mm9.cpp` and `app/aot_mm10.cpp`.

**Download the source:** [Releases](../../releases). There are no ready-made `.cia` files, because
they would contain the games.

## Two players

- On one console, by local wireless, on the same Wi-Fi, or over the internet
- Parties: one player opens a party, the other one picks it from the list
- Mega Man, Proto Man and Bass (Mega Man 10); Mega Man and Proto Man (Mega Man 9)
- Each player has their own weapons, energy and colours, on the touch screen
- CARRY: lift your partner and throw them

Online, the two consoles connect directly, so the other player's console gets your
internet address. The game never shows it and sends it encrypted, but somebody with the
right tools could find it. Some routers do not let such a connection through.

## Build it

You need:

- A **New** Nintendo 3DS, New 3DS XL or New 2DS XL with current Luma3DS, FBI, and
  `sdmc:/3ds/dspfirm.cdc` for sound (made on your console by the DSP1 homebrew)
- A Linux PC, or Windows with WSL 2 ([steps for both](BUILD.md))
- Your own game **and** DLC, North American WiiWare versions, as decrypted contents: a
  `.tmd` and `.app` files. After installing your own WADs in the Dolphin emulator they are in
  its NAND folder:

| | Game folder | DLC folder |
|---|---|---|
| Mega Man 9 | `Wii/title/00010001/57523945/content` | `Wii/title/00010005/77523945/content` |
| Mega Man 10 | `Wii/title/00010001/57525845/content` | `Wii/title/00010005/77525845/content` |

Then one command for each game:

    python3 setup.py mm9  <game folder> <DLC folder>
    python3 setup.py mm10 <game folder> <DLC folder>

It checks every file, translates the game code, makes the carrying pictures and builds
`release/v1/mm9/mm9-v1.cia` or `release/v1/mm10/mm10-v1.cia` (and a `.3dsx`). Copy the `.cia` to the SD card and install it with
FBI. Add `--check` to only check your files.

**The finished `.cia` contains your game. It is for you only: do not share it.**

### The carrying pictures

The Wii games have no pictures of a character holding up the other one. Setup makes them from
the pictures in your own game: normal bodies, with raised arms put together from other poses.
You need nothing else. `tools/carry_recipe.txt` holds only positions, no pictures.

## Controls

The games see a Wii Remote held sideways:

| New 3DS | Wii Remote |
|---|---|
| D-Pad or Circle Pad | D-Pad |
| A or Y | 2 |
| B or X | 1 |
| Start | + |
| ZL or ZR | - |

Touch screen: weapons, CARRY, and LEAVE (tap twice).

## State

V1. Tried on a PC and in an emulator with two linked consoles; earlier builds were played on
real consoles. **V1 itself has not been measured on one yet.** Known problems are in [KNOWN_ISSUES.md](KNOWN_ISSUES.md).

## How it works

The games' PowerPC code is translated to ARM code on your PC, ahead of time. On the console
a small custom runtime stands in for the parts of the Wii the games use. With two consoles,
both run the whole game and exchange only buttons. More: [ARCHITECTURE.md](ARCHITECTURE.md).

## Help wanted: more speed, better co-op

It runs, two can play, and there is a lot left to win. **You can help**, also without writing
code: play your own build, send your speed log, try co-op with a friend.
[CONTRIBUTING.md](CONTRIBUTING.md) shows what limits the speed today, where to start in the
code, and which ideas nobody has tried yet. First-time contributors are welcome.

**Never attach game files, a built `.cia` or `.3dsx`, or the folders `romfs` and `build`.** For a bug,
say which game, console and Luma3DS version, and what you did and saw.

## Credits

- **Double Rock Team:** project, direction and testing on the console
- **ChatGPT (OpenAI)** and **Claude (Anthropic):** much of the code, tests and documentation
- devkitPro (devkitARM, libctru, citro3d, picasso), 3DSGuy and jakcron (makerom), Steveice10 and
  carstene1ns (bannertool), arceuss (Mega Man 9 decompilation), Loup Vaillant (Monocypher), and the
  documentation of 3dbrew, WiiBrew, Luma3DS, libogc and the Dolphin emulator

[MIT License](LICENSE) for the project's own code. [Third-party work](THIRD-PARTY.md).
[Changelog](CHANGELOG.md).
