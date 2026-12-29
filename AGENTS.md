# NIGHTFALL — permanent operating rules

These rules are standing orders for every session. They encode how NIGHTFALL
ships and how it stays alive across Roblox updates.

## Single source of truth: GitHub

- Repository: `github.com/pathscrossways-cloud/nightfall` (`main`), remote
  `https://github.com/pathscrossways-cloud/NIGHTFALL.git`.
- Code lives in `source/claudeai`. Offsets live at repo root and per client
  version in `version-<hash>/offsets.json`. Release manifest is `version.json`.
- Every working change is committed to `main` and pushed. No long-lived local
  work trees, no orphaned builds sitting only on one machine.

## The player binary is the repo-root `NIGHTFALL.exe`

- Players (and the desktop loader) run `NIGHTFALL.exe` from the repo root.
  That exe self-updates on launch unless `--no-update` is passed:
  1. fetches `version.json` from `raw.githubusercontent.com/.../main/version.json`
  2. compares `latest` against compiled `kAppVersion` (`UpdateConfig.hpp`)
  3. if newer, downloads `releases/latest/download/NIGHTFALL.exe`, swaps, restarts.
- `source/build/NIGHTFALL.exe` is a local build output only (gitignored). It is
  for testing, never the distribution.
- Do not launch a local build with `--no-update` and call it shipped.

## Releasing code (every fix, every time)

1. Edit `source/claudeai`.
2. Build Release x64 with MSBuild
   (`source\claudeai.sln /p:Configuration=Release /p:Platform=x64`), clean warnings.
3. Bump `kAppVersion` in `source/claudeai/src/Offsets/UpdateConfig.hpp` and
   `latest` + `notes` in `version.json` (or use `tools/release.ps1 -Version X.Y.Z`).
4. Commit everything (`source/...`, `version.json`, docs), tag `vX.Y.Z`,
   push `main` and the tag.
5. CI (`.github/workflows/release.yml`) builds and publishes the GitHub Release
   with `NIGHTFALL.exe`, `offsets.json`, `version.json`, config.
6. Verify the release asset exists (`gh release view vX.Y.Z`). Running clients
   on older versions pick it up on next launch. Optionally refresh the local
   root `NIGHTFALL.exe` from the published release asset so the machine here
   has the new binary immediately.

## Roblox updates / offsets (automatic)

- Roblox client updates change `version-<hash>`. Offsets must be re-dumped from
  the **live running client** — never copy old offsets into a new version
  folder.
- Daemon: `tools/offsets-daemon.ps1` runs at logon via the Startup shortcut
  `NIGHTFALL Offsets Daemon.vbs` (installed by `tools/install-offsets-task.ps1`).
  It watches `RobloxPlayerBeta.exe`, rebases offsets when a new client version
  appears in-game, validates them (16 live structural checks), installs
  `offsets.json` + `version-<hash>/offsets.json`, commits and pushes.
- Manual run for the current client:
  `powershell -NoProfile -ExecutionPolicy Bypass -File tools\offsets-daemon.ps1 -Once`
  (`-NoPush` only for diagnostics; a real rebase is pushed).
- If the daemon is not running: start it via
  `wscript.exe tools\offsets-daemon.vbs` (or the Startup shortcut) and check
  `tools/offsets-daemon.log`.
- The external fetches pinned/latest offsets from GitHub on attach and rejects
  dumps that do not match the running client.

## Runtime data (never committed)

- Auto Parry vault: `%LOCALAPPDATA%\NIGHTFALL\autoparry\`
  (`autoparry-learned.json`, `autoparry-observations.json`,
  `autoparry-human.json`, `.bak` snapshots). Per-user, global, survives exe
  updates. Never move these into the repo or `source/build`.
- Logs, crash dumps (`*.dmp`), old `.bak` binaries, `NFDiag/`, `_pr_extract/`,
  `Stealers/` are gitignored and stay local.

## Testing on this machine

- Build to a temp out dir or `source/build/`, stop any running NIGHTFALL first
  (only one instance), copy in the new exe, launch elevated with `--no-update`,
  read `source/build/deepwoken-autoparry.log`.
- After live proof, the same code ships through the release flow above.
