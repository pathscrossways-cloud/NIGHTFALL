# Security audit & hardening

## Result

This build runs in any Roblox game (generic ESP, movement, lighting and
explorer features plus per-game detection in `gamesupport`), with
Deepwoken-specific features as the primary focus: the old shooter modules
(aimbot, silent aim, triggerbot, magic bullet, rapid fire, orbit, spinbot,
desync, hitbox expander, hitsounds and hit tracers) have been removed from
the source tree and the project file, and the remaining combat automation is
external timing/input assistance, Deepwoken-shaped where it is game-specific.


The archive does **not** contain a RAT. The original tree, the rebuilt sources and
the shipped `NIGHTFALL.exe` were checked for remote-access behaviour; nothing was
found.

Checked and ruled out:

* no Discord/Telegram webhooks, C2 domains, paste sites or raw-IP callbacks
* no general-purpose socket or HTTP stack. `WS2_32`, `WSOCK32`, `WININET` and
  `URLMON` are absent. The only network import is `WINHTTP.dll`, used by two
  single-purpose paths: the opt-in offset updater and the binary self-updater,
  both described below (verified with `dumpbin /imports`)
* no persistence (Run keys, scheduled tasks, startup folder, services)
* no browser, cookie, credential, clipboard or keystroke access
* no injection into other processes, no remote thread creation, no `LoadLibrary`
  of a dropped module
* no embedded/second-stage PE files in the source tree
* no MSBuild pre/post-build events, no script or DLL payloads
* no NTFS alternate data streams in the package

The two network entry points in the original source were already stubbed
(`c_avatar_3d_api::http_get` returns an empty buffer and the mesh downloader
returns `false`). They remain disabled. The only active network paths are
the offset updater and the binary self-updater, both over HTTPS via WINHTTP.

## Hardening applied in this build

1. **Direct syscalls for process memory.** `Luck_ReadVirtualMemory` and
   `Luck_WriteVirtualMemory` are hand-written syscall stubs in
   `src/memory/luck.asm`; the hot paths do not go through `ReadProcessMemory` /
   `WriteProcessMemory`.
2. **Removed the dead arbitrary-host follower.** The mesh downloader no longer
   parses a `location` / `url` field from a response and requests it.
3. **Least-privilege process handle.** `PROCESS_ALL_ACCESS` was replaced with
   `PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_QUERY_LIMITED_INFORMATION`.
   There is no `VirtualAllocEx` / `VirtualProtectEx` path, so
   `PROCESS_VM_OPERATION` was removed as well.
4. **Single-purpose networking.** The only network import is `WINHTTP.dll`,
   used by two single-purpose paths: the offset updater (HTTPS fetch of the
   latest file, then a versioned fallback if needed; validates the JSON and
   writes it only when the version matches the running Roblox client) and the
   binary self-updater (HTTPS fetch of `version.json`, then the Release exe
   asset; see `SelfUpdate.hpp`). No data is uploaded by either, no remote code
   is executed, and the Deepwoken module itself has no network code.
5. **Distribution cleanup.** `.vs`, `build/`, the old intermediate directory and
   the machine-specific `claudeai.vcxproj.user` are excluded.
6. **Console lifecycle.** The terminal is hidden only after menu/overlay setup
   succeeds. Offset prompts, version mismatches and startup failures keep it
   visible. `config_version: 3` migrates old configs to the hidden-console and
   splash defaults once.
7. **Deepwoken Server-Safe Mode.** Enabled by default. While Deepwoken is active
   it forces Input-Only, humanized timing and reaction misses, and switches off
   teleport farm, bring-mobs, noclip, speed, jump power, fly, no-fall, infinite
   jump, tickrate, gravity, no-jump-cooldown and freeze-player. It also clamps
   the attack interval to a human-plausible minimum. See
   `DEEPWOKEN_ANTICHEAT.md` for the risk table and limitations.
8. **Local-only startup splash.** The Media Foundation player reads only files
   inside the configured `splash/` folder. It is not given URLs, does not upload
   anything and falls back to a procedural splash when a codec or file is
   unavailable. `mfplat`, `mfreadwrite`, `mfuuid` and `ole32` are linked for this
   local decoder only.
