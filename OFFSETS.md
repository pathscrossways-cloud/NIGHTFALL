# Offset storage

NIGHTFALL fetches offsets from this repository, not from a third party.

Two layouts are supported by the updater (see `OffsetUpdater.hpp`):

- `offsets.json` — the latest dump, used whenever it already matches the running
  Roblox client version.
- `version-<hash>/offsets.json` — a pinned dump for a specific client, used as a
  fallback when the latest file does not match.

So the root of the repo is the provider root:

```
offsets.json                              latest
version-2c6fd5e09aaf4cfa/offsets.json     pinned to the running client
```

## Current pin

`version-70bb79661b974de9` (client `0.750.0`) — produced by the local dumper on
10/12/2026 with 16/16 live checks passing (character, camera, humanoid,
primitive, view-projection). During that dump the daemon auto-rebased two
fields that had moved: `Workspace.CurrentCamera 0x4A0 -> 0x4B0` and
`Player.ModelInstance 0x2A0 -> 0x2D0`.

The previous pin, `version-2c6fd5e09aaf4cfa` (client `0.748.0`), is the last
third-party dump and stays as the base layout. `Offsets.hpp` is generated from
that older dump, so its inline defaults are stale for 0.750; the daemon dump is
what clients actually load, and `cache.cpp` heals the two volatile fields at
runtime if the dump is unavailable.

## Coverage (what the local dumper does not rediscover yet)

The dumper rewrites only what it can structurally re-derive on the running
client: the `FakeDataModel`/`VisualEngine` module pointers (validation scan),
the auto-healed slots (`Workspace.CurrentCamera`, `Player.ModelInstance`,
`DataModel.Workspace`), and — when the Animator is reachable — the
`Animator.ActiveAnimations` container offset. Every other field in the dump
is carried over from the template file unverified; the write is refused when
any live validation check fails (unless `-Force`), and the dumper prints a
carry-over warning with the field count. Known gaps, in the order they should
be closed (each needs a live, in-world client to develop/validate against —
do not guess values):

1. **`TaskScheduler.Pointer`** (used by the FPS-cap feature,
   `src/features/exploits/client/fpscaps.cpp`): scan module data qwords the
   way `collect_module_pointers` finds `FakeDataModel`, score candidates by
   `JobStart`/`JobEnd` bracketing readable job pointers, a sane `JobName`
   string and a plausible `MaxFPS` double; persist the winning RVA.
2. **`FFlagList.Pointer`** (`FFlags.hpp`, used by antiafk/freezeplayer):
   same module-data scan, scored by a readable flag-name string table at the
   candidate; requires regenerating/validating the generated table against
   the live client, not just the pointer.
3. **Loaded-but-unvalidated class fields** (`DataModel.JobId/PlaceVersion/
   GameLoaded/ScriptContext`, `Humanoid.HumanoidState/ID`, `Player.UserId`,
   `Primitive.Owner`, `VisualEngine.RenderView/FakeDataModel`,
   `AnimationTrack.IsPlaying`, `Misc.AnimationId`, `Instance.Parent/This`):
   add per-field live checks to the dumper's validation pass (known-object
   pointer comparisons where a target instance is already resolved, sane-range
   checks for scalars), and only then treat them as covered. A reflection
   probe that enumerates class descriptors and emits `Class.Field = offset`
   candidates would generalize this, but needs live sessions to calibrate.
4. **Built-in `Offsets.hpp` defaults** are still the 0.748-generation table:
   regenerate them from the newest validated dump (and fail the JSON-load
   path closed instead of silently keeping stale defaults when a mismatch
   was detected at attach time).

Until those land, treat a fresh dump as "pointers + core fields verified,
remainder carried" — not a fully rediscovered offset set.

Refresh it with:

```powershell
powershell -ExecutionPolicy Bypass -File tools\rebase-offsets.ps1
```

