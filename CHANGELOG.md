# Changelog

Releases are source only: you build the game from your own copy (README, "Easy build").

## 0.2.0 (2026-12-14)

First versioned release.

- **Easy build:** `BUILD.bat` checks your PC and your game folder, builds everything and makes an `SD` folder to
  copy to the card. A `game` folder takes your extracted copy (or a single `.iso`).
- **Shaders:** the console's shader file is compiled on your PC from your game files and the shipped list of what the
  game draws (`shaders/pipeline_list.bin`, 720p and 540p), so it does not stutter compiling them while you play.
- **Releases:** `tools/make_release.ps1` publishes a source-only GitHub release.
- The program on the card is now `remember-me-nx.nro`.
- **Playable:** every episode (0 to 8) starts and plays in Ryujinx; Episode 1 also on a console. A 100 % test save and
  a save converter are in `saves/`.
- **540p in handheld, 720p docked** by default; both can be changed in the in-game menu (Plus + Minus).
- **Audio:** fixed the combat noise caused by invalid numbers in the sound code (an occasional crackle remains).
- **Speed:** the official 460.8 MHz handheld GPU profile is on; render-thread savings taken from the Gears-NX and
  other sibling ports.
- **Build:** the optimisation passes run in about 19 minutes instead of 46, and a build that lost them now fails
  instead of producing a slow program.
- **Fixed:** scrambled textures in Ryujinx, lit surfaces too dark with deko3d, overexposed picture.
