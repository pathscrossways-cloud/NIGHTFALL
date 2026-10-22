# Deepwoken anti-cheat threat model

This document explains what NIGHTFALL can and cannot do about Deepwoken's
anti-cheat. It is deliberately conservative: there is no external client that
can guarantee you will not be banned.

## The three detection layers

### 1. Roblox client integrity / Hyperion (Byfron)

Hyperion protects the Roblox client itself. It is primarily interested in
tampering *inside* the client process:

* injected DLLs and manually mapped modules
* remote threads and shellcode
* inline hooks, patched `.text`, and modified Lua/luau state
* executor UIs, script hubs and known injector signatures
* debugger and handle patterns that look like instrumentation

An executor that injects and runs Luau is exposed to all of these at once. That
is why some Deepwoken executor actions are instant bans: the server receives
impossible remote traffic shortly after the client has been tampered with.

NIGHTFALL is external. It does not inject a DLL, create a remote thread, patch
Roblox code, load Luau or call `RemoteEvent` / `RemoteFunction`. This removes
the highest-signal ban path, but **it does not make the process invisible**.
A kernel or user-mode anti-cheat can still observe a process opening a handle
to Roblox, and an external read/write handle is itself evidence of tampering on
some systems. Do not treat "external" as synonymous with "undetected".

### Overlay identity is not a bypass

On launch NIGHTFALL can generate a private overlay window class and title
(`randomize_window_identity`, on by default) and loads a generated application
icon. This makes casual window-list matching and screenshots less obvious. It
does not hide the process, its handle, its imports or the overlay's rendering,
and it must not be described as an anti-cheat bypass. Turn it off in **Settings**
if you need a stable window name for debugging.

### 2. Deepwoken server-side behavioral validation

This is the layer that matters most for NIGHTFALL. The server does not need to
see your cheat binary; it sees the results:

* position deltas that are too large or too vertical (teleports, noclip, fly)
* movement speed/acceleration outside the allowed envelope
* attacks and parries at superhuman rates or with perfect cue coverage
* interaction packets for chests/campfires that are not in reach
* writes to objects the client does not own (mob positions, other players)
* impossible state transitions (falling without fall damage, repeated jumps)
* repeated remote calls with malformed or impossible arguments

Deepwoken can ban from server-side signals alone. A perfect auto-parry is a
behavioral fingerprint even if the input is "only" `SendInput`.

### 3. Reports and manual review

Players can record or report suspicious behavior. A teleporting farmer, a player
who parries every attack, or someone flying through terrain is obvious in a
clip. No client-side change can prevent this.

## Why not just use an executor "anti-cheat bypass"?

Executor scripts that advertise a Deepwoken bypass are still injected into the
client. They may hide a UI, patch a client-side check or rename a window, but
they cannot remove the server's view of teleports, combat rates, remote arguments
or object ownership. Public reports and community bans have included players who
were banned simply because an executor auto-injected into Deepwoken, even when
they did not run a script. Adding an injector to NIGHTFALL would add the exact
detection surface this project is built to avoid.

## Risk by feature

| Feature | Server visibility | Risk |
| --- | --- | --- |
| ESP / read-only overlays | None directly | Low server risk; handle/anti-cheat exposure remains |
| Auto parry / auto dodge | Input timing and coverage | Medium; high if perfect or spammy |
| Auto attack / M1 hold | Input rate and facing | Low-medium; high if constant for hours |
| Auto loot / campfire by walking | Interaction rate | Low-medium |
| Auto loot with teleport | Position delta | High |
| Teleport farm | Position delta every interval | Critical |
| Bring mobs | Writes to unowned objects | Critical |
| Noclip / fly / speed / jump power | Movement envelope | Critical |
| No Fall | Replicated velocity write | High |
| Infinite Jump | Repeated airborne jumps | High |

## What Server-Safe Mode does

`Server-Safe Mode` is enabled by default. While Deepwoken is the active game it
forces:

* Input-Only Mode on
* humanized timing on
* spam parry off
* teleport farm and bring-mobs off
* noclip, speed, jump power, fly, no-fall, infinite jump, tickrate, gravity,
  no-jump-cooldown and freeze-player off
* attack interval at least 160 ms
* reaction miss chance at least 8%

It also changes the automation itself:

* parry/dodge delays use a wider random window instead of exact reference
  constants
* some cues are deliberately missed
* key/mouse hold durations vary
* M1 Hold releases for short random intervals instead of holding forever
* auto attack checks that the target is in front of the camera
* Infinite Jump uses synthetic SPACE taps instead of writing `Humanoid.Jump`
* No Fall is throttled to one write per 45-80 ms instead of a tight multi-write
  loop

Safe Mode does **not** hide the external process handle, and it does not make
read-only ESP invisible to a kernel anti-cheat. It only removes the server-side
mistakes that are most likely to produce a ban.

## If you disable Safe Mode

You are opting into replicated writes. Treat those features as disposable-account
features:

* never teleport on an account you care about
* never use bring-mobs, noclip, fly or speed in a populated server
* never leave auto-farm running unattended for long sessions
* expect rubber-banding and server rejection; those are the server telling you
  it noticed

## Practical rules

1. Use a separate account and never reuse credentials.
2. Keep Safe Mode on unless you are actively testing a write feature.
3. Prefer auto-parry/auto-dodge over teleport farming.
4. Keep reaction miss chance at 8-20%; 100% parry coverage is not human.
5. Do not run for days. Take breaks, change sessions, avoid predictable loops.
6. Do not use an executor with NIGHTFALL. Mixing an injector with an external
   client adds every detection surface at once.
7. Do not upload or share configs that contain account identifiers.
8. Assume any clip or report can be reviewed manually.

## Honest conclusion

The best available posture is **no injection, no remotes, no replicated writes,
humanized input and low session volume**. That is what Safe Mode enforces. It
reduces risk; it cannot prove immunity. Anti-cheat is an ongoing arms race, and
the server always has the final vote.
