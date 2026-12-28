# Changelog

All notable changes to **TitanTrainer** will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.1.0] - 2026-12-28

### Added
- Initial **TitanTrainer** BakkesMod plugin (`TitanTrainer.dll`) for offline Rocket League training (Epic & Steam via `-noeac`).
- **Rust replay extractor** (`tools/extractor`) powered by `boxcars` to parse `.replay` files, isolate a target player/bot (default: `Titan`), interpolate frames to 60 Hz, detect movement segments, and export pedagogical drill JSONs.
- **3D Wireframe Ghost Car** rendered over Free Play with ground trajectory, velocity arrow, and numbered key-step markers.
- **Dual Input HUD** supporting both **Controller** and **Keyboard/Mouse** displays (auto-detected or manually selectable).
- **Pedagogical Training Modes**:
  - *Step-by-Step*: auto-pauses at each key action so you can digest the mechanics slowly.
  - *Guided Slow-Mo*: synchronized ghost playback at configurable `sv_soccar_gamespeed`.
  - *Adaptive Progression*: automatically increases speed by `+0.10x` after consecutive runs at or above the accuracy threshold.
- In-game **ImGui menu** (drill selector, mode toggle, speed & ghost offset sliders, visual toggles, hot-reload).
- PowerShell automation scripts for **build**, **install**, **update** (via GitHub Releases), **package**, and **ballchasing.com replay fetching**.
- Complete English documentation (`README.md`, `docs/INSTALL.md`, `docs/ARCHITECTURE.md`, `docs/DRILL_FORMAT.md`).
