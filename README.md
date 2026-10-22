# NIGHTFALL — external Deepwoken suite

NIGHTFALL is a renamed, rebuilt and extended version of the cleaned external
base. It adds a Deepwoken module (place `4111023553`, universe `1359573625`)
while keeping the original external architecture: no injection, no Lua
executor, no remote calls.

## Layout

```
NIGHTFALL.exe                 prebuilt Release x64 binary
configs/external/config.json  overlay settings (name, autoload, console)
source/                       full Visual Studio solution
                              (no .vs, no build intermediates, no .user file)
```

Run `NIGHTFALL.exe` as administrator, then launch Roblox. The overlay appears
when the game window is focused. Deepwoken detection switches the tab bar to
`Aimbot / Visuals / Deepwoken / Settings`.

## Controls

| Action | Default key |
| --- | --- |
| Open / close menu | `INSERT` |
| Panic (disable all active features) | `END` |

Both keys can be changed in **Settings**.

## Deepwoken tab

### Combat
* **Auto Parry** — watches newly replicated attack/effect objects in
  `Workspace.Live`. `SpikeStabEff` queues a parry at roughly 0.60 s, matching the
  timing used by the reference script. Generic slashes/casts use the configurable
  base delay plus jitter.
* **Auto Dodge** — `HitTendril` queues a dodge at roughly 0.59 s.
* **Spam Fallback** — fixed-interval parry rhythm for attacks that do not spawn a
  usable effect cue. It is suppressed while a cue parry is pending.
* **Auto Attack (M1)** — clicks while a mob is inside the attack range.
* **Humanized Timing** — random jitter on delays and intervals (enabled by
  default).

### Farm
* **Auto Farm** — targets the nearest mob in `Workspace.Live`.
* **Teleport Farm** — the player is placed in front of the mob along the current
  camera yaw, then M1 is sent. This is **high risk** and server-visible; keep it
  off on accounts you care about.
* **Auto Loot** — finds chests in `Workspace.Thrown` (`Name == "Chest"`, a `Lid`
  child, or chest/crate/cache in the name), moves to them and presses `E`.
* **Auto Campfire** — `Workspace.Thrown` and `Workspace.Destructibles` campfires,
  same interaction path.
* **Bring Mobs** — experimental write of nearby mob root positions. Usually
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
* **Input-Only Mode** — blocks every memory write originating from the Deepwoken
  module (teleports, mob pulling). Only synthetic keyboard/mouse input remains.
* **Panic on Low Health** — releases automation below a configurable HP
  percentage.
* The tab also documents, in plain language, why the external posture is safer
  than an executor and what it still cannot hide.

## What this is and is not

NIGHTFALL is **external**. It reads Roblox memory through direct syscalls and
sends input with `SendInput`. It does **not**:

* inject a DLL or create a remote thread,
* execute Lua or require an executor,
* fire `RemoteEvent` / `RemoteFunction` calls,
* patch the Roblox client or Hyperion.

That means it cannot make Deepwoken's server accept impossible actions. Parry and
dodge are timing assistance; teleport farming and mob pulling remain detectable
by server heuristics. Input-Only Mode is the recommended posture.

## UI

* Charcoal/indigo theme, DPI-aware layout, rounded cards, soft shadows.
* **NIGHTFALL** is rendered as a two-tone `NIGHT` / `FALL` wordmark with an
  animated violet shimmer underline.
* Live FPS card, keybind HUD card, watermark and panic key.
* Widget states, sliders, tabs and scrollbars share the same palette.

## Build

Open `source/claudeai.sln`, select **Release | x64**, and build with toolset v143
(Visual Studio 2022). Output: `build/NIGHTFALL.exe`.

The binary is unsigned. External memory readers are frequently flagged by
heuristics; see `SECURITY_NOTES.md` for the audit and the exact binary hash.
