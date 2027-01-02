NIGHTFALL loader
================

Double-click Loader.bat in this folder (tools/desktop-loader). The loader is
path-relative: it derives the repo root from its own location, so it works
from any clone of the repo - there is no hardcoded repo path to edit.

What it does, in order:
  1. Requests administrator rights (the app manifest requires it).
  2. Stops any running NIGHTFALL.
  3. Git sync: fetch + fast-forward pull of the current branch (--ff-only).
     If the tree has uncommitted changes or the branch diverged, it logs a
     warning and continues with the local copy. It never forces or resets.
  4. Exe (exactly one launchable copy: the repo-root NIGHTFALL.exe): if it
     already exists it is kept and used as-is - a newer local build is never
     downgraded by a Release download, and SelfUpdate fetches newer builds
     on launch. Only when no repo-root exe exists does it download the
     latest Release NIGHTFALL.exe straight to the repo root (via gh release
     download, or a direct releases/latest/download URL using the origin
     remote slug or the canonical pathscrossways-cloud/NIGHTFALL repo when
     the tree has no .git, e.g. a downloaded ZIP). Downloads are validated
     as a PE executable before replacing NIGHTFALL.exe. Only if that also
     fails does it build Release x64 from source (MSBuild discovered via
     vswhere / common VS2022 paths) into a temp staging folder, copy the
     exe to the repo root, and delete the staged copy. A stale
     source\build\NIGHTFALL.exe from a dev build is removed before launch.
  5. (No mirroring: the repo-root exe already sits next to configs, splash
     assets and the offsets.json that the offsets daemon updates.)
  6. Starts the offsets daemon if it is not already running (it dumps fresh
     offsets for new Roblox client versions into this same repo).
  7. Launches NIGHTFALL. Normally WITHOUT --no-update, so the built-in
     self-updater can fetch a newer GitHub Release build on startup. The
     only exception: if this run just downloaded the latest Release asset,
     --no-update is passed to avoid doing the same swap twice.

No Defender exclusions are added by the loader. If antivirus deletes a
freshly built/downloaded exe, exclude the repo folder manually.

Files:
  Loader.bat   - double-click this
  Loader.ps1   - the actual sync + launch logic (PS 5.1)
  (loader log: %TEMP%\nightfall-loader.log)

Keep shortcuts pointing at this repo copy of Loader.bat. A copied Loader.ps1
(e.g. on the Desktop) is a stale snapshot and will not see loader updates.

Menu key: Insert
If automation does nothing, close the menu: all input features pause while the
menu is open, and "Require Game Focus" means Roblox must be the focused window.
