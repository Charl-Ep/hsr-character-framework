# Secondary motion assets

Model-assets schema `3` accepts an optional `secondary_motion` relative file path. The worker loads the rig into immutable owned data alongside meshes and textures so no file I/O occurs during Art assembly.

The referenced JSON uses `format: "hksr.secondary-motion"`, `schema: 1`, and four arrays (plus optional `segment_contact`):

| Array | Required fields |
|---|---|
| `nodes` | `id`, `path`, `parent`, `local_position[3]`, `local_rotation[4]` (`xyzw`), `local_scale[3]` |
| `spring_bones` | `node`, `child`, `chain`, `bone_tag` (`hair` or `cloth`), `bone_axis[3]`, `radius`, `root_offset_blend`, `use_each_bone_force_settings`, `stiffness`, `drag`, `spring_force[3]`, `dynamic_ratio`, `threshold`, `colliders[]` |
| `chains` | `id`, `root`, `table_parameters: {root_offset_blend, dynamic_ratio, stiffness, drag}`, optional `reference_profile: {template_root}` |
| `colliders` | `id` and either `existing_anchor` or authored capsule fields |

Unrecognized fields are ignored and logged during package loading.

## Hierarchy, colliders and profiles

- Paths are relative to the cloned Art Transform; official anchor nodes are never moved, and node order need not be topological.
- Spring bones form connected linear chains with explicit child endpoints (terminal nodes carry no `SpringBone`). Mesh `bone_paths`, bindposes and weights must match this authored rest pose.
- An existing collider uses `{id, existing_anchor}` (exact Transform carrying one `SpringCollider`; descendants do not match). An authored collider uses `{id, node, type: "capsule", radius, height, offset[3], rotation_degrees[3]}`.
- `reference_profile` is **optional**:
  - When present, `reference_profile.template_root` selects a unique original `SpringManager` table row by Art-relative path or unique name, cloning its curves and tag while overriding `table_parameters` and preserving existing template bones/rows.
  - When all chains omit `reference_profile` and no colliders reference `existing_anchor`, the rig is self-contained: the SDK creates a `SpringManager` if absent, or cleanly replaces an inherited template `SpringManager`'s `springBones`, `TableList` and `rootTransforms` with the authored rig.

## Lifecycle

The rig prepares only on an inactive private Art before Supply. Construction failures retire the unsupplied staging hierarchy and report the failed epoch without per-frame retries. Attached nodes follow official Art destruction; active official Arts cannot be modified in place.

## Segment contact

Optional `segment_contact` applies post-update bone-segment contact correction after standalone Spring simulation writes its pose. It accepts either a **single zone object** or a **non-empty array of zone objects** (for independent cloth zones such as a skirt ring plus an open cloak/coat panel):

| Field | Requirement |
|---|---|
| `basis` | Art-relative Transform parenting the selected cloth roots |
| `chains` | Ordered array of `{ "id", "outward": [x, y, z] }` (basis-local outward vectors; all chains in a zone must share the same node count including terminal nodes; at least 3 chains when `closed` is `true`, at least 2 when `closed` is `false`) |
| `colliders` | Array of authored capsule collider IDs from `colliders[]` |
| `bridges` | Optional array of cross-bone capsules `{ "first": { "bone", "offset": [x, y, z] }, "second": { "bone", "offset": [x, y, z] }, "radius": r }` (each offset local to its bone) |
| `closed` | Optional boolean (default `true`): `true` closes the ring between the last and first chain (skirts/dresses); `false` builds an open strip without a closing wall between the ends (cloaks/aprons/split coat panels) |
| `margin` | Optional non-negative clearance margin in meters (`>= 0`, default `0.005`) |
| `drape` | Optional non-negative gravity drape stiffness (`0..1`, default `0.08`; `0` disables gravity drape relaxation) |
| `smoothing` | Optional 60 Hz reference temporal smoothing base (`0..0.98`, default `0.90`; frame-rate normalized by real frame delta; `0` disables temporal filtering) |

Unknown fields in `segment_contact` are reported during package loading. Corrections adjust local rotations on the private Art, reset temporal state automatically on placement/teleport, and detach before model release; invalid optional contact data is reported independently of the native spring rig.
