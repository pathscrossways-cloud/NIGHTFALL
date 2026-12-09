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

`version-2c6fd5e09aaf4cfa` (client `0.748.0`) — 394 offsets, dumped 17/11/2026
with RbxDumperV2 2.2.5. `Offsets.hpp` is generated from this dump and matches it
one-for-one, so the defaults are safe even if `offsets.json` is missing.

Refresh it with:

```powershell
powershell -ExecutionPolicy Bypass -File tools\sync-offsets.ps1
```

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

1. Get a fresh dump for the new `version-<hash>` (your dumper of choice).
2. Put it at `version-<hash>/offsets.json`.
3. Replace the root `offsets.json` with the same file.
4. Commit and push. Running clients will pull it on next launch automatically.

The `Roblox Version` field inside the JSON must equal the running client's
`version-<hash>` folder name, or the updater rejects it.
