# Nightfall

External suite for Roblox with Deepwoken-focused features (the generic
ESP/movement/lighting/explorer tools work in any Roblox game). No injection,
no Lua executor, no remote calls — everything is read through the external
SDK and drawn in a D3D11 overlay.

The project is built around **self-maintaining distribution**: the binary and the
offsets both update themselves, so a Roblox client update does not mean a manual
re-download.

## How the auto-update works

There are two independent update layers.

### 1. Binary self-update (code)

On start, unless `--no-update` is passed, `NIGHTFALL.exe`:

1. Fetches `version.json` from this repository (`raw.githubusercontent.com`).
2. Compares `latest` against the version compiled into the binary.
3. If newer, downloads `NIGHTFALL.exe` from the latest GitHub Release.
4. Writes the new build beside itself, spawns a tiny batch script that waits for
   the process to exit, swaps the file in, and relaunches.

So shipping a fix is: bump version, tag, push. CI builds it and publishes the
release, every running client picks it up on next launch.

### 2. Offset auto-update (data)

Roblox changes memory offsets every client update. On attach, `NIGHTFALL.exe`
detects the running `version-<hash>` and fetches matching offsets from this repo:

- `offsets.json` — latest dump.
- `version-<hash>/offsets.json` — pinned fallback for a specific client.

If the fetched data does not match the running client, the updater rejects it and
keeps the cached copy. See [`OFFSETS.md`](OFFSETS.md).

## Quick start (players)

1. Grab `NIGHTFALL.exe` from the latest Release.
2. Put it in its own folder (config + offsets are written next to it).
3. Run as administrator, then launch Roblox / Deepwoken.
4. First launch (or after a client update) pulls matching offsets automatically.

Commands:

```
NIGHTFALL.exe                 normal start (auto-checks for updates)
NIGHTFALL.exe --no-update     skip the binary self-update
NIGHTFALL.exe --check-update  report whether an update exists, then exit
NIGHTFALL.exe --update-offsets [version]   fetch offsets and exit
```

## Configure your repository

The update endpoints derive from two constants in
`source/claudeai/src/Offsets/UpdateConfig.hpp`:

```cpp
inline constexpr const char* kRepoOwner = "YOUR_GITHUB_NAME";
inline constexpr const char* kRepoName  = "nightfall";
```

Edit once, or:

```powershell
powershell -ExecutionPolicy Bypass -File tools/configure.ps1 -Owner yourname -Repo nightfall
```

## Build

Requirements: Visual Studio 2022 (Desktop C++), Windows SDK.

```powershell
msbuild source\claudeai.sln /p:Configuration=Release /p:Platform=x64
# output: source\build\NIGHTFALL.exe
```

CI (`.github/workflows/release.yml`) builds the same way and publishes a release
when a `v*` tag is pushed.

## Release flow

```powershell
powershell -ExecutionPolicy Bypass -File tools/release.ps1 -Version 1.5.1 -Notes "fix: ..."
```

This bumps `kAppVersion` and `version.json`, commits, tags `v1.5.1`, and pushes.
CI then builds and attaches `NIGHTFALL.exe` to the release.

## Layout

```
NIGHTFALL.exe                 build output (see Releases)
offsets.json                  latest offsets (auto-updated)
version-<hash>/offsets.json   pinned offsets per client
version.json                  update manifest
configs/external/config.json  overlay + updater settings
source/                       full Visual Studio solution
source/claudeai/src/Offsets/  Offsets, OffsetLoader, OffsetUpdater, SelfUpdate
tools/                        configure + release helpers
OFFSETS.md                    offset provider layout
SECURITY_NOTES.md             threat model / safe-mode notes
```

## Controls

| Action | Key |
| --- | --- |
| Open / close menu | `INSERT` |
| Panic (disable everything) | `END` |
| Skip startup splash | `ESC` / left click |
| Move the menu | Drag the title bar |

The overlay is clipped to the Roblox client area: it follows the game window
when it moves or resizes, stays click-through while the menu is closed, and
sits idle/invisible when Roblox is minimized or another app has focus.

## Deepwoken combat automation

The **Combat** tab now includes the externally feasible parts of the Mira
automation set. Every one of them only sends keyboard/mouse input — there is no
hook, no Lua and no remote call:

| Feature | What it does externally |
| --- | --- |
| Auto Feint | Starts a swing, then cancels it with M2 to bait a parry. |
| Auto Assassination | Taps Execute (`B`) while standing behind a target, with an optional behind-only check. |
| Auto Uppercut | Jumps and attacks to perform an air uppercut; can trigger on the crouch key. |
| Auto Air Counter | Right-clicks when a projectile/attack cue appears; midair-only by default. |
| Roll Cancel | Taps M1 shortly after the dodge key to cut the roll recovery. |
| Animation Cues | Learns each enemy's idle/walk animation loops from live `AnimationTrack` data, then reacts when a *new* non-locomotion clip starts while that enemy is close and facing you. A built-in table of 250+ calibrated attack clips supplies the hit timing and whether the move must be parried or dodged (grabs/unblockables). Unknown clips can be ignored (default) or handled with a fallback delay. |

Each has its own range, delay and cooldown sliders. Because NIGHTFALL is
external, intent-based Mira behaviour (server-side attack reads, feint cue
prediction) is approximated with proximity, facing and cue detection rather than
copied verbatim.

`Animation Cues` uses `Animator.ActiveAnimations`, which the offset daemon
recovers structurally from the live client (see `ANIMATION_OFFSETS.md`). Enable
it alone first to write `ANIMCUE` lines to `deepwoken-anim.log` and verify the
detections, then turn on Auto Parry / Auto Dodge to let it act.

Known clips are timed from the built-in table in
`source/claudeai/src/features/deepwoken/anim_times.hpp`, which records the delay
between the clip starting and the hit landing, the move's usable range, and
whether it must be parried or dodged. `Timing Bias` shifts every calibrated
delay (negative presses earlier) so you can compensate for latency.
`ANIMACT` log lines show the delay and decision used for each detection.
`Animation Cues` also skips clips whose move has a shorter range than the
current distance, so distant AoEs do not trigger a wasted parry.

## Notes

- Offsets must match the running Roblox client. The updater handles this.
- Binary updates are served from GitHub Releases; the manifest from the repo.
- `offsets_provider_url` in `configs/external/config.json` overrides the derived
  repo URL when empty it uses the repository default.
