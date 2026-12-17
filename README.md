# Industry Giant Recomp

An unofficial static recompilation of **Industry Giant** (JoWooD, 1997) for modern Windows.
The game's x86 code is translated to C and compiled into a new native program. A new display
layer runs it at modern resolutions with a properly scaled, sharp UI, and bugs of the
original are fixed.

**This repository contains no part of the game.** You need your own copy of Industry Giant
(the Steam release). The launcher turns it into the recompiled game on your PC.

## Original vs. recomp

The original draws the game at the desktop's size. With Windows display scaling it is blown up
blurrily by Windows; without it, the toolbar and dialogs are tiny on a 4K screen. The recomp
picks a game screen 1080 pixels tall in your monitor's shape and scales the whole game
sharply to fill it: 2x on a 4K monitor, 1.33x on 1440p.

![The toolbar in the original and the recomp](docs/images/compare_ui.jpg)

![A dialog in the original and the recomp](docs/images/compare_dialog.jpg)

A bug fix: in shops, a newly chosen product used to show only after opening Statistics or
leaving the shop.

![The shop product bug before and after the fix](docs/images/fix_shop.jpg)

Full screenshots at 3840x2160: [original](docs/images/original_4k.jpg) · [recomp](docs/images/recomp_4k.jpg)

## Features

- **Modern resolutions, chosen automatically.** At startup the game gets a screen 1080 pixels
  tall in your monitor's shape (1920x1080 on 16:9, 2560x1080 on 21:9), shown full screen at
  the monitor's own resolution. No desktop mode change, any Windows display scaling.
- **The whole UI scaled**: map, toolbar, dialogs and text boxes, by whole numbers where
  possible (4K: 2x) and with **sharp scaling** in between (1440p: 1.33x): every game pixel stays
  a crisp block, only the seams between them are blended.
- The mouse stays on the game's monitor while the game is in front (Alt+Tab lets it go).
- **Fixes**: the shop product display bug above. The Steam release's 2018 compatibility
  update (music from WAV files, tutorial pictures, the 4:3 main menu) is kept.

Settings in `game\recomp.ini` (all optional):

| Setting | Meaning |
|---|---|
| `[display] Resolution=1440` | another game screen height (0 = automatic, 1080 tall) |
| `[display] Scaling=nearest` | plain pixel scaling instead of sharp scaling |
| `[input] LockCursor=0` | let the mouse leave the game's monitor |

## Install (players)

1. Download `IndustryGiantRecomp-<version>-win.zip` from
   [Releases](https://github.com/twitchplayskh/IndustryGiantRecomp/releases) and unpack it anywhere.
2. Start **Industry Giant Recomp.exe**.
3. It finds your Steam install (or press **Browse**), checks the game version, then
   **Build & Play** makes the recompiled game. That takes a few minutes, once.
   Afterwards the button just says **Play**.

The release bundles everything the build needs (Python with capstone and pefile, and the
32-bit part of the llvm-mingw Clang toolchain). Your game folder is only read by the launcher:
the game is built into the `game` folder next to it. The game itself keeps its saves in its
own folder, as before. The launcher offers new releases itself.

## Building from source

Requirements: Windows 10/11, Python 3.11+ with `pip install capstone pefile`, and
[llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (`clang` on PATH), plus your own
`giant.exe` (Steam release, SHA-256 in `tools/game.sha256`).

```powershell
python tools/launcher.py                                     # the launcher window
python tools/build.py --game "C:\...\Industry Giant"          # or just build
```

or from Git Bash: `sh build.sh` (lift, compile and link), `sh relink.sh` (runtime changes only).
The scripts find the game through `IG_GAME_DIR`, else the folder saved by the launcher.
Run the result with the game folder as its working directory.

Making a release: `python tools/make_release.py --release dist\IndustryGiantRecomp-1.0.0-win --zip dist\IndustryGiantRecomp-1.0.0-win.zip`.

## How it works

| Path | Role |
|---|---|
| `lifter/` | Disassembles `giant.exe` (Capstone), finds functions and jump tables, and writes C for each function into `gen/`. It also reads the import table of the 2018 update's added code. |
| `runtime/` | Hand-written C: CPU state and helpers, loader and dispatch, the HLE layer for the Windows imports, the display layer (`display.c`) and game fixes (`fixes.c`) |
| `tools/` | Launcher, build script, updater, release script, test helpers |

The original code never runs natively: its image is mapped for data only and every function
runs as compiled C. Single functions are replaced with native code (`OVERRIDE(0xADDR)` in
`runtime/`) where the game is changed or fixed. More: [docs/TECHNICAL.md](docs/TECHNICAL.md).

## Legal

Industry Giant is the property of its respective owners. This project is not affiliated with
or endorsed by them, and distributes no game code or data: everything made from the game is
created locally from your own copy. Buy the game on Steam.
