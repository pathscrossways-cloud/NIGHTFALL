# NIGHTFALL - external Deepwoken suite

NIGHTFALL is a renamed, rebuilt and extended version of the cleaned external
base. It is focused on Deepwoken (place `4111023553`, universe `1359573625`)
while keeping the original external architecture: no injection, no Lua
executor, no remote calls.

The 1.4.0 build adds a shuffled startup media playlist, a full sidebar/card
interface, a generated application icon and a randomized overlay window
identity. Server-Safe Mode remains the default posture.

This build removes the old shooter/aim-assist modules entirely. There is no
aimbot, silent aim, triggerbot, magic bullet, rapid fire, orbit, spinbot,
desync, hitbox expander, hitsound or hit-tracer code in the package.

## Layout

```
NIGHTFALL.exe                 prebuilt Release x64 binary
offsets.json                  cached offsets (auto-updated on launch)
configs/external/config.json  overlay + offset updater settings
assets/                       generated placeholder icon (PNG + multi-size ICO)
splash/                       startup playlist and a short README
DEEPWOKEN_ANTICHEAT.md        threat model, risk table and safe-mode notes
source/                       full Visual Studio solution
                              (no .vs, no build intermediates, no .user file)
```

Run `NIGHTFALL.exe` as administrator, then launch Roblox. On first launch, or
after a Roblox update, it fetches matching offsets for the attached client; this
can take a few seconds. If you are offline, it falls back to the cached
`offsets.json`.

## Startup behaviour

* The console stays visible while offsets are checked, while a version mismatch
  is being confirmed, and while the overlay is initialising.
* After a successful startup the console window is hidden automatically. This is
  the default (`"hide_console": true`).
* Startup failures keep the console open and print the error before waiting for
  ENTER.
* You can turn hiding off with **Settings > Hide Console After Startup** or by
  setting `"hide_console": false` in `configs/external/config.json`.
* Existing configs from earlier builds are migrated to `config_version: 3` so
  the splash defaults are written once; after that the Settings controls and the
  JSON values control them normally.
* The startup splash can be skipped at any time with `ESC` or a left click.

Deepwoken detection switches the sidebar to include **Combat Suite**; Lumber
Tycoon 2 detection adds the LT2 teleport page.

## Controls

| Action | Default key |
| --- | --- |
| Open / close menu | `INSERT` |
| Panic (disable all active features) | `END` |
| Skip startup splash | `ESC` / left click |

Both keys can be changed in **Settings**.

## Startup splash

On launch NIGHTFALL shuffles up to three entries from the `splash/` folder and
plays them behind a full-screen fade-in / fade-out card.

* Images: `PNG`, `JPG`/`JPEG`, `BMP`, `TGA` and the first frame of `GIF`.
* Video: `MP4`, `M4V`, `WMV`, `AVI`, `MOV` and `MKV` through Media Foundation.
* If the folder is empty or a codec is unavailable, it falls back to the
  procedural moon splash instead of blocking startup.
* The player is intentionally short and non-interactive; `ESC` or a click skips
  it. The overlay menu is not drawn until the splash finishes or is skipped.
* Settings has **Open Splash Folder** and **Replay Splash**. The two external
  config keys are `splash_enabled` (default `true`) and `splash_folder` (default
  `"splash"`).

The three bundled images are placeholders. Replace them with your own clips or
keep them; NIGHTFALL shuffles whatever it finds in the folder.

## Deepwoken tab

### Combat
* **Auto Parry** - watches newly replicated attack/effect objects in
  `Workspace.Live`. `SpikeStabEff` queues a parry at roughly 0.60 s, matching the
  timing used by the reference script. Generic slashes/casts use the configurable
  base delay plus jitter.
* **Auto Dodge** - `HitTendril` queues a dodge at roughly 0.59 s.
* **Spam Fallback** - fixed-interval parry rhythm for attacks that do not spawn a
  usable effect cue. It is suppressed while a cue parry is pending.
