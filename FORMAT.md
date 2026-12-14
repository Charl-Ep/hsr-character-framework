# Character package format

`ParseCharacterPackage` reads a `character.json` descriptor into `CharacterPackage`.

## Minimal external character example

```json
{
  "format": "hksr.character-package",
  "schema": 2,
  "id": "example-character",
  "display_name": "Example",
  "source": {
    "kind": "external",
    "carrier": "exploration",
    "archetype": "girl",
    "appearance": {
      "template_prefab": "Characters/CharacterPrefabs/NPC/Avatar/Klara_00/NPC_Avatar_Girl_Klara_00_Render.prefab",
      "asset_directory": "assets",
      "blendshape": "none",
      "visual_root": "prefab",
      "body_collider": {"center": [0, 0.66, 0], "radius": 0.25, "height": 1.1}
    }
  },
  "presentation": {
    "shoes_type": "barefoot",
    "expression_profile": {
      "graph": {
        "asset": "Characters/GraphEmotion/Avatar_Girl_Klara_00_GraphEmotion.asset",
        "animator": "Main/Root_M/Spine1_M/Spine2_M/Chest_M/Neck_M/Head_M/joint_skin_GRP",
        "face": "Face",
        "mask": "Face_Mask"
      },
      "poses": {"kind": "package", "file": "expressions/poses.json"}
    }
  }
}
```

## Top-level and `source` fields

| Field | Requirement |
|---|---|
| `format` | `hksr.character-package` |
| `schema` | `1`, `2`, or `3` (schema `2`/`3` reject unknown top-level fields; schema `3` adds `skeleton` and `independent_art` for template-free independent characters) |
| `id`, `display_name` | Nonempty strings |
| `source.kind` | `official` or `external` |
| `source.npc_id` | Integer in `1..4294967295` for a map NPC source |
| `source.carrier` | Schema `2`/`3` external packages without `npc_id` or `freestyle`: `exploration` (default) or `direct_visual`. `exploration` creates an exploration carrier with official movement/navigation/gaze; `direct_visual` creates a static visual entity without exploration movement components. |
| `source.archetype` | Optional for `exploration` carrier: `girl`, `boy`, `maid`, `miss`, `lad`, `male`, `kid`, or `lady` (default `girl`). Rejected on `direct_visual` or NPC sources. |
| `source.controller` | Optional schema `2`/`3` object for `exploration` carrier selecting how the exploration `RuntimeAnimatorController` is supplied (`template` default, `art`, or `bundle`, with optional `bind_common` and `clip_overrides`). See [exploration controller guide](docs/exploration-controller.md). |
| `source.freestyle` | Schema `2`/`3` external packages may supply `{ "character", "config" }` to bind an official FreeStyle actor instead of an exploration carrier |
| `source.appearance` | Optional for official sources; required for external sources |
| `action_packages` | Optional array of NPC action package IDs (schema `2`/`3`). For an external `exploration` carrier, omitting `action_packages` automatically associates the framework's built-in `official-<archetype>-npc-actions` package when available; pass `[]` to opt out, or list explicit package IDs. |
| `actions_file` | Optional package-relative path to a character-bundled `npc-actions.json` file (schema `2`/`3`); scoped to this character without requiring a separate directory under `NpcActionPackages/` |
| `presentation` | Optional presentation block (schema `2`/`3`, see below) |
| `local_interaction` | Optional proximity gaze, dialogue and local event rules (schema `2`/`3`, see below) |

## `source.appearance`

| Field | Requirement |
|---|---|
| `template_prefab` | Official prefab path loaded from the local game installation. Mutually exclusive with `art` and `skeleton`. |
| `art` | Schema `2` alternative to `template_prefab`: `{ "bundle": "<relative-path>", "asset": "<address>" }` for a self-contained local Unity AssetBundle. |
| `skeleton` | Schema `3` pure-code independent Art assembly: package-relative path to `skeleton.json` (`format: "hksr.skeleton", schema: 1`), paired with `assets.json` schema `4` and `CPMAT03` standalone materials. |
| `character_config` | Required for map NPC appearance overrides; optional for independent actors |
| `weapon_config` | Optional string |
| `asset_directory` | Required package-relative directory containing `assets.json` (external sources only) |
| `blendshape` | External sources: `none` (default) or `matching_template` (requires compatible topology) |
| `visual_root` | Schema `2`/`3`: `unique_animator` or `prefab` (independent actors default to `prefab`; map NPC sources default to `unique_animator`) |
| `body_collider` | Optional for independent actors: `{ "center": [x, y, z], "radius": r, "height": h }` in model space |

