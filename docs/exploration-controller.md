# Exploration Animator Controller

External characters using `source.carrier: "exploration"` drive exploration locomotion (`StandBy`, `Walk`, `Run`, `FastRun`, slopes, turns, and starts/stops) through a single-layer `Base Layer` state machine.

`character-framework` supports both:

1. **Generic template + runtime common-clip binding (default)** — reuses the framework's shipped single-layer template (`Assets/exploration-base-controller.bundle`) and binds its 26 locomotion slots at runtime to the local game client's shared `00_Common` animation set for `source.archetype` (`male`, `lady`, `lad`, `miss`, `maid`, `boy`, `girl`, `kid`), with optional per-slot overrides.
2. **Author-supplied controller (`art` or `bundle`)** — lets a character package preserve a controller already embedded in `appearance.art` or load a standalone UnityFS6 `.bundle` controller (with optional `bind_common` and `clip_overrides`).

## `source.controller` options (`character.json` schema 2)

`source.controller` is valid only when `source.carrier` is `"exploration"`.

| Field | Type | Meaning |
|---|---|---|
| `mode` | `"template"` \| `"art"` \| `"bundle"` | Defaults to `"template"` (or `"bundle"` when `bundle` is specified without `mode`). |
| `bundle` | relative path | Required in `"bundle"` mode; rejected in `"template"` and `"art"` modes. |
| `asset` | string | Unity asset address inside `bundle` (required in `"bundle"` mode). |
| `bind_common` | boolean | Whether to bind the 26 `00_Common` archetype locomotion slots (`true` by default for `"template"`, `false` by default for `"art"` and `"bundle"`). |
| `clip_overrides` | object | Map from slot key (e.g. `"StandBy"`, `"Walk"`, `"Run"`, or exact clip name) to either a client logical asset path string or `{ "bundle": "<relative-path>", "asset": "<address>" }`. |

### Mode 1: Generic template (default)

Omit `source.controller` to use the framework template with the archetype's shared `00_Common` locomotion clips, or specify `clip_overrides` to replace individual slots:

```json
"source": {
  "kind": "external",
  "carrier": "exploration",
  "archetype": "girl",
  "controller": {
    "mode": "template",
    "clip_overrides": {
      "StandBy": { "bundle": "clips/locomotion.bundle", "asset": "assets/clips/standby.anim" }
    }
  }
}
```

### Mode 2: Embedded controller in `appearance.art`

Preserves the `RuntimeAnimatorController` already bound to the art prefab's `Animator` without replacing it:

```json
"source": {
  "kind": "external",
  "carrier": "exploration",
  "archetype": "girl",
  "controller": { "mode": "art" }
}
```

Add `clip_overrides` (or `bind_common: true`) only if you want the runtime to wrap the embedded controller in an `AnimatorOverrideController`.

### Mode 3: Standalone external controller bundle

Loads a standalone controller `.bundle` from the character package:

```json
"source": {
  "kind": "external",
  "carrier": "exploration",
  "archetype": "kid",
  "controller": {
    "mode": "bundle",
    "bundle": "controllers/exploration.bundle",
    "asset": "assets/my-char/exploration.controller",
    "bind_common": false
  }
}
```

## Available locomotion slot keys

The 26 common locomotion slots bound in `template` mode (and opt-in `bind_common: true`) are:

- Core: `StandBy`, `Walk`, `Run`, `FastRun`
- Slopes: `WalkDown30`, `WalkUp30`, `RunDown30`, `RunUp30`
- Idle turns: `Turn_45_R`, `Turn_90_R`, `Turn_180_R`, `Turn_180_L`, `Turn_90_L`, `Turn_45_L`
- Starts, stops, and running turns: `Run_BS_L`, `Run_BS_R`, `WalkStop_L`, `WalkStop_R`, `RunStop_L`, `RunStop_R`, `FastRunStop_R`, `Run_TurnLeft_L`, `Run_TurnLeft_R`, `Run_TurnRight_L`, `Run_TurnRight_R`, `FastRun_TurnRight_L`
- FreeStyle slots (placeholder-only by default, overrideable via `clip_overrides`): `FreeStyle_Sequence1`..`FreeStyle_Sequence4`

## Offline controller bundle generator

`tools/build_exploration_controller.py` builds the framework's default `assets/exploration-base-controller.bundle` and can also generate standalone UnityFS6 exploration controller bundles from `tools/exploration-base-controller.spec.json`:

```powershell
py -3.11 character-framework/tools/build_exploration_controller.py
py -3.11 character-framework/tools/build_exploration_controller.py --verify
py -3.11 character-framework/tools/build_exploration_controller.py `
    --output my-character/controllers/exploration.bundle `
    --asset-address assets/my-character/exploration.controller `
    --controller-name MyChar_Exploration_AniController
```

Pass `--no-game-behaviours` to omit the optional game `StateMachineBehaviour` attachments when building a pure engine-only controller.
