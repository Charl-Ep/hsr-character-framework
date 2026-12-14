# Character Framework usage

[简体中文](README.zh-CN.md)

Windows x64, D3D11, Honkai: Star Rail 4.8.0, Microsoft Visual C++ x64 runtime, [Hksr.ModHost](https://github.com/Charl-Ep/hsr-mod-host), and [Hksr.Api](https://github.com/Charl-Ep/hsr-api).

## Behavior and risks

This is an unofficial third-party mod. It loads into the game process through `Hksr.ModHost.dll` and `Hksr.Api.dll`, reads and modifies in-process state, and hooks internal game interfaces to create and control additional characters and their presentation. Layouts and settings are stored in the mod directory; runtime logs are written centrally under `HksrModHost/logs/`.

> [!CAUTION]
> The project is provided as is, without guarantees of safety, stability, compatibility or account safety. Review applicable game and platform rules and back up important data before use. **You decide whether to use this mod and assume the resulting risks and consequences. Do not use it if you cannot accept these risks.**

## Install and launch

1. Install [Hksr.ModHost](https://github.com/Charl-Ep/hsr-mod-host/releases/latest) and place `Hksr.Api.dll` and `api-manifest.json` from [Hksr.Api](https://github.com/Charl-Ep/hsr-api/releases/latest) into the `HksrModHost` folder.
2. Download `CharacterFramework-<version>-win64.zip` from [Releases](https://github.com/Charl-Ep/hsr-character-framework/releases/latest) and extract the `CharacterFramework` folder beside `HksrModHost` (for example under `SRMI/Mods/`).
3. Select Star Rail / SRMI in XXMI Launcher. Open **Settings → Advanced → Custom Libraries**, enable **Inject Libraries**, and register only `Hksr.ModHost.dll`:

   ```text
   D:\Mods\HksrModHost\Hksr.ModHost.dll
   ```

4. Launch through XXMI Launcher. Press **F7** at the login screen or in-game to manage plugins and updates, and press **Alt+H** in exploration to open the character manager.

Updates can be applied through the F7 panel (automatically preserving `Layouts`, `NpcActionPackages`, `formations.json`, `external-packages.json`, `ui-settings.cfg`, and `http-settings.cfg`) or manually with the game closed.

## Runtime behavior

- **Alt+H** shows or hides the manager.
- **Camera presentations** toggles additional characters' camera-space and 2D effects. It is off by default and saved automatically.
- Sources include official NPCs, official players, official skins, official combat monsters (filterable by rank), and external character packages imported via `character.json` (including Schema 3 assembly and recent-package quick loading). Player sources switch exploration/battle models with the selected action domain.
- The menu creates/deletes instances and controls actions (with smooth transitions and action-level gaze gating), expressions (for official NPCs, official players/skins, and external packages), package settings and part visibility, placement, follow mode (with formations) and gaze.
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

Logs are collected by `Hksr.ModHost` in `HksrModHost/logs/hksr-latest.log` with automatic session rotation (click **Open Logs** in the F7 panel). To disable the mod, uncheck it in the F7 panel and restart, or rename the folder to `DISABLED-CharacterFramework`.

## License

[WTFPL v2](LICENSE). Dependency notices are in `licenses/`.