`tools\sync-offsets.ps1` is kept as a thin wrapper around the same script
(no third-party provider fallback; the old provider host is retired).

## Network ownership

`Primitive.Owner` is in the dump (`0x220`). It is the ownership id the engine
uses for the physics assembly:

- read the owner of your own `HumanoidRootPart`,
- compare it to the owner of the target part,
- equal ids ⇒ the client owns that assembly ⇒ CFrame/velocity writes stick;
  different ids ⇒ the server owns it ⇒ the write is overwritten next tick.

That is the same test the Lua scripts do with `gethiddenproperty(..., "NetworkOwnerV3")`.

`Player.SimulationRadius` / `MaxSimulationRadius` are hidden *reflection*
properties, not part of this dump. There is no safe offset for them, and writing
a guessed offset will corrupt the Player object. Do not fake them; ownership has
to be granted by the server, not requested from the client.

## What is not here

- hidden properties outside the dumped class list (simulation radius, some
  internal flags) — these need the reflection property table, not a fixed offset,
- method calls / remote invocations — those are not memory fields at all,
- anything that depends on server trust (damage, hits, ownership grants).

## After a Roblox update

The provider (`offsets.imtheo.lol`) is no longer maintained, so the dump is
produced locally from the running client:

```powershell
powershell -ExecutionPolicy Bypass -File tools\rebase-offsets.ps1 -Push
```

`tools\offsetdumper\nf-offsetdumper.exe` attaches read-only to
`RobloxPlayerBeta.exe` (start the game and join a server first), finds the
`FakeDataModel` and `VisualEngine` module pointers by scanning the module's
data section, validates every property offset against live objects (instance
tree, camera, humanoid, primitive, view matrix), and writes a dump tagged with
the running `version-<hash>`.

`VisualEngine::ViewMatrix` is a full view-projection matrix in this client, not
a bare rotation: its rows are the view axes scaled by the projection factors,
with the near-plane row and the camera look axis at the bottom. The dumper
checks that layout instead of requiring an orthonormal 3x3.

Exit codes: `6` = client is not in a game, `7` = no character loaded (still on
the experience's main menu), other non-zero = validation failed. The daemon
keeps the previous dump in every failure case.

If a property offset fails validation the tool refuses to write unless
`-Force` is passed; that is the signal that this layout needs the targeted
search in `tools/offsetdumper/main.cpp` extended, not a blind relabel.

Two class fields move often enough that they are healed automatically instead
of being treated as hard failures: `Workspace.CurrentCamera` and
`Player.ModelInstance`. Both are found structurally (the camera child of
Workspace / the character Model in Workspace named after the local player) and
the slot in the owning object that points at them is adopted; the healed value
is written back to the dump. `cache.cpp` performs the same healing at runtime,
so an out-of-date `offsets.json` still works for those two fields.

## Always-on daemon

`tools\offsets-daemon.ps1` watches `RobloxPlayerBeta.exe` forever. When a client
version appears that has not been dumped yet, it runs the local dumper, and only
when a character is actually in a world; validated output replaces both
`offsets.json` and `version-<hash>/offsets.json` and is pushed automatically.
Failed validation leaves the previous dump in place.

Install it at logon (per-user, no elevation):

```powershell
powershell -ExecutionPolicy Bypass -File tools\install-offsets-task.ps1
```

It tries a Scheduled Task first and falls back to a hidden WScript launcher in
the Startup folder plus an `HKCU\...\Run` entry when task creation is blocked.
`-Uninstall` removes all of it. Log: `tools\offsets-daemon.log`.

Pipeline:

1. Start Roblox and join a game with a character.
2. The daemon (or `tools\rebase-offsets.ps1`) dumps and validates.
3. The result lands at `version-<hash>/offsets.json` and root `offsets.json`.
4. Commit and push happen automatically. Running clients pull it on next launch.

The `Roblox Version` field inside the JSON must equal the running client's
`version-<hash>` folder name, or the updater rejects it.