## `presentation`

| Field | Requirement |
|---|---|
| `shoes_type` | Optional nonempty string for exploration carriers (for example `barefoot`, `flat`, `heel`) |
| `foot_scale` | Optional 3-element positive float array `[x, y, z]` for exploration carriers |
| `action_transitions` | Optional map `<action-package-id> -> <action-key> -> { "exit": 0..1, "blend": >=0 }` overriding clip transition timing |
| `expression_profile` | Optional facial expression configuration (see below) |

## `local_interaction`

Optional schema `2` object defining proximity interaction and automatic gaze preferences:

| Field | Requirement |
|---|---|
| `look_at_player` | Optional boolean (default `true` for exploration carriers; explicit `false` suppresses automatic proximity gaze) |
| `distance`, `exit_distance` | Optional positive radii (`exit_distance >= distance`) for proximity entry/exit and auto-gaze range |
| `nameplate` | Optional display title for local interaction UI |
| `start`, `enter`, `exit`, `events`, `dialogue` | Optional state-machine definitions for local events and dialogue branches |

## Model assets (`assets.json`)

Model assets use `format: "hksr.model-assets"` with `schema: 2`, `3`, or `4`:
- Schema `3` adds `secondary_motion`, `pose_drivers`, and optional Unity Mesh AssetBundle entries (`bundle` + `bundle_asset`, which carry BlendShapes).
- Schema `4` targets template-free independent Art (`CPMAT03` standalone materials, explicit per-renderer setup fields `parent_path`, `root_bone_path`, `layer`, `shadow_casting_mode`, `receive_shadows`, `light_probe_usage`, `update_when_offscreen`, `quality`, `local_bounds`; forbids `clone_from`, `material_template_slots`, `material_only_roles`, and `material_source: "template"`).
- Legacy `chara-placement.template-overlay-assets-v1` remains supported with identity material-slot mapping. Unknown fields in supported formats are ignored and logged during loading.

```json
{
  "format": "hksr.model-assets",
  "schema": 4,
  "material_source": "package",
  "materials": "materials.bin",
  "secondary_motion": "secondary-motion.json",
  "pose_drivers": "pose-drivers.json",
  "settings": [
    {
      "id": "skirt",
      "kind": "toggle",
      "label": "Skirt",
      "group": "Clothing",
      "default": true,
      "renderers": ["Skirt"]
    },
    {
      "id": "accessory_style",
      "kind": "choice",
      "label": "Accessory",
      "group": "Clothing",
      "default": "ribbon",
      "options": [
        {"id": "ribbon", "label": "Ribbon", "renderers": ["Ribbon"]},
        {"id": "none", "label": "Hidden"}
      ]
    },
    {
      "id": "body_morph",
      "kind": "slider",
      "label": "Morph",
      "group": "Body",
      "min": 0,
      "max": 100,
      "default": 0,
      "blendshape": {"positive": "Morph.Positive"}
    },
    {
      "id": "spring_scale",
      "kind": "slider",
      "label": "Motion scale",
      "group": "Physics",
      "description": "0 = off, 100 = default",
      "min": 0,
      "max": 200,
      "default": 100
    }
  ],
  "meshes": [
    {
      "renderer": "Body",
      "bundle": "meshes/0-Body.bundle",
      "bundle_asset": "Body_Mesh",
      "vertex_count": 3,
      "index_count": 3,
      "bone_paths": ["Main/Root_M"],
      "submeshes": [3]
    },
    {
      "renderer": "Skirt",
      "directory": "meshes/skirt",
      "vertex_count": 3,
      "index_count": 3,
      "bone_paths": ["Main/Root_M"],
      "submeshes": [3]
    }
  ]
}
```