* **Auto Attack (M1)** - clicks while a mob is inside the attack range.
* **M1 Hold** - keeps the left mouse button down while a target is in range,
  with short randomized releases instead of holding forever.
* **Humanized Timing** - random jitter on delays and intervals, variable key
  hold durations, occasional attack pauses, and a configurable **Reaction Miss
  Chance** (default 12%) so parry coverage is not perfect.

### Farm
* **Auto Farm** - targets the nearest mob in `Workspace.Live`.
* **Teleport Farm** - the player is placed in front of the mob along the current
  camera yaw, then M1 is sent. This is **critical risk** and server-visible; it
  is off by default and disabled in Server-Safe Mode.
* **Auto Loot** - finds chests in `Workspace.Thrown` (`Name == "Chest"`, a `Lid`
  child, or chest/crate/cache in the name). In Input-Only Mode it only interacts
  with chests already within reach; it never teleports.
* **Auto Campfire** - `Workspace.Thrown` and `Workspace.Destructibles` campfires,
  same interaction path.
* **Bring Mobs** - experimental write of nearby mob root positions. Usually
  rejected by ownership/replication; treat it as a toy, not a farming method.

### Visuals
* Mob, chest and campfire ESP with corner boxes, names, distances and mob health
  bars.
* Per-type colour pickers and a maximum render distance.
* Bounds are built from the real part primitives, not a fixed capsule.

### Parry Dex
* Searchable browser for the **654 unique parry windows / 659 total windows**
  extracted from the supplied Project Rain hitbox database (643 Parry, 10 Dodge,
  1 Jump). Filter by animation name or type.

### Stealth
* **Server-Safe Mode** - enabled by default and strongly recommended. It forces
  Input-Only Mode and humanized timing, turns off spam parry, teleport farm and
  bring-mobs, and disables noclip, speed, jump power, fly, no-fall, infinite
  jump, tickrate, gravity, no-jump-cooldown and freeze-player while Deepwoken is
  active.
* **Input-Only Mode** - blocks every memory write originating from the Deepwoken
  module (teleports, mob pulling). Only synthetic keyboard/mouse input remains.
* **Reaction Miss Chance** - deliberately skips some cues so parry/dodge
  coverage is not perfect.
* **Panic on Low Health** - releases automation below a configurable HP
  percentage.
* The tab documents why the external posture is safer than an executor and what
  it still cannot hide. See `DEEPWOKEN_ANTICHEAT.md` for the full threat model.

## Movement tab

* Speed, Jump Power and Fly with their keybinds.
* **Noclip**.
* **No Fall** - clamps lethal downward velocity on the local
  `HumanoidRootPart` while falling. Normal jumps are left alone. This is a
  replicated write, off by default and disabled in Server-Safe Mode.
* **Infinite Jump** - repeats synthetic SPACE taps while SPACE is held. It does
  not write `Humanoid.Jump`, but repeated airborne jumps are still detectable.
* Tickrate, Gravity, No Jump Cooldown, Freeze Player and Anti AFK.

No Fall and Infinite Jump are opt-in. Server-Safe Mode disables both, along with
speed, jump power, fly, noclip, tickrate, gravity, no-jump-cooldown and
freeze-player, while Deepwoken is active.

## Visuals / Settings

The generic Visuals tab keeps the ESP, lighting and world controls that are
useful outside Deepwoken. Settings contains the menu keybind, panic key,
watermark, streamproof, V-Sync, keybind list, FPS counter and the console
option.

## Anti-cheat posture

The short version:

* Executor-style bans usually come from injection, Luau execution, remotes or
  impossible server traffic. NIGHTFALL does none of those.
* Deepwoken can still ban from server-side behavior: teleports, movement
  envelope violations, perfect parry rates, impossible interactions and writes
  to objects you do not own.
* A kernel anti-cheat can still observe an external process opening a handle to
  Roblox. External is not invisible.
* Overlay enumeration. NIGHTFALL generates a private window class and title per
  launch by default (`randomize_window_identity: true`). This makes casual
  window-list matching less useful; it is not an anti-cheat bypass.

