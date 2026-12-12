NIGHTFALL loader
================

Double-click Loader.bat.

What it does, in order:
  1. Requests administrator rights (the app manifest requires it).
  2. Adds Microsoft Defender exclusions for the repo, this folder and the build
     temp folder. Without that, Defender deletes the freshly built exe as
     Trojan:Win32/Sabsik.EN.B!ml (a false positive on the self-updating binary).
  3. Stops any running NIGHTFALL.
  4. Builds Release x64 with MSBuild into this folder's "app" directory.
  5. Copies the binary into the repo, so it sits next to configs, splash assets
     and the offsets.json that the offsets daemon updates.
  6. Starts the offsets daemon if it is not already running.
  7. Launches NIGHTFALL.

Files:
  Loader.bat   - double-click this
  Loader.ps1   - the actual build + launch logic
  app\         - build output (NIGHTFALL.exe, pdb)

Repo: C:\Users\Aminh\Documents\Standardprojekt\nightfall

If the build fails, the loader falls back to the last known good binary
(NIGHTFALL.exe in the repo root or NIGHTFALL-1.7.4-released.exe).

Menu key: Insert
If automation does nothing, close the menu: all input features pause while the
menu is open, and "Require Game Focus" means Roblox must be the focused window.
