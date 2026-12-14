# Character Framework

Windows x64 character-management mod built on [HksrApi](https://github.com/Charl-Ep/hsr-api) and hosted by [Hksr.ModHost](https://github.com/Charl-Ep/hsr-mod-host). It manages official NPCs, players, skins, combat monsters, and external character packages, including actions, expressions, model parts, placement, automatic follow/formations, gaze, and per-map layouts.

The in-game menu opens with **Alt+H**. [HTTP/SSE](docs/http-api.md) provides external control through the same application service.

## Behavior and risks

This is an unofficial third-party mod. It loads into the game process through `Hksr.ModHost.dll` and `Hksr.Api.dll`, reads and modifies in-process state, and hooks internal game interfaces to create and control additional characters and their presentation. Layouts and settings are stored in the mod directory; runtime logs are written to `HksrModHost/logs/`.

> [!CAUTION]
> The project is provided as is, without guarantees of safety, stability, compatibility or account safety. Review applicable game and platform rules and back up important data before use. **You decide whether to use this mod and assume the resulting risks and consequences. Do not use it if you cannot accept these risks.**

## Install and use

1. Install [Hksr.ModHost](https://github.com/Charl-Ep/hsr-mod-host/releases/latest) and place `Hksr.Api.dll` + `api-manifest.json` from [HksrApi](https://github.com/Charl-Ep/hsr-api/releases/latest) inside the `HksrModHost/` folder.
2. Download `CharacterFramework-<version>-win64.zip` from [Releases](https://github.com/Charl-Ep/hsr-character-framework/releases/latest) and extract the `CharacterFramework/` folder next to `HksrModHost/` (e.g. under `SRMI/Mods/`).
3. In XXMI Launcher, select Star Rail / SRMI → **Settings → Advanced → Custom Libraries → Inject Libraries** and add only `Hksr.ModHost.dll`. Launch the game, press **F7** to manage mods/updates, and press **Alt+H** in exploration.

Full instructions: [简体中文](README.zh-CN.md) / [English](README.en.md).

## Development

- [Build and package](BUILDING.md)
- [Modules](docs/modules.md)
- [Application commands and snapshots](docs/application-services.md)
- [Source resolution](docs/source-policy.md)
- [Character packages](FORMAT.md) and [secondary motion](docs/secondary-motion.md)
- [Presentation profiles](docs/presentation-profiles.md)
- [Script interfaces](docs/script-api.md)
- [Task runtime](docs/task-runtime.md) and [visual execution](docs/visual-programs.md)
- [Rendering operations](docs/rendering-operations.md) and [effect layouts](docs/effect-layouts.md)
- [Localization](docs/localization.md)
- [Dependencies](docs/dependencies.md)
- [Contributing](CONTRIBUTING.md)

## License

[WTFPL v2](LICENSE). Dependency licenses accompany the package.
