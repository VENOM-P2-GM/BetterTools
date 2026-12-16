# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- Added Bedrock-native BetterF3 telemetry for game tick/TPS, chunk-relative coordinates, world time, weather, brightness, highest solid block, nearby entities, target block details, OS memory/process RSS, CPU, display, and GPU/graphics API details.
- Added independent BetterF3 information-group settings, world-formatting/scanner/system-memory tests, and SDK tests for invalid-address reads and coordinator traversal.

### Changed

- Restyled BetterF3 as a compact, color-coded overlay with translucent per-line backgrounds, section spacing, shadows, and independently placeable left/right columns. Java/JVM-only counters are represented by Bedrock-native equivalents where available; unavailable client internals are not fabricated.
- Hardened `Block::fullName()` and `RenderChunkCoordinator` access with kernel-mediated safe reads, bounded string copying, and cycle-limited coordinator traversal; unreadable memory fails closed instead of being dereferenced.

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
