# Architecture Overview

TitanTrainer is split into two cleanly decoupled components: an **offline Rust replay extractor** and a **runtime C++ BakkesMod plugin**.

```text
  .replay files (Titan / any bot or pro)
                   │
                   ▼
  ┌─────────────────────────────────┐
  │  tools/extractor (Rust)         │
  │  • boxcars replay decoder       │
  │  • actor tracking for target    │
  │  • 60 Hz interpolation          │
  │  • movement segmentation        │
  │  • pedagogical step annotation  │
  └────────────────┬────────────────┘
                   │ JSON (drills/*.json + index.json)
                   ▼
  ┌─────────────────────────────────┐
  │  plugin/ (C++ BakkesMod DLL)    │
  │  • Epic & Steam offline (-noeac)│
  │  • DrillData loader (no deps)   │
  │  • Free Play teleport & timing  │
  │  • 3D Wireframe Ghost renderer  │
  │  • Dual Controller/KBM HUD      │
  │  • ImGui menu & progression     │
  └─────────────────────────────────┘
```

## Why a Two-Stage Design?

1. **Performance & Safety:** Heavy `.replay` network stream decoding happens once offline in Rust, keeping the injected C++ BakkesMod DLL tiny, fast, and dependency-free.
2. **Extensible Drill Library:** Any player or coach can author custom drills or extract them from new `.replay` files without recompiling the plugin.
3. **Platform Independence (Epic & Steam):** The plugin exclusively uses official BakkesMod SDK wrappers (`ServerWrapper`, `CarWrapper`, `BallWrapper`, `CanvasWrapper`, `ControllerInput`), avoiding hardcoded memory offsets or launcher-specific paths.

## Runtime Coordinate & Timing Model

- Replay data is typically recorded at `30 Hz`. The extractor resamples and linearly interpolates positions, velocities, and rotations (handling yaw/pitch/roll angle wrapping) to `60 Hz`.
- At runtime, `TitanTrainer` drives `sv_soccar_gamespeed` and advances `drillTime_` by the game's delta time scaled by the current playback speed so the ghost stays locked to Free Play physics.
- A configurable **ghost lead offset** (default `0.15s`) lets the ghost appear slightly ahead of the player so you can anticipate turns, jumps, and wavedashes.

## Limitations of `.replay` Data

- Network streams record `30 Hz` snapshots rather than raw `120 Hz` physics ticks; instantaneous sub-frame micro-adjustments may be smoothed.
- Some bot behaviors (such as 10/s chain-dashes) exceed human physical limits. The extractor labels drill difficulty and surfaces transferable mechanics (kickoffs, speedflips, recoveries, powerslide turns, boost lines).