Server-Safe Mode is the default because it removes the highest-signal mistakes.
It cannot guarantee immunity. Read `DEEPWOKEN_ANTICHEAT.md` for the layer-by-layer
breakdown, feature risk table and operating rules.

## What this is and is not

NIGHTFALL is **external**. It reads Roblox memory through direct syscalls and
sends input with `SendInput`. It does **not**:

* inject a DLL or create a remote thread,
* execute Lua or require an executor,
* fire `RemoteEvent` / `RemoteFunction` calls,
* patch the Roblox client or Hyperion,
* upload data or fetch remote code. Its only network traffic is to the configured
  offsets provider: one or two HTTPS GETs when `offsets.json` is missing or stale.

That means it cannot make Deepwoken's server accept impossible actions. Parry and
dodge are timing assistance; teleport farming and mob pulling remain detectable
by server heuristics. Server-Safe Mode / Input-Only Mode is the recommended
posture, and no external client can guarantee that an account will not be
banned.

## UI

* 1120x720 left-sidebar shell with a dark plum/black palette, violet accents,
  card surfaces, soft shadows and a DPI-aware layout.
* Pages: **Dashboard**, **Combat Suite** (Deepwoken), **Visuals**, **Movement**,
  **Lumber Tycoon 2** (when detected), **Settings**, plus Explorer and Players
  toggles in the sidebar.
* The Dashboard is card-oriented: session telemetry, quick toggles, Server-Safe
  posture controls and a feature matrix with live meters.
* The header shows attach/safety/version pills and a `HIDE` action. The sidebar
  footer shows the current safety posture, input path and FPS.
* Checkboxes use a pill-style toggle switch across the whole menu.
* **NIGHTFALL** is rendered as a two-tone wordmark with an animated violet
  shimmer underline.
* The generated placeholder moon icon is loaded into the window and embedded in
  the executable through `source/claudeai/resources.rc`.
* `Settings > Randomize Window Identity` generates a private overlay class and
  title on the next launch. It is on by default.

## Offset auto-update

Roblox offsets change on most client updates. NIGHTFALL compares the
`"Roblox Version"` in `offsets.json` with the attached client and only downloads
when they differ.

* **Provider:** `https://offsets.imtheo.lol/offsets.json` (theo's offsets)
* **Transport:** WinHTTP, direct HTTPS, certificate validation on, redirects and
  proxy auto-discovery disabled
* **Validation:** JSON schema and critical offset ranges are checked; the version
  must match the running client or the file is rejected
* **Write:** `offsets.json.tmp` is moved over `offsets.json`; the previous file is
  kept as `offsets.json.bak`
* **Fallback:** if the network fails, cached or built-in offsets are used and the
  console shows a warning

Manual update (Roblox does not need to be running):

```powershell
NIGHTFALL.exe --update-offsets
NIGHTFALL.exe --update-offsets version-9ac8595712b447a7
```

Disable or change it in `configs/external/config.json`:

```json
"offsets_auto_update": true,
"offsets_provider_url": "https://offsets.imtheo.lol/offsets.json"
```

Only `https://` URLs are accepted. A custom provider must return the same
`"Roblox Version"` + `"Offsets"` JSON shape. The default provider targets the
standard LIVE Roblox client; other channels are rejected unless the provider has
a matching versioned dump.

## Build

Open `source/claudeai.sln`, select **Release | x64**, and build with toolset v143
(Visual Studio 2022). Output: `source/build/NIGHTFALL.exe`.

`source/claudeai/resources.rc` embeds `assets/nightfall.ico` into the binary.
Keep the `assets/` folder next to `NIGHTFALL.exe` if you want the runtime window
icon to load from disk; the embedded resource is used as a fallback. The splash
player links `mfplat`, `mfreadwrite`, `mfuuid` and `ole32`.

The binary is unsigned. External memory readers are frequently flagged by
heuristics; see `SECURITY_NOTES.md` for the audit and the exact binary hash.
