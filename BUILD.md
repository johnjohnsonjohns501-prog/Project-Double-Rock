# Building, step by step

## Linux

1. Install the tools:

       Ubuntu/Debian: sudo apt install -y podman git build-essential cmake python3
       Fedora:        sudo dnf install podman git make gcc-c++ cmake python3
       Arch:          sudo pacman -S --needed podman git base-devel cmake python

2. Get the source: green **Code** button, **Download ZIP**, unpack it. Use a folder without
   spaces in its name. Open a terminal there.
3. Check your files, then build:

       python3 setup.py mm10 --check <game folder> <DLC folder>
       python3 setup.py mm10 <game folder> <DLC folder>

   Without devkitPro on the PC, the official container
   `docker.io/devkitpro/devkitarm:20260610` is downloaded once (about 1-2 GB). makerom and
   bannertool are built from their source at fixed versions.
4. The result is in `release/v1/`. Install the `.cia` with FBI.

## Windows (not tried by us)

1. In PowerShell as administrator: `wsl --install -d Ubuntu`, then restart.
2. Open Ubuntu and follow the Linux steps. Your drive C: is `/mnt/c` there. Unpack the source
   inside Ubuntu, for example in `~/double-rock`, not on `/mnt/c`.

## With devkitPro installed

With `DEVKITPRO` and `DEVKITARM` set and the package `3ds-dev`, no container is used.

## Your own cover (optional)

`python3 tools/pick_cover.py` (needs Python Pillow) before `setup.py`. It takes any picture.

## The steps behind setup.py

| Step | Script |
|---|---|
| Check the game and DLC, put them into `romfs/` | `setup.py` |
| Translate the game code into `build/` | `scripts/build_coop_aot_mm9.sh`, `scripts/build_coop_aot.sh` |
| makerom and bannertool | `scripts/build_release.sh --tools` |
| Carrying pictures, application, CIA, final checks | `scripts/build_coop_full.sh` |

After changing the application only the last one is needed.

## When something fails

| Message | What to do |
|---|---|
| `no title metadata`, `no DLC of ...` | A folder is wrong, or it has no `.tmd`. The DLC is needed. |
| `missing or damaged game files` | Incomplete or still encrypted. Use the contents of an installed title. |
| `another version of the game` | Only the North American WiiWare versions work. |
| `devkitARM is not installed` | Install podman or docker. |
| `cannot download` | The first build needs the internet. |
