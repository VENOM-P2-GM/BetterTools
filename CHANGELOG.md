# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.5.12] - 2026-12-20

### Added

- `ItemInHandRenderOffhandItem` signature: first non-empty pattern, taken from the 1.26.71 manual finder (candidate VA `0xADBA360`, evidence: string xref `context.player_offhand_arm_height` plus shared callees with the other `ItemInHandRenderer` functions). No module consumes this id yet, so the candidate cannot affect current features — validate on device before wiring a feature to it.

### Changed

- Verified every active signature against Minecraft Bedrock 1.26.71's `libminecraftpe.so` (build `c49cfa3e05869104c8915406b8865945b9d9c8a7`): all 228 non-empty patterns resolve to exactly one location (`OK_EXACT`), and all 247 offset constants have evidence (`NOT_FOUND`: 0). No pattern or offset changes were required for 1.26.71.
- `RaknetUpdate` intentionally stays empty: the manual finder only produced unrelated name matches (cohtml/v8/webrtc `*Update*` symbols). A real signature still needs targeted reverse engineering.

## [1.5.11] - 2026-12-15

### Changed

- Rewrote the README to describe this repository: `lip install github.com/VENOM-P2-GM/BetterTools`, manual install from this repo's releases, and the 11 modules actually registered in the code.
- README credits now cover only the code present in this repository, with the original project lineage acknowledged.

## [1.5.10] - 2026-12-14

### Added

- Initial public release as a `lip` package for LeviLauncher (`lip install github.com/VENOM-P2-GM/BetterTools`).
- 50 configurable modules across visual, HUD, player, and utility categories.
- Block Outline, Hitbox, and HitRange visual overlays with color, thickness, opacity, and animation options.
- Public C++20 SDK headers for Minecraft wrappers, offsets, signatures, and utilities.
- Typed event system with runtime subscriptions for other native mods.
- LeviLauncher mod-menu integration with persistent configuration.
- Release workflow that builds `BetterTools.mcmod` on every `v*` tag and attaches it to the GitHub release.
