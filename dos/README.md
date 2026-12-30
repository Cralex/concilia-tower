# ConciliaTower for DOS

A 32-bit protected-mode DOS build of ConciliaTower. It runs from plain DOS or
DOSBox-X, with no Windows installed.

As with the main project, no game assets are included and no builds are
provided. You need your own `SIMTOWER.EXE`, which is read for art, sound and
text; see [SUPPORTED-BUILDS.md](../docs/SUPPORTED-BUILDS.md).

## Build

On macOS or Linux, with `make`, `curl` and `unzip`:

```sh
cd dos
./get-toolchain.sh   # DJGPP GCC 12.2 and the CWSDPMI stub, into dos/toolchain
make -j4             # produces build/TOWER.EXE
```

On Apple silicon the prebuilt compiler needs Rosetta.

## Run

Put `TOWER.EXE`, your `SIMTOWER.EXE` and `dosbox-x.conf` in one folder, then:

```sh
dosbox-x -conf dosbox-x.conf
```

If you have only the compressed `SIMTOWER.EX_` from the CD, expand it in DOS:

```
TOWER --expand SIMTOWER.EX_ SIMTOWER.EXE
```

| Command | Effect |
|---|---|
| `TOWER -640`, `-800`, `-1024`, `-1280` | Screen width (default 1024) |
| `TOWER MYTOWER.TDT` | Open an original SimTower save |
| `set CT_LOG=LOG.TXT` | Write the game log, with frame rates on exit |

### webЯcade and DOSBox Pure

To play in a browser with [webЯcade](https://www.webrcade.com), or in RetroArch
with DOSBox Pure, zip these four files with no enclosing folder: `TOWER.EXE`,
your `SIMTOWER.EXE`, and `DOS.YML` and `PLAY.BAT` from `webrcade/`. `DOS.YML`
raises the emulated memory from 16 MB to 64 MB, which the game needs, and starts
it without the menu. After saving with F5, open webЯcade's pause screen before
closing the page: that is when it stores the save.

Differences from the desktop version:

- F5 saves to `TOWER.SAV`; the previous three saves are `TOWER.SV1` to `.SV3`.
  F9 loads.
- In the quit prompt, Enter saves and quits, and N quits without saving.
- `.SAV` files are not interchangeable with other builds. Use `.TDT` export.

## Requirements

- Pentium-class CPU and about 64 MB of RAM
- VESA 2.0 with a linear framebuffer and a 15-bit or deeper mode
- Mouse driver
- Optional: Sound Blaster 2.0 or later, configured through `BLASTER`

Tested in DOSBox-X only, not yet on real hardware. On an Apple silicon Mac, a
new tower ran at about 58 fps at 800x600, and a large five-star tower at about
17 fps with the simulation at about 94% of normal speed. When drawing falls
behind, frames are skipped so the simulation can keep up.

## How it works

`platform/` implements the part of the SDL2 and SDL_ttf API that the game uses:

- `dos_sdl.c`: software renderer, VESA output, int 33h mouse, BIOS keyboard,
  frame pacing and text
- `dos_audio.c`: Sound Blaster auto-init DMA, polled from the main loop
- `font_data.h`: Liberation Sans, pre-rendered by `tools/mkfont.py` and covered
  by the SIL Open Font License in [web/fonts/LICENSE](../web/fonts/LICENSE)

To regenerate the fonts (needs `freetype-py`):

```sh
python3 tools/mkfont.py ../web/fonts > platform/font_data.h
```

Changes in `src/` only affect the DOS build, with two exceptions. `sprites.c`
looks up palette colours from a table when decoding bitmaps, with identical
results. In `people.c`, maid
dispatch now skips floors with no dirty rooms. Simulation state was identical
with and without it on all three towers in `tests/fixtures`, over 8,000 ticks each.

Two things to avoid here: `__dpmi_yield()` waits up to 55 ms under CWSDPMI, and
`repe cmps`/`scas` are very slow in DOSBox-X. `rep movs`/`stos` are fast.
