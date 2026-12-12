# BetterTools

## Introduction

BetterTools is an open-source native mod for Minecraft Bedrock on Android, made for [LeviLauncher](https://github.com/LiteLDev/LeviLaunchroid). It adds a collection of visual, HUD, player, and utility modules while also providing a small C++ SDK and event system for native mod development.

The source is public so people can study how a real LeviLauncher mod is structured, learn from it, and use the SDK as a starting point for their own mods.

## Features

- Native C++20 mod built for LeviLauncher and Preloader
- 11 configurable modules
- Public headers for Minecraft wrappers, offsets, signatures, and utilities
- Typed event system with runtime subscriptions for other native mods
- LeviLauncher mod-menu integration and persistent configuration
- Open-source and designed to be practical to extend

## Modules

**Visual:** Hitbox, HitRange, Wings, Jump Circle, Damage Circle

**HUD:** ArmorHUD, Crosshair, Inventory HUD

**Misc:** Hit Sound, Command Hotkey, CommentKey

**CommentKey** sends saved chat messages via keyboard shortcuts or on-screen buttons. The experimental sender is restricted to the specific Android arm64 Minecraft 1.26.70 build with GNU build ID `c49cfa3e05869104c8915406b8865945b9d9c8a7`. Other builds fail closed. Chat sending on this build has not yet been verified in-game; commands should use Command Hotkey instead.

**Hitbox** can display separate player, mob, and item/non-mob boxes. It includes optional box smoothing, adjustable line thickness, crosshair highlighting, and solid-block occlusion when the game block query is available. The overlay does not modify collisions or attack reach.

**HitRange** draws a flat circle on the ground around the local player and nearby players, matching the hit-range indicator concept from popular PvP resource packs. A **green** circle means the target is within your hit range, while a **red** circle means it is out of range. The reach is fixed at **3.0 blocks** (not configurable); colors, line thickness, opacity, optional mob targets, and a see-through occlusion toggle are still adjustable. The overlay does not modify collisions or attack reach.

## System Requirements

- Android 9 or newer
- 64-bit ARM device (`arm64-v8a`)
- [LeviLauncher](https://github.com/LiteLDev/LeviLaunchroid)
- A Minecraft Bedrock version supported by the BetterTools release you are using

## Installation

1. Install LeviLauncher.
2. Download the latest `BetterTools.mcmod` release.
3. Import the package from LeviLauncher's mod manager and enable it.
4. Launch Minecraft through LeviLauncher.

## Development Setup

Requirements:

- Android NDK r28c
- xmake
- Python 3

Build for Android ARM64:

```sh
xmake f -y -p android -a arm64-v8a -m release --ndk=/path/to/android-ndk-r28c --ndk_sdkver=28 --ndk_stdcxx=c++_shared
xmake -r -y
```

The release build produces `libBetterTools.so` and `BetterTools.mcmod` in the xmake target directory. The package includes a root `manifest.json` generated from `include/bettertools/Version.hpp`.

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

## Contributing

Pull requests are highly appreciated. Keep changes focused, preserve the existing project structure, and test changes against the intended Minecraft version before submitting them.

## Usage Guidelines

Do not use LeviLauncher or BetterTools to violate Mojang or Microsoft's user agreements.

**Disclaimer:** The authors and contributors of BetterTools and LeviLauncher are not responsible for bans, damages, or issues arising from the use of this software. Use it at your own risk and in accordance with Minecraft's terms of service.

## Credits & Acknowledgements

BetterTools is made by [RadiantByte](https://github.com/RadiantByte).

Special thanks to [dreamguxiang](https://github.com/dreamguxiang) for helping make this mod possible.

The motion blur uses native Android GLES integration inspired by the camera-reprojection shader in [Natural Motion Blur](https://github.com/ItsPasi/natural-motionblur-fabric/tree/1.20.6). It is a rewritten implementation.

Thanks to [Kashifro](https://github.com/Kashifro) for the Shulker Preview and Tablist modules.

Built for [LeviLauncher](https://github.com/LiteLDev/LeviLaunchroid).

## Contact

Discord: [discord.gg/rMgdpTFFVg](https://discord.gg/rMgdpTFFVg)

**Report Issues:** Open an issue in this GitHub repository.

## License

BetterTools is licensed under the [MIT License](LICENSE).
