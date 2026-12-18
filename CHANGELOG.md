# Changelog

Releases are source only: you build the game from your own copy (README, "Easy build").

## 0.3.0 (2026-12-18)

- **Faster in busy scenes:** things hidden behind walls are no longer drawn. The game asks the GPU what is hidden, as
  it does on the Xbox 360; answers that come too late are taken from the same box's recent results (Mass Effect NX's
  method). About a quarter fewer draws in Ryujinx; on a console, Episode 1's Main Street runs at about 26 fps in
  handheld on battery (540p, stock clocks, no frame cap; 6 replayed runs of the same route, 25.8-26.2).
- **No frame cap** by default; `frame_cap = "30"` in the toml caps it at 30 fps where the game runs faster.
- **Audio:** the sound engine may use the fourth CPU core, so it falls behind less when the game is busy.
- **Speed:** many render-thread and memory savings ported from Gears-NX (draw setup, copies, locks, tail calls), and
  faster CRT `memcpy`/`memset`.
- The shipped `remember_me_nx.toml` now carries every setting the console tests used; SMAA is off by default
  (it did not run on any frame).
- **Build:** shader conversion survives the occasional compiler crash and resumes where it stopped.
- **For developers:** controller input can be recorded and replayed from boot (`input_record`, `input_play`), and a
  replay can be steered back onto a recorded camera path (`input_play_steer`), for repeatable benchmarks on a console.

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
