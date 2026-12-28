# TitanTrainer

**TitanTrainer** is a pedagogical **BakkesMod plugin** for *Rocket League* (offline mode via `-noeac`, compatible with both **Epic Games** and **Steam**) designed to teach human players how to move faster on the pitch by studying and practicing movement sequences extracted from the **Titan** bot (and any other `.replay` file).

Instead of throwing you into full-speed chaos, TitanTrainer breaks each movement sequence down into slow, digestible steps, overlays a **3D wireframe ghost car** with trajectory markers directly in Free Play, compares your **controller or keyboard/mouse inputs** live against the target inputs, and **progressively speeds up** as you master each drill.

---

## Features

- **Offline-Safe (Epic & Steam):** Runs in Free Play / offline mode when Rocket League is launched with `-noeac` and BakkesMod.
- **3D Wireframe Ghost Car:** Renders the target car's hitbox wireframe, velocity arrow, ground trajectory line, and numbered key-step markers directly in 3D space via `CanvasWrapper`.
- **Dual Input Display (Controller & KBM):** Shows target vs. live inputs for both **Controller** (analog stick, Boost, Jump, Powerslide) and **Keyboard/Mouse** (`WASD`, `Mouse/LMB/RMB`, `Shift`), with automatic or manual mode switching.
- **Three Pedagogical Modes:**
  1. **Step-by-Step:** Automatically pauses at each key mechanical moment (e.g., boost alignment, jump/speedflip, flip cancel, wavedash landing) so you can inspect the required inputs.
  2. **Guided Slow-Mo:** Plays the drill continuously in slow motion (`sv_soccar_gamespeed` from `0.20x` to `1.00x`) with a configurable ghost lead offset.
  3. **Adaptive Progression:** Automatically raises playback speed by `+0.10x` after two consecutive runs at or above `80%` synchronization accuracy.
- **Multi-Situation Drill Library:** Easily switch between extracted movement drills (kickoffs, speedflips, recoveries, powerslide turns, high-speed approaches) with instant car & ball teleportation.
- **Rust Replay Extractor (`boxcars`):** Parse any Rocket League `.replay` file and export clean, interpolated 60 Hz drill JSON files annotated with pedagogical steps.
- **Easy Install & Update:** One-command PowerShell scripts to install, package for GitHub Releases, and check/apply updates in place.

---

## Quick Start

### 1. Launch Rocket League Offline (No Anti-Cheat)
> **Important:** Easy Anti-Cheat (EAC) blocks BakkesMod injection in online play. TitanTrainer is strictly for offline practice in Free Play.

- **Epic Games Launcher:** Library → `...` on Rocket League → **Manage** → enable **Launch Options** → enter `-noeac`.
- **Steam:** Library → Right-click Rocket League → **Properties** → **General** → **Launch Options** → enter `-noeac`.

Start **BakkesMod** first, then launch Rocket League and enter **Free Play**.

### 2. Install the Plugin
From a PowerShell terminal in this repository:

```powershell
.\scripts\install.ps1
```

Or download the latest release archive from GitHub Releases and extract it into `%APPDATA%\bakkesmod\bakkesmod\`, then add `plugin load titantrainer` to `%APPDATA%\bakkesmod\bakkesmod\cfg\plugins.cfg`.

See [docs/INSTALL.md](docs/INSTALL.md) for full details and troubleshooting.

### 3. Open In-Game
- Press **`F2`** → **Plugins** → **TitanTrainer** (or run `togglemenu titantrainer` in the `F6` BakkesMod console).
- Select a situation, choose your pedagogical mode and starting speed, and click **Start Drill**.

### Default Hotkeys (while a drill is active)
| Key / Console Command | Action |
|---|---|
| `tt_restart` | Restart current drill from the start position |
| `tt_next` | Cycle to the next drill |
| `tt_prev` | Cycle to the previous drill |
| `tt_pause` | Toggle pause / resume current step |
| `tt_slower` / `tt_faster` | Decrease / increase speed by `0.10x` |
| `tt_stop` | Stop the active drill and restore `1.0x` game speed |

---

## Extracting New Drills from `.replay` Files

Place one or more `.replay` files in `replays/` and run:

```powershell
.\tools\extractor\target\release\titan-extractor.exe `
  --input .\replays `
  --output .\drills `
  --player Titan
```

To download replays from a **ballchasing.com** group (requires a free personal API token from ballchasing.com → *Upload* tab):

```powershell
.\scripts\fetch_ballchasing.ps1 -GroupId "titan-test-duz263yqc0" -ApiKey "YOUR_TOKEN"
```

---

## Building from Source

Prerequisites on Windows:
- Visual Studio 2022 (Desktop development with C++)
- CMake 3.20+
- Rust (`cargo`) for the replay extractor
- BakkesMod SDK installed at `%APPDATA%\bakkesmod\bakkesmod\bakkesmodsdk`

```powershell
.\scripts\build.ps1
.\scripts\install.ps1
```

To create a distributable GitHub Release ZIP:

```powershell
.\scripts\package.ps1
```

To check and install the latest GitHub release:

```powershell
.\scripts\update.ps1
```

---

## Project Structure

```text
TitanTrainer/
├── .github/workflows/build.yml   # CI build for the Rust extractor
├── docs/
│   ├── ARCHITECTURE.md           # Technical overview & design decisions
│   ├── DRILL_FORMAT.md           # Drill JSON schema reference
│   └── INSTALL.md                # Epic & Steam install / update guide
├── drills/                       # Generated movement drill JSONs + index.json
├── plugin/                       # C++ BakkesMod plugin (TitanTrainer.dll)
├── replays/                      # Local .replay workspace (gitignored)
├── scripts/                      # Build, install, package, update, fetch scripts
├── tools/extractor/              # Rust CLI replay parser powered by boxcars
├── CHANGELOG.md
├── LICENSE
└── README.md
```

---

## Documentation

- [Installation & Update Guide (Epic & Steam)](docs/INSTALL.md)
- [Architecture Overview](docs/ARCHITECTURE.md)
- [Drill JSON Format Specification](docs/DRILL_FORMAT.md)

## License

Licensed under the [MIT License](LICENSE).
