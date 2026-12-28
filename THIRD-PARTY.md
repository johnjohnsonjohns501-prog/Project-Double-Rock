# Third-party work

The MIT License in `LICENSE` covers this project's own code only. It gives no
rights to anything below, nor to the games, their names, characters or artwork,
which belong to Capcom.

## In the source

| What | Where | Terms |
|---|---|---|
| Function names and addresses from the [Mega Man 9 decompilation](https://github.com/arceuss/mm9decomp) | `ports/mm9/function_map.txt` | CC0 1.0 |

## Linked into the applications (from devkitPro, not in the source)

| What | Terms |
|---|---|
| [libctru](https://github.com/devkitPro/libctru), [citro3d](https://github.com/devkitPro/citro3d) | zlib License |
| newlib | several permissive licences |
| libgcc, libstdc++ | GPL 3 with the GCC Runtime Library Exception |

## Build tools (downloaded and built by `scripts/build_release.sh`, not included)

| What | Terms |
|---|---|
| [makerom](https://github.com/3DSGuy/Project_CTR), 3DSGuy, applestash, jakcron | MIT |
| [bannertool](https://github.com/carstene1ns/3ds-bannertool), Steveice10, carstene1ns | MIT |

makerom adds its built-in "Homebrew" start logo to the CIA files.

## Used as documentation only

3dbrew, WiiBrew, libogc, Luma3DS and the Dolphin emulator were consulted for
facts about the hardware and system software. No code was copied from them.

## Artwork

`packaging/icon-*.png` and `packaging/banner-*.png` were drawn for this project
by `packaging/make_art.py`; `packaging/banner.wav` is a synthesized sound.

The cover pictures used for the CIA icon and banner are **not** part of the
source and not covered by its licence. They show Capcom's characters. Whoever
builds CIAs supplies them locally in `newcovers/`; without them the project's
own plain artwork is used. Anyone passing on CIA files with covers is
responsible for having permission to do so.

- **Monocypher 4.0.2** (Loup Vaillant and others): encryption for the list of parties, in
  `runtime/net/third_party/monocypher`, unchanged. BSD-2-Clause or CC0-1.0.
