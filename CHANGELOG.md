# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- **Air Swing** module: swings the arm when an attack press hits nothing (a whiff), which vanilla Bedrock skips. A short configurable window (default 80 ms) lets a real entity attack, block break, or item use keep its own swing without a double animation; container and chat taps are ignored. Works with mouse clicks and with the on-screen attack button (hooked at the launcher's synthetic primary-button call). World taps do not swing unless the optional **Air Tap** toggle is enabled (camera drags, hotbar taps, and HUD-control taps stay filtered). Uses the game's own `LocalPlayerSwing` path with `SwingSource::Attack`.
- **Air Swing world hold-to-attack blocked**: the launcher's PointerGesture converts a finger held on the world for 350 ms (and MENU-mode taps) into a primary mouse press, which the game attacks — and swings on — natively. The attack-button hook now holds those world-origin presses and releases back while the module is enabled, so only the on-screen attack button (stack-verified) reaches the game as an attack. A temporary on-screen diagnostics line (`btn`/`wrld`/`mouse`/`tap` counters and the last press origin) shows where each press came from during testing.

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