| Field | Requirement |
|---|---|
| `material_source` | `package` (requires `materials`) or `template` (schema `2`/`3` only; reuses template materials unmodified) |
| `materials` | Package-relative `CPMAT02` (schema `2`/`3`) or `CPMAT03` (schema `4`) binary file when `material_source` is `package` |
| `meshes[]` | Mesh entries: `renderer`, exactly one of `directory` (`.buf` files) or `bundle` + `bundle_asset` (schema `3`/`4` Unity Mesh AssetBundle), `vertex_count`, `index_count`, `bone_paths`, `submeshes`, optional `uv1`, optional `material_template_slots` (schema `2`/`3`), optional `clone_from` (schema `2`/`3`), optional legacy `visibility_label` (synthesizes a `toggle` setting when the renderer is not already controlled by `settings[]`) |
| `material_only_roles[]` | Schema `2`/`3`: `{ "renderer", "slots": [...] }` — retains template mesh/bones and overrides only the listed material slots |
| `secondary_motion` | Schema `3`/`4`: relative path to a [secondary motion](docs/secondary-motion.md) JSON file |
| `pose_drivers` | Schema `3`/`4`: relative path to a `pose-drivers.json` file (`format: "hksr.pose-drivers", schema: 1`) |
| `settings[]` | Unified package settings rendered in the **Package settings** (`外部包设置`) tab and persisted in scene layouts |

### Package settings (`settings[]`)

Each entry declares a UI control and optional runtime bindings. Common fields: `id` (unique nonempty string), `kind` (`toggle`, `slider`, or `choice`), optional `label` (defaults to `id`), optional `group` (collapsible UI section header), optional `description` (tooltip and hint text).

| `kind` | Value type | Specific fields | Bindings |
|---|---|---|---|
| `toggle` | `bool` | Optional `default` (`true`), optional `renderers` (enabled when `true`), optional `off_renderers` (enabled when `false`), optional `shoes_type` / `off_shoes_type` (nonempty strings switching exploration footstep `ShoesType` when `true` / `false`) | Enables/disables listed renderers and optionally updates exploration footstep `ShoesType`; projects to `0`/`1` when referenced by `pose_drivers` |
| `slider` | `float` | Optional `min` (`0`), `max` (`100`), `default` (`clamp(0, min, max)`), optional `blendshape: { "positive", "negative"? }` | Drives named BlendShapes across all loaded meshes when `blendshape` is set; projects directly to its float value when referenced by `pose_drivers` |
| `choice` | `string` | Required nonempty `options: [{ "id", "label"?, "renderers"?, "shoes_type"? }]`, optional `default` (defaults to `options[0].id`) | Shows the selected option's renderers, hides renderers exclusive to unselected options, and optionally updates exploration footstep `ShoesType`; projects to 0-based option index when referenced by `pose_drivers` |

### Pose drivers (`pose-drivers.json`)

Evaluated in the secondary-motion post-update hook (`format: "hksr.pose-drivers", schema: 1`):
- `twist_bones[]`: axial twist decomposition (`follow_child` or `counter_parent`).
- `follower_bones[]`: shortest-arc 3D rotation follower (`ratio`).
- `angle_blendshapes[]`: bone-angle-driven corrective BlendShapes (`start_degrees`, `full_degrees`, `max_weight`).
- `damped_oscillators[]`: analytical frame-rate-independent 2nd-order damped harmonic bone oscillators (`natural_frequency_hz`, `damping_ratio`, `lever_length`, `gain`, `max_degrees`), optionally interpolated across `setting_id` (`setting_min`..`setting_max`) and scaled by `modifiers[]` (`setting_id`, `setting_min`, `setting_pivot`, `setting_max`, and `*_scale_at_min`/`*_scale_at_max`).

Mesh and `material_only_roles` renderer names must be unique and disjoint. In `CPMAT02`/`CPMAT03`, `renderer_role/slot` indexes output roles (`meshes` first, then `material_only_roles`). Mesh buffers are little-endian `position.buf` (float3), `normal.buf` (float3), `tangent.buf` (float4), `color.buf` (RGBA8), `uv0.buf` (float2), optional `uv1.buf` (float2), `bone-weights.buf` (4 float weights + 4 signed 32-bit bone indices), `indices.buf` (UInt16), and `bindposes.buf` (16-float **column-major** Unity matrices).

