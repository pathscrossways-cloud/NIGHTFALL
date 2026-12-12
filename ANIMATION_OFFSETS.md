# Animation offsets (self-hosted recovery)

This note records how NIGHTFALL recovers Roblox animation data from the live
client, so combat automation does not depend on a third-party offset provider.

## What a character exposes

For every `Model` with a `Humanoid`, Roblox creates an `Animator` child:

```
Model
  Humanoid
    Animator          <- holds the active AnimationTrack instances
```

`AnimationTrack` and `Animation` are **not** children in the DataModel tree, so
they cannot be found with a normal child walk. They live in a heap container
owned by the `Animator`.

## Field offsets (validated on 0.750.0.7502041)

These match the existing `Offsets.hpp` values and were re-confirmed live:

| Field                          | Offset |
| ------------------------------ | ------ |
| `AnimationTrack.Animation`     | `0xA0` |
| `AnimationTrack.TimePosition`  | `0xC0` |
| `AnimationTrack.Speed`         | `0xBC` |
| `AnimationTrack.IsPlaying`     | `0xA40` (byte) |
| `AnimationTrack.Looped`        | `0xCD` (byte) |
| `Instance.ClassDescriptor`     | (existing) |
| `Instance.ClassName`           | (existing) |

These fields line up with the public Hamsternal plugin SDK's `AnimationTrack`
(`AnimationId`, `TimePosition`, `Speed`, `Looped`, `Playing`), which is read the
same way externally.

A track is structurally valid when:

1. `*(track + ClassDescriptor) == AnimationTrack ClassDescriptor`
2. `*(track + 0xA0)` points at an `Animation` instance
3. `*(track + 0xC0)` is a finite, small float (playhead seconds)

## The ActiveAnimations container

`Animator.ActiveAnimations` is **not** a plain `std::vector<AnimationTrack*>` in
this build. The old dump value `0x920` pointed at unrelated heap noise, and an
intermediate guess of `0x830` turned out to be per-track runtime float data
(weight / normalized time), not a pointer.

Instead of trusting one offset, the dumper **discovers it structurally**:

1. Get the `Animator` instance for a spawned `Humanoid`.
2. Resolve the `AnimationTrack` `ClassDescriptor` by scanning the client module
   for the descriptor whose class name is `AnimationTrack` (all descriptors
   share the `Humanoid` descriptor vtable).
3. Scan `Animator + off` for `off` in `0..0x1400` step 8.
4. For each pointer field, read the pointed-to block and count pointers whose
   `ClassDescriptor` equals the `AnimationTrack` descriptor.
5. Reject a candidate when the holder is the Animator itself or another
   `Instance` (see the `0x8` pitfall below), then pick the field that reaches
   the most tracks (ties: lowest offset) and cache it. It is written into
   `offsets.json` as `Offsets.Animator.ActiveAnimations`.

### Pitfall: `Instance.This` is `0x8`

`Instance.This` (offset `0x8`) is an engine self/handle pointer, **not**
animation data. An earlier heuristic ("first field whose target block contains a
track") returned `animator+0x8`, which produced a false positive that validated
only because the handle resolved back into the Animator. The discovery now logs
every candidate as `[animdiag] field +0x.. holder 0x.. self=.. instance=.. tracks=..`
and only accepts `self=0, instance=0` holders. Anything else is ignored, and the
cheat additionally falls back to scanning the Animator block directly when no
container is persisted.

To enumerate the current tracks of a character:

1. `humanoid = Model.Humanoid`
2. `animator = humanoid.Animator`
3. `container = *(animator + ActiveAnimations)` (0 = scan the Animator directly)
4. Scan `container` for `AnimationTrack` instances (same validation as above).

## Attack timing table

`source/claudeai/src/features/deepwoken/anim_times.hpp` holds the calibrated
attack timing table: animation asset id -> hit delay, usable range, and whether
the move is parryable or must be dodged (grabs, unblockables). The values come
from the publicly available AztubHub DeepWoken script's hand-tuned `animTimes`
table, converted from seconds to integer milliseconds and reduced to data so the
external overlay never runs game code.

## Using the track state

`Animation Cues` only treats a track as an attack candidate when it is
**playing** and **not looped** and its playhead just started (`< 0.75s`).
Looped clips are registered as locomotion immediately instead of waiting for
the 1.4 s learning window, which removes false cues from idle/walk/run.

## Diagnostics

The dumper exposes read-only modes (no input, no window changes):

```
nf-offsetdumper.exe --offsets offsets.json --probe
nf-offsetdumper.exe --offsets offsets.json --probe --allow-menu
nf-offsetdumper.exe --offsets offsets.json --animtrack 30
```

`--probe` prints `[refl] ... animator+0x.. -> +0x.. track ...` lines.
`--animtrack` watches live humanoids and prints each character's active
animation asset ids and playhead as they change. It can run without a local
character, so it also works while sitting at character select.

> Note: `--probe` and `--animtrack` are observation only. They never write to
> the Roblox process and never change focus.
