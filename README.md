<div align=center>

<img src="app/icon.png" alt="Remember Me NX" width="20%">

</div>
<h1 align=center>Remember Me — Nintendo Switch port (work in progress)</h1>

An unofficial, native Nintendo Switch port of the Xbox 360 version of **Remember Me** (2013, Dontnod Entertainment /
Capcom).

It is not an emulator. The PowerPC code of the game's `default.xex` is statically recompiled to C++ with
[ReXGlue](https://github.com/rexglue/rexglue-sdk) and compiled natively for ARM64. The game's Direct3D 9 calls are drawn
by a native deko3d renderer (Renut, from the Unreal Engine 3 ports listed under Credits) instead of emulating the
Xbox 360 GPU.

**This repository contains no game files and no code from the game.** You need your own Xbox 360 copy of Remember Me.

---

## Status (December 2026)

| | |
|---|---|
| Playable | almost the whole game: every episode (0 to 8) starts and plays (Ryujinx runs of each episode from the save in [`saves/`](saves/README.md); Episode 1 also on a console) |
| Speed | about 30 fps on average in Episode 1, with drops to about 14 fps in the heaviest moments (1 % lows) |
| Clocks used for those numbers | overclocked: CPU 1785 MHz, GPU 921.6 MHz. At stock clocks it is slower |
| Known problems | occasional audio crackle (about 0.2 % of audio blocks late); not every episode played to the end yet |
| Releases | source only: you build it from your own copy ([Easy build](#easy-build), [CHANGELOG](CHANGELOG.md)) |

Work in progress, in the order planned: real occlusion queries (in; results still arrive late, being fixed), the audio
thread's core placement, then GPU savings from the other UE3 ports' settings.

If you are working on Remember Me for the Switch too, please open an issue or a pull request here instead of starting
over.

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

## Resolution: 540p handheld, 720p docked

With the sample `remember_me_nx.toml`, the game renders at **540p (960x540) in handheld mode** and **720p (1280x720)
docked**. 540p is faster; the whole frame is 540p, HUD and menus included, so text is a bit softer (still readable).

**In the game:** open the settings menu with **Plus + Minus**; on the Settings tab, **Handheld resolution** and **Docked
resolution** take 480p / 540p / 720p (D-pad Left / Right). The change applies when the menu closes (Plus) and is saved in
`remember_me_nx.toml`.

**Or in the file:** the handheld line in `remember_me_nx.toml` is

```toml
banjo_renut_render_height_handheld = 540
```

Put a `#` in front of it (or set it to 720) for 720p in handheld. Docked has its own line,
`banjo_renut_render_height_docked` (720 when it is not set).

- Console, handheld, overclocked, 2026-12-14: menus about 30 fps at 720p -> about 50 fps at 540p. Episode 2 at 540p:
  mostly 15-27 fps; in the heaviest spots the CPU side is the limit, so a lower resolution does not help there.
- 540p uses its own shader variants; the shader file `BUILD.bat` makes holds them too.
- Not tested: 480p, and 540p docked.
- Builds from before 2026-12-14 also need `banjo_renut_smaa_after_ps = ""` (in the sample file): without it, their
  540p fell back to 720p after a few frames.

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
