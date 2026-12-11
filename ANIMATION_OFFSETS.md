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
| `Instance.ClassDescriptor`     | (existing) |
| `Instance.ClassName`           | (existing) |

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
4. For each pointer field, read the pointed-to block and look for a pointer
   whose `ClassDescriptor` equals the `AnimationTrack` descriptor.
5. The first matching field offset is the active-animation container slot; it is
   cached and written into `offsets.json` as
   `Offsets.Animator.ActiveAnimations`.

To enumerate the current tracks of a character:

1. `humanoid = Model.Humanoid`
2. `animator = humanoid.Animator`
3. `container = *(animator + ActiveAnimations)`
4. Scan `container` for `AnimationTrack` instances (same validation as above).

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