Private materials and textures retire after renderer restoration and material-consumer drain complete; unmodified `template` materials bypass material drain.

## Independent NPC action packages (`npc-actions.json`)

The framework ships built-in official exploration action packages under `ActionPackages/official-<archetype>-npc-actions/npc-actions.json` (updated alongside `Hksr.CharacterFramework.dll`). User and third-party standalone action packages can be installed at `NpcActionPackages/<directory>/npc-actions.json` beside `Hksr.CharacterFramework.dll` (preserved across upgrades). The worker loads `ActionPackages/` first and then `NpcActionPackages/`; a valid user package with the same ID overrides the built-in entry.

```json
{
  "format": "hksr.npc-action-package",
  "schema": 1,
  "id": "example-actions",
  "display_name": "Example actions",
  "default_transition": {"exit": 0.75, "blend": 0.25},
  "actions": {
    "wave": {
      "display_name": "Wave",
      "indexed_name": "Wave",
      "expected_body": {"start_path": "Animations/Wave.fbx", "loop_path": ""}
    }
  }
}
```

- `display_name` overrides the UI label (defaults to `indexed_name`).
- `default_transition` sets default `{ "exit", "blend" }` transition timing; character packages can override per action via `presentation.action_transitions`.
- Optional `ending` defines a third-phase (`AS`) clip (`indexed_name`, `expected_body`, optional `events`, optional `look_at`). Selecting a three-phase action plays start+loop; selecting it again plays `ending`.
- Optional `look_at` (boolean, default `false`) declares whether automatic proximity gaze remains active while this independent action plays (matching official HSR `FreeStyleAnimZone` default-off allowlist semantics). An `ending` phase inherits the parent action's `look_at` unless overridden. Explicit manual gaze is never overridden.
- Optional `events` attaches sound/effect cues; optional `source_names` maps locales (requiring an `en` fallback) to a source-character label; optional `character_package` scopes an entry to a specific character package ID.
- Character-specific actions can also be bundled inside a character package via `character.json`'s `actions_file` field (using the same `hksr.npc-action-package` schema) instead of installing a separate package under `NpcActionPackages/`.
- Missing action packages report an actor dependency error without blocking model creation.

## Expression profiles

`presentation.expression_profile` binds facial expression playback:

```json
{
  "graph": {
    "asset": "Characters/GraphEmotion/Avatar_Girl_Klara_00_GraphEmotion.asset",
    "animator": "Main/Root_M/Spine1_M/Spine2_M/Chest_M/Neck_M/Head_M/joint_skin_GRP",
    "face": "Face",
    "mask": "Face_Mask"
  },
  "poses": {"kind": "package", "file": "expressions/poses.json"}
}
```

- `graph` constructs an independent expression graph on the inactive private Art (disabling any inherited graph targeting the same `animator`). `graph.bundle` is **optional**: omit it to load `graph.asset` directly from installed game assets, or supply a package-relative bundle path for a custom bundle. `mask` is optional.
- Alternatively, `graph_asset` (without `graph`) binds an official graph already present on an official Art prefab.
- `poses` selects either `{ "kind": "package", "file": "expressions/poses.json" }` (`format: "hksr.expression-poses", schema: 1` with ordered `brow`/`eye`/`mouth` track entries `{ "clip", "left_weight", "right_weight" }`) or `{ "kind": "official", "asset": "<path>" }`.

## Layout persistence

File-backed external packages persist their canonical manifest path and package ID in layout version 2, along with logical NPC package action keys, requested expression selection, follow state, and non-default `package_settings` values (legacy `hidden_model_parts` from v2.1.0 layouts remains readable). Restoration re-reads the current manifest and CPU assets on the worker (deduplicating identical packages within a layout load) without storing binary asset snapshots in layouts.

Critical manifest/mesh failures abort layout replacement while preserving existing actors and the prior working layout. Missing optional action packages or expression definitions preserve requested keys and report actor-level diagnostics without blocking model creation.
