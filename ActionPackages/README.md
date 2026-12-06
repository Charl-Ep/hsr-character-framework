# Built-in Action Packages

This directory holds framework-bundled official exploration action packages (`official-<archetype>-npc-actions/npc-actions.json`).

- Updated automatically alongside `Hksr.CharacterFramework.dll`.
- External exploration characters (`source.carrier: "exploration"`) automatically inherit `official-<archetype>-npc-actions` when `action_packages` is omitted in `character.json` (and may opt out with `"action_packages": []` or override explicitly).
- User and third-party standalone action packages live in the sibling `NpcActionPackages/` directory (preserved across framework upgrades); a valid user package with the same ID overrides the built-in package.
- Currently included: `official-girl-npc-actions` (51 shared Girl exploration actions, including three-phase BS/Loop/AS actions and `look_at` annotations). Additional body archetypes (`boy`, `maid`, `miss`, `lad`, `male`, `kid`, `lady`) follow the same `official-<archetype>-npc-actions` naming convention.
