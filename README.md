<div align=center>

<img src="app/icon.png" alt="Remember Me NX" width="20%">

</div>
<h1 align=center>Remember Me — Nintendo Switch port</h1>

An unofficial, native Nintendo Switch port of the Xbox 360 version of **Remember Me** (2013, Dontnod Entertainment /
Capcom). The game's code is statically recompiled to C++ with [ReXGlue](https://github.com/rexglue/rexglue-sdk) and
drawn with a native deko3d renderer. No emulation.

**This repository contains no game files and no code from the game.** You need your own Xbox 360 copy of Remember Me.

---

## Status (December 2026)

| | |
|---|---|
| Playable | every episode (0 to 8) |
| Resolution | handheld 960x540 (battery and charger), docked 1280x720 |
| Speed | 540p: about 28-34 fps on battery, 45-55 fps on the charger. 720p on the charger: 31-37 fps (per episode below; no frame cap) |
| Clocks | battery: stock clocks (the default). Charger: overclocked, CPU 1785 MHz, GPU 921.6 MHz |
| Known problems | frame dips in certain scenes |
| Releases | source only: you build it from your own copy ([Build](#build), [CHANGELOG](CHANGELOG.md)) |

Average fps per episode in handheld mode (played on battery, the same input replayed on the charger; 2026-12-18, version 0.3.0):

| Episode | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|
| Battery, 540p (stock clocks) | 29 | 32-34 | 32 | 32 | 28 | 31 |
| Charger, 540p (overclocked) | 47 | 52-55 | 53 | 51 | 45 | 48 |
| Charger, 720p (overclocked) | 34 | 37 | 34 | 36 | 31 | 37 |

**These are averages** over about 5 minutes or more of play in each episode. On battery at stock clocks, busy gameplay
and fights can sit around 20-25 fps.

---

## What you need

- A Switch with custom firmware that runs homebrew (`.nro`). An overclock tool is recommended.
- Your own Xbox 360 copy of Remember Me, extracted (or as one `.iso`).
- A 64-bit Windows PC to build it: 16 GB of memory or more, about 40 GB free.

## Build

### Easy build

Three steps; the first build takes **two to three hours** on a fast PC (longer on others).

1. **Get it ready.** On the [Releases page](https://github.com/mcmxi/remember-me-nx/releases) download
   "Source code (zip)" and unzip it to a short folder with no spaces, such as `C:\remember-me-nx` (or `git clone`).
   Put your game into its `game` folder ([PUT YOUR GAME HERE.txt](game/PUT%20YOUR%20GAME%20HERE.txt) shows the layout).
2. **Double-click `BUILD.bat`.** It first says which tools are missing, with these links; install them and run it again.

   | Tool | Where | Note |
   |---|---|---|
   | Python 3.10+ | [python.org](https://www.python.org/downloads/) | tick "Add python.exe to PATH"; then `python -m pip install numpy` |
   | Visual Studio 2022 Build Tools | [download](https://visualstudio.microsoft.com/visual-cpp-build-tools/) | tick "Desktop development with C++" |
   | LLVM (Clang) 19+ | [releases](https://github.com/llvm/llvm-project/releases/latest) | the `LLVM-...-win64.exe` installer |
   | devkitPro | [installer](https://github.com/devkitPro/installer/releases) | tick "Switch Development" (devkitA64, libnx, deko3d) |
   | Vulkan SDK | [LunarG](https://vulkan.lunarg.com/sdk/home#windows) | only its shader tools are used |
   | MSYS2 with Clang | [msys2.org](https://www.msys2.org/) | then in its window: `pacman -S --needed mingw-w64-clang-x86_64-clang zstd` |

   It makes the game code, the program and the console's shader file from your copy. Full output goes to
   `build_log.txt`; if it stops, fix what it says and run it again: finished steps are kept.
3. **Copy and start.** Copy everything inside the `SD` folder to the root of your SD card. Then do **not** start it from
   the Album (it needs the full memory): make a forwarder with [Sphaira](https://github.com/NaGaa95/sphaira/releases):
   find the game, press **X**, choose **Install Forwarder**, set **Address Space** to **39-bit**, choose **Create
   Forwarder**. Or hold **R** while starting any installed game and pick it in the homebrew menu.

`BUILD.bat /check` only checks the tools and the game folder.

### Updating

`git pull` (or unzip the newer source over the same folder), run `BUILD.bat` again: only what changed is rebuilt. Then
copy everything inside **`SD_UPDATE`** to the card. It holds only the program and its shaders, so your settings and saves
stay.

**Get told about new versions:** on GitHub, click **Watch** -> **Custom** -> **Releases**.

### By hand (developers)

1. Put the game's `default.xex` at `app/assets/default.xex` (ignored by git; never commit it).
2. `tools\build_host.bat`: builds the host `rexglue` code generator.
3. `powershell -File tools\codegen.ps1`, then `python tools\post_codegen.py`: recompiles the game's code into
   `app\generated` (ignored by git).
4. `tools\build_pc.bat` (PC build, for testing) or `tools\build_switch.bat` (Switch NRO; add
   `CMAKE_EXTRA=-DBANJO_SWITCH_LTO=ON` for the faster LTO build). These scripts name the maintainer's tool folders;
   `tools/easy_build/easy_build.py` has the same commands for any PC, shader steps included.

## On the SD card

```text
/switch/remember-me-nx/
  remember-me-nx.nro      the program
  remember_me_nx.toml     settings (made once from dist/switch/remember-me-nx/, then yours)
  deko3d_shaders.bin      the game's shaders compiled for the console, made on your PC (needed: without them it stutters badly)
  deko3d_shaders.bin.idx  its index
  pipeline_list.bin       which shaders are drawn how; the console adds to it
  game_root/              the files of your copy (default.xex and ExampleGame/)
  remember_me_nx/         your saves, made by the game
```

The build **hard-links** `SD\...\game_root` to your files in `game` (no second 6 GB on the PC; on a drive that cannot,
it copies).

`shaders/pipeline_list.bin` in this repository is the recipe for the shader file: the hashes of the shaders, the render
states and vertex layouts they are drawn with (720p and 540p). It holds no shader code and no game data; the shaders
themselves come from your copy.

To test any episode, see [`saves/`](saves/README.md): a finished-game save with every episode unlocked.

---

## In-game settings menu

Hold **Plus + Minus** together to open it, at any time in the game (the game keeps running behind it).

![The settings menu over the game](docs/images/settings_menu.jpg)

| Button | Does |
|---|---|
| Up / Down | choose a setting |
| Left / Right | change it |
| L / R | switch tabs |
| Plus | close the menu (changes are saved to `remember_me_nx.toml`) |

The line under the list explains the chosen setting. Settings marked **\*** (Language, 4-core mode) take effect the next
time the game starts; the resolutions change when the menu closes; everything else at once.

**Tabs:** **Settings**; **Achievements** (the game's 50, with what you have unlocked); **P1 to P4 Controls** (remap any
button, per player).

| Setting | Choices (default first) |
|---|---|
| Handheld resolution | 540p, 480p, 720p |
| Docked resolution | 720p, 480p, 540p |
| Show FPS | On, Off: the live fps counter in the top-left corner |
| Show Profiler | Off, On: CPU, GPU and frame pacing windows |
| Character Shadows / Environment Shadows | On, Off |
| Capture Frame Diag | for developers: logs one frame |
| Language | System (the console's language), or any of the game's twelve |
| Framerate cap | Off, 30 fps, 60 fps |
| Rumble | On, Off |
| SMAA / MSAA | Off, or extra edge smoothing (costs speed; MSAA 4x about 9 % lower fps) |
| 4-core mode | On (leave it on: off is much slower) |
| Xbox button layout | On: face buttons by position, as on an Xbox pad (the bottom button is A). Off: by letter |
| Joy-Con sideways / sideways stick | On, Off: a single Joy-Con is held sideways, one per player |
| Menu buttons | the buttons that open this menu: Plus + Minus, or five other sets |
| Menu colour / Menu font / Background opacity | the menu's look (Green, Roboto, 80 %) |

![The rest of the settings](docs/images/settings_menu_2.jpg)

**Controls:** each Xbox 360 button and the Switch button that presses it. "Default (B)" is the built-in choice; Left /
Right picks another button. The last row resets that player's buttons.

![Player 1's controls](docs/images/controls_menu.jpg)

## Resolution: 540p handheld, 720p docked

With the sample `remember_me_nx.toml`, the game renders at **540p (960x540) in handheld mode** and **720p (1280x720)
docked**. 540p is faster; the whole frame is 540p, HUD and menus included, so text is a bit softer (still readable).

**In the game:** [the settings menu](#in-game-settings-menu), **Handheld resolution** / **Docked resolution**. The change
applies when the menu closes.

**Or in the file:** the handheld line in `remember_me_nx.toml` is

```toml
banjo_renut_render_height_handheld = 540
```

Put a `#` in front of it (or set it to 720) for 720p in handheld. Docked has its own line,
`banjo_renut_render_height_docked` (720 when it is not set).

- In the heaviest scenes the CPU is the limit, so a lower resolution helps less there.
- Not tested: 480p, and 540p docked.

---
## Credits

- **Dontnod Entertainment and Capcom**: creators of *Remember Me* (2013). This is an unofficial fan port with no
  affiliation.
- **[BanhMi93P](https://github.com/BanhMi93P)**: the Asura's Wrath port (`asura-nx`), the Unreal Engine 3 port this one
  started from.
- **[StevensND](https://github.com/StevensND)**: [Gears-NX](https://github.com/StevensND/Gears-NX) (real occlusion
  queries and guest-thread core placement were copied from it) and `nfsmw-nx` (the SDK's Switch layer, the profiling
  tools).
- **[NebadasSwifty](https://github.com/nebadasSwifty/masseffect-nx)**: `masseffect-nx`, the structure of `app/` and
  many fixes.
- **[ChanseyIsTheBest](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base)**: `renut_nx_ultimate_base` and its
  sibling Xbox 360 ports.
- **[Tom Clay](https://github.com/rexglue/rexglue-sdk)**: the ReXGlue SDK, built on **[Xenia](https://xenia.jp)**.
- **[masterspike52](https://github.com/masterspike52/reNut)**: reNut's Direct3D-level renderer.
- **[hedge-dev](https://github.com/hedge-dev/XenosRecomp)**: XenosRecomp; **[renderbag](https://github.com/renderbag/plume)**:
  plume; **[fincs](https://github.com/devkitPro/deko3d)**: deko3d and uam; **[devkitPro](https://devkitpro.org) and
  [switchbrew](https://github.com/switchbrew/libnx)**: devkitA64 and libnx.
- The ports' notes of [VasilkovND](https://github.com/VasilkovND) (Dead Space 1-3, Gears of War 2, Max Payne 3, Dante's
  Inferno) were read for ideas.
- Every other project and library: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

---

## Legal

No affiliation with Capcom, Dontnod Entertainment, Microsoft or Nintendo. "Remember Me" is a trademark of its owners.
This repository contains no assets or program code from the original game; you must provide your own legally obtained
copy of the Xbox 360 game. Running homebrew requires custom firmware: proceed at your own risk.

Source code is under the GPL-3.0 license ([LICENSE](LICENSE)); the SDK keeps its BSD-3-Clause license and the other
parts their own licenses ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
