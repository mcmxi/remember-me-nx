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
| Playable | Episode 1, from the start through the Metro area, tested on a console (handheld) and in Ryujinx |
| Speed | about 30 fps on average in Episode 1, with drops to about 14 fps in the heaviest moments (1 % lows) |
| Clocks used for those numbers | overclocked: CPU 1785 MHz, GPU 921.6 MHz. At stock clocks it is slower |
| Known problems | occasional audio crackle (about 0.2 % of audio blocks late); later episodes not tested yet |
| Releases | none yet: build from source |

Work in progress, in the order planned: real occlusion queries (in; results still arrive late, being fixed), the audio
thread's core placement, then GPU savings from the other UE3 ports' settings.

If you are working on Remember Me for the Switch too, please open an issue or a pull request here instead of starting
over.

---

## What you need

- A Switch with custom firmware that runs homebrew (`.nro`). An overclock tool is recommended.
- Your own Xbox 360 copy of Remember Me: its `default.xex` and its game files.
- To build: Windows, Python 3, LLVM/Clang and the Visual Studio Build Tools (host tools and the PC build), and
  [devkitPro](https://devkitpro.org) with devkitA64, libnx and deko3d (the Switch build).

## Build

1. Put the game's `default.xex` at `app/assets/default.xex` (ignored by git; never commit it).
2. `tools\build_host.bat`: builds the host `rexglue` code generator.
3. `powershell -File tools\codegen.ps1`, then `python tools\post_codegen.py`: recompiles the game's code into
   `app\generated` (ignored by git).
4. `tools\build_pc.bat` (PC build, for testing) or `tools\build_switch.bat` (Switch NRO; add
   `CMAKE_EXTRA=-DBANJO_SWITCH_LTO=ON` for the faster LTO build).

## On the SD card

Folder `/switch/remember-me-nx/`:

| File | What it is |
|---|---|
| `renut.nro` | the build |
| `remember_me_nx.toml` | settings (start from `dist/switch/remember-me-nx/remember_me_nx.toml`) |
| `game_root/` | the game's files from your copy |
| `deko3d_shaders.bin` + `.idx` | precompiled shaders, made from your copy's shaders (optional; without them shaders are compiled while playing, which stutters) |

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
