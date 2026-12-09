# Offset storage

NIGHTFALL fetches offsets from this repository, not from a third party.

Two layouts are supported by the updater (see `OffsetUpdater.hpp`):

- `offsets.json` — the latest dump, used whenever it already matches the running
  Roblox client version.
- `version-<hash>/offsets.json` — a pinned dump for a specific client, used as a
  fallback when the latest file does not match.

So the root of the repo is the provider root:

```
offsets.json                    latest
version-11f155f3450f4c8e/offsets.json   pinned example
```

## After a Roblox update

1. Get a fresh dump for the new `version-<hash>` (your dumper of choice).
2. Put it at `version-<hash>/offsets.json`.
3. Replace the root `offsets.json` with the same file.
4. Commit and push. Running clients will pull it on next launch automatically.

The `Roblox Version` field inside the JSON must equal the running client's
`version-<hash>` folder name, or the updater rejects it.
