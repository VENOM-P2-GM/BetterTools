# BetterTools

Utility, HUD, and visual modules for Minecraft Bedrock on Android — a native mod for [LeviLauncher](https://github.com/LiteLDev/LeviLaunchroid), built, released, and installable as a [`lip`](https://github.com/LiteLDev/lip) package from **this repository**.

## Introduction

BetterTools is an open-source native mod for Minecraft Bedrock on Android, made for LeviLauncher and Preloader. It adds a collection of visual, HUD, and utility modules configured in-game through LeviLauncher's mod menu, and provides a small C++ SDK and typed event system for native mod development.

This repository is where BetterTools is packaged and published: every version is a GitHub release of `BetterTools.mcmod` here, and the package id is `github.com/VENOM-P2-GM/BetterTools`.

## Installation

### With lip

```sh
lip install github.com/VENOM-P2-GM/BetterTools
```

The same package also appears in LeviLauncher's **Resource Hub → LeviMC**.

### Manually

1. Install [LeviLauncher](https://github.com/LiteLDev/LeviLaunchroid).
2. Download `BetterTools.mcmod` from the [latest release](https://github.com/VENOM-P2-GM/BetterTools/releases/latest) of this repository.
3. Import the package from LeviLauncher's mod manager and enable it.
4. Launch Minecraft through LeviLauncher.

## Modules

BetterTools ships 12 modules, all configurable at runtime with persistent settings:

**Visual:** Block Outline, Hitbox, HitRange, Damage Circle, Jump Circle, Wings

**HUD:** BetterF3, ArmorHUD, Crosshair, Inventory HUD

**Misc:** HitSound, Command Hotkey

**Block Outline** highlights the block under your crosshair with configurable volumetric 3D edge rails and a selected-face fill. Customize the colors, rail thickness, slight expansion, opacity, and optional rainbow or pulse animation. It only changes the visual indicator.

**Hitbox** can display separate player, mob, and item/non-mob boxes. It includes optional box smoothing, adjustable line thickness, crosshair highlighting, and solid-block occlusion when the game block query is available. The overlay does not modify collisions or attack reach.

**HitRange** draws a flat circle on the ground around the local player and nearby players, matching the hit-range indicator concept from popular PvP resource packs. A **green** circle means the target is within your hit range, while a **red** circle means it is out of range. The reach is fixed at **3.0 blocks** (not configurable); colors, line thickness, opacity, optional mob targets, and a see-through occlusion toggle are still adjustable. The overlay does not modify collisions or attack reach.

**Damage Circle** and **Jump Circle** draw animated rings around the local player — on taking damage and on jumping — with configurable colors, thickness, and opacity.

**Wings** renders a wing model on the player's back with several designs (Angel, Demon, Dragon, Fairy, and more), color controls, and flap speed.

**BetterF3** adds a movable, configurable F3-style overlay in compact, color-coded left/right columns. It reports the Bedrock version, FPS/frame time, game tick/TPS, precise and block coordinates, chunk-relative and chunk coordinates, facing, yaw/pitch, dimension, movement speed, world time/day, weather, combined light level, highest solid block, nearby player/mob counts, and crosshair block/entity details. Its system column shows OS, system memory, process RSS, CPU, display resolution, GPU vendor/renderer, and graphics API/driver strings. Toggle each group, tune the colors and line backgrounds, and position both columns in the HUD editor. Java/JVM heap, Fabric renderer settings, packet counters, chunk-cache internals, and sound/particle counters are not exposed by the Bedrock client APIs used here, so the overlay reports Bedrock-native equivalents where available instead of inventing those values.

**ArmorHUD** and **Inventory HUD** show equipment and inventory on screen with sizing, spacing, and color options; the Inventory HUD includes a shulker box preview.

**Crosshair** replaces the vanilla crosshair with styles such as Cross, Dot, Circle, and Brackets, each with color options.

**HitSound** plays a custom sound when you land a hit; **Command Hotkey** adds touch buttons that run chat commands.

## System Requirements

- Android 9 or newer
- 64-bit ARM device (`arm64-v8a`)
- [LeviLauncher](https://github.com/LiteLDev/LeviLaunchroid)
- A Minecraft Bedrock version supported by the BetterTools release you are using

## Development Setup

Requirements: Android NDK r28c, xmake, Python 3.

Build for Android ARM64:

```sh
xmake f -y -p android -a arm64-v8a -m release --ndk=/path/to/android-ndk-r28c --ndk_sdkver=28 --ndk_stdcxx=c++_shared
xmake -r -y
```

The release build produces `libBetterTools.so` and `BetterTools.mcmod` in the xmake target directory. The package includes a root `manifest.json` generated from `include/bettertools/Version.hpp`.

Releases are built automatically: pushing a `v*` tag runs the [release workflow](.github/workflows/release.yml), which builds `BetterTools.mcmod` and attaches it to the GitHub release. The tag must match `version` in [`lip.toml`](lip.toml).

Example event subscription from another native mod:

```cpp
#include <bettertools/BetterTools.hpp>

bettertools::events::RuntimeListener<bettertools::events::LocalPlayerTickEvent> listener(
    [](auto& event) {
        if (!event.player) return;
        auto position = event.player->position();
    }
);
```

## Usage Guidelines

Do not use LeviLauncher or BetterTools to violate Mojang or Microsoft's user agreements.

**Disclaimer:** The authors and contributors of BetterTools and LeviLauncher are not responsible for bans, damages, or issues arising from the use of this software. Use it at your own risk and in accordance with Minecraft's terms of service.

## Credits & Acknowledgements

BetterTools is maintained, packaged, and released by **VENOM P2 GM** from this repository, continuing the original project credited to [RadiantByte](https://github.com/RadiantByte) (via [QYCottage/BedrockTools](https://github.com/QYCottage/BedrockTools)).

Special thanks to [dreamguxiang](https://github.com/dreamguxiang) for helping make this mod possible, and to [Kashifro](https://github.com/Kashifro) for the shulker box preview.

Built for [LeviLauncher](https://github.com/LiteLDev/LeviLaunchroid).

## Contact

Discord: [discord.gg/rMgdpTFFVg](https://discord.gg/rMgdpTFFVg)

**Report issues:** [open an issue](https://github.com/VENOM-P2-GM/BetterTools/issues) in this repository.

## License

BetterTools is licensed under the [MIT License](LICENSE).