9. **Overlay identity randomization.** The overlay window class and title are
   generated per launch by default (`randomize_window_identity`). This reduces
   casual window-list matching; it does not hide the process, its handle or its
   imports and is not an anti-cheat bypass.

## Offset updater

* Default endpoints are derived from the repository itself
  (`source/claudeai/src/Offsets/UpdateConfig.hpp`): latest dump at
  `https://raw.githubusercontent.com/pathscrossways-cloud/NIGHTFALL/main/offsets.json`,
  with a pinned per-client fallback at
  `.../version-<hash>/offsets.json`. Repository data is produced locally by
  `tools/offsetdumper` (see `OFFSETS.md`); no third-party provider is used at
  runtime. `offsets_provider_url` in `configs/external/config.json` can
  override the derived latest URL.
* Runs only when `offsets.json` is missing or its `"Roblox Version"` differs from
  the attached Roblox client.
* Repository data is for the standard LIVE Roblox client; the exact-version check
  rejects other channels.
* Direct HTTPS only; WinHTTP certificate validation is left enabled and redirects
  and proxy auto-discovery are disabled.
* Response size is capped at 2 MiB. The JSON must contain an `"Offsets"` object
  and sane critical values; the version must match the running client, otherwise
  nothing is written.
* Writes through `offsets.json.tmp` and keeps the previous file as
  `offsets.json.bak`; a failure leaves the existing file untouched.
* TLS authenticates the endpoint, but the JSON is not separately signed. A
  compromised provider could return well-formed but wrong offsets. Use a provider
  you trust; the critical-field checks catch corruption, not a maliciously
  crafted file.
* Disable with `"offsets_auto_update": false` in `configs/external/config.json`.
* `NIGHTFALL.exe --update-offsets` performs the same fetch manually and exits.

## Deepwoken module audit

* Reads only `Workspace`, `Workspace.Live`, `Workspace.Thrown`,
  `Workspace.Destructibles`, the local character/Humanoid and the camera.
* Automation is keyboard/mouse `SendInput`. Optional writes are limited to
  local HumanoidRootPart velocity/position and mob root positions, and every one
  of those paths is disabled by Server-Safe Mode / Input-Only Mode.
* Infinite Jump is synthetic SPACE input, not a `Humanoid.Jump` write.
* No Lua, no `RemoteEvent` / `RemoteFunction`, no bytecode, no script injection.
* No file drops, no registry writes, no scheduled tasks.
* Workspace scans are bounded (per-entity read budgets, 85-125 ms jittered
  cadence) and stop when Deepwoken is not the detected place.

## Anti-cheat posture (honest version)

The "Byfron posture" is external + syscall reads + minimal handle rights. There
is no magic bypass here: nothing is injected, so there is no module for Hyperion
to scan, and no executor for Deepwoken's server checks to fingerprint. That is
the whole advantage.

Deepwoken itself still validates movement and combat on the server. **Server-Safe
Mode** (default) forces Input-Only and disables every replicated write from this
module, leaving only humanised input with deliberate reaction misses. Teleport
farming and mob pulling are explicitly labelled critical-risk because they can
be observed server-side. Use them only where you accept that risk.

This is not a guaranteed bypass. A kernel anti-cheat can still observe an
external process with a handle to Roblox, server heuristics can still flag
behavior, and reports/manual review bypass every client-side consideration.
`DEEPWOKEN_ANTICHEAT.md` documents the full threat model.

## Scan note

A Microsoft Defender custom scan of the build output completed with no detection
for `NIGHTFALL.exe`. Historical detections of the original base archive remain in
the machine's Defender history; those are heuristic detections of an external
game-memory tool, not evidence of a payload.

The offset updater adds `WINHTTP.dll` to the import table. That is expected for
the HTTPS fetch described above and does not grant remote control.

## Hash

SHA-256 of `NIGHTFALL.exe`:

```
576D530749CB6018ADAFAA74824B944D093D1A77DF462FB5322643AAD4B030B2
```
