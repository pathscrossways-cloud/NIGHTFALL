# NIGHTFALL - external Deepwoken suite

NIGHTFALL is a renamed, rebuilt and extended version of the cleaned external
base. It is focused on Deepwoken (place `4111023553`, universe `1359573625`)
while keeping the original external architecture: no injection, no Lua
executor, no remote calls.

This build removes the old shooter/aim-assist modules entirely. There is no
aimbot, silent aim, triggerbot, magic bullet, rapid fire, orbit, spinbot,
desync, hitbox expander, hitsound or hit-tracer code in the package.

## Layout

```
NIGHTFALL.exe                 prebuilt Release x64 binary
offsets.json                  cached offsets (auto-updated on launch)
configs/external/config.json  overlay + offset updater settings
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
* Existing configs from earlier builds are migrated to `config_version: 2` so the
  new default applies once; after that the checkbox controls it normally.

Deepwoken detection switches the tab bar to
`Deepwoken / Visuals / Movement / Settings`.

## Controls

| Action | Default key |
| --- | --- |
| Open / close menu | `INSERT` |
| Panic (disable all active features) | `END` |

Both keys can be changed in **Settings**.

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

* Charcoal/indigo theme, DPI-aware layout, rounded cards, soft shadows.
* **NIGHTFALL** is rendered as a two-tone `NIGHT` / `FALL` wordmark with an
  animated violet shimmer underline.
* Live FPS card, keybind HUD card, watermark and panic key.
* Widget states, sliders, tabs and scrollbars share the same palette.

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

The binary is unsigned. External memory readers are frequently flagged by
heuristics; see `SECURITY_NOTES.md` for the audit and the exact binary hash.
