# Character Framework usage

[简体中文](README.zh-CN.md)

Windows x64, D3D11, Honkai: Star Rail 4.7.0. The package contains `Hksr.Api.dll` and `Hksr.CharacterFramework.dll` and requires the Microsoft Visual C++ x64 runtime.

## Behavior and risks

This is an unofficial third-party mod. It loads `Hksr.Api.dll` and `Hksr.CharacterFramework.dll` into the game process, reads and modifies in-process state, and hooks and calls internal game interfaces to create and control additional characters and their presentation. Layouts, settings and logs are stored in the mod directory.

> [!CAUTION]
> The project is provided as is, without guarantees of safety, stability, compatibility or account safety. Review applicable game and platform rules and back up important data before use. **You decide whether to use this mod and assume the resulting risks and consequences. Do not use it if you cannot accept these risks.**

## Install and launch

1. Download `CharacterFramework-<version>-win64.zip` from [Releases](https://github.com/Charl-Ep/hsr-character-framework/releases/latest). It includes both DLLs.
2. Close the game and extract the complete `CharacterFramework` folder to a permanent, writable location. Preserve the folder structure and keep both DLLs together.
3. Select Star Rail / SRMI in XXMI Launcher. Open **Settings → Advanced → Custom Libraries**, enable **Inject Libraries**, and enter the full DLL paths in this order, one per line:

   ```text
   D:\Mods\CharacterFramework\Hksr.Api.dll
   D:\Mods\CharacterFramework\Hksr.CharacterFramework.dll
   ```

4. Replace the example paths with your own and launch through XXMI Launcher. Confirm these DLLs if prompted for trust. Enter exploration and press **Alt+H** to open the manager.

Register one copy. Update the injection paths if you move the folder. Layouts, settings and logs are stored beside the DLLs. Close the game before updating and preserve `Layouts`, `NpcActionPackages`, `formations.json`, `external-packages.json`, `ui-settings.cfg` and `http-settings.cfg`.

## Runtime behavior

- **Alt+H** shows or hides the manager.
- **Camera presentations** toggles additional characters' camera-space and 2D effects. It is off by default and saved automatically.
- Sources include official NPCs, official players, official skins, and external character packages imported via `character.json` (with recent-package quick loading). Player sources switch exploration/battle models with the selected action domain.
- The menu creates/deletes instances and controls actions (with smooth transitions and action-level gaze gating), expressions (for official NPCs, official players/skins, and external packages), model part visibility, placement, follow mode (with formations) and gaze.
- Player sources load their character's packaged scripts. Task inputs select branches and targets.
- Y movement disables ground snapping; Snap restores it. NPC behavior or follow navigation may also control movement.
- Gaze supports automatic mode, character targets and world points. A maximum distance of zero adds no distance limit.
- The manager lists characters on the current map. Each map has its own working layout and named snapshots (including external package locators, actions, expressions and part visibility). Its working layout is restored on return or restart; actions resume from their beginning.
- The interface follows the game's text language; unsupported languages use English.

The features focus on character animation and visual effects. Some presentations are incomplete; omissions are listed per task. Recognized camera/environment tasks are restricted by default; initial resource loading can stall the frame.

## Integration

[HTTP/SSE](docs/http-api.md) is disabled by default. To configure it, copy `http-settings.example.cfg` to `http-settings.cfg` and edit that file.

[Character packages](FORMAT.md) and [Secondary motion](docs/secondary-motion.md) document external character packages, built-in archetype action packages (`ActionPackages/`), and user action packages (`NpcActionPackages/`). [Application services](docs/application-services.md) describe command results and persistence. [Presentation profiles](docs/presentation-profiles.md) configure phase idle and action completion.

Scripts are loaded from `Scripts/**/*.script.json`. See the [Script API](docs/script-api.md) for the file format.

`framework-runtime.log` records startup, commands and errors and is overwritten on launch. Preserve it when diagnosing an issue. To disable the mod, remove both Extra Libraries entries with the game closed.

## License

[WTFPL v2](LICENSE). Dependency notices are in `licenses/`.
