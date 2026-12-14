# Test saves

## `100-percent/`: every episode unlocked

A finished game (Episode 8, 100 %), so testers can jump straight to any episode with **Load episode** instead of playing
through from the start. It was made from a PC (Steam) save with `tools/rm_save.py convert` and holds only game progress
(no account, profile or console data). `B13EBABEBABEBABE` is the port's built-in profile ID, the same for everyone.

### Install

1. **Back up your own save first.** This replaces save slot 1. Copy `/switch/remember-me-nx/remember_me_nx/` off the
   SD card if you have one.
2. Copy the folder `100-percent/remember_me_nx/` into `/switch/remember-me-nx/`, so you get:

   ```
   /switch/remember-me-nx/remember_me_nx/B13EBABEBABEBABE/4343082F/00000001/RememberMeSave0/Checkpoint
   /switch/remember-me-nx/remember_me_nx/B13EBABEBABEBABE/4343082F/00000001/RememberMeSave0/Options
   /switch/remember-me-nx/remember_me_nx/B13EBABEBABEBABE/4343082F/Headers/00000001/RememberMeSave0.header
   ```

   (Ryujinx: the same path under its `sdcard` folder.)
3. Start the game, pick slot 1 ("Episode 8, 100%"). The main menu now has **Continue story** and **Load episode**.
   **Load episode** lists Episode 0 to Episode 8.

Loading an episode rewrites the slot with that episode's start, so copy the files again to get back to 100 %.

When you report a problem from a loaded episode, say which episode in the issue.

## Converting your own Steam save

The PC (Steam) game's save is two files, `checkpoint.sav` and `options.sav`. Convert both (not tested with saves other
than the one above):

```
python tools/rm_save.py convert checkpoint.sav Checkpoint
python tools/rm_save.py convert options.sav Options
```

and put `Checkpoint` and `Options` in the `RememberMeSave0` folder above (keep the `.header` file from `100-percent/`).
`python tools/rm_save.py dump <file> --be` prints a converted file's contents.
