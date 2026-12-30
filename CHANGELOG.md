# Changelog

All notable changes to **TitanTrainer** will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.1.0] - 2026-12-30

### Added
- Every key and controller button of the plugin can be changed or removed, in F2 > Plugins > TitanTrainer: the lesson controls, the menu navigation and the main menu button. The help on screen shows your own keys. Also as `tt_key_*` and `tt_pad_*` in the console.
- Keys that Rocket League also drives, resets or pauses with are shown in yellow with a (!), since a lesson action on them would do both.
- More keys to choose from: arrow keys, Enter, Backspace and punctuation.

### Fixed
- Leaving practice right as the demo car appeared could leave that car on the field.
- Updating or reloading the plugin while the game is running no longer puts its settings back to the defaults.

## [1.0.0] - 2026-12-28

First public release.

### Changed
- The lessons are built into the plugin: installing it means copying one file.
- The plugin is built with a Visual Studio project that follows the BakkesMod plugin template, instead of CMake.

### Fixed
- Some texts were blurry: each text size now has its own font.
- On a new installation, progress was not saved because the data folder did not exist.

## [0.6.2] - 2026-12-28

### Changed
- The lean panel and icon show your own car, drawn anime style: flat colours and thick outlines. The picture is taken once per Free Play session, when the first lesson waits on the start line (the car blinks for a moment).
- The cut-out works with white cars on light ground and grey cars that look like their own shadow, and greys stay grey under a yellow sun.

### Fixed
- The TitanTrainer button could be missing from the main menu, depending on the order in which the game had loaded its names. Name lookups no longer depend on it.

## [0.6.1] - 2026-12-28

### Changed
- The lean panel and the lean icon show a cartoon car instead of an outline.

## [0.6.0] - 2026-12-28

### Added
- A TitanTrainer button in the main menu, below the game's own list: click it or press L1 / LB to go straight to Free Play with the lesson list open. It can be hidden in F2 > Plugins > TitanTrainer (`tt_menubutton 0`).
- Starting a lesson from the main menu opens Free Play, then that lesson.

### Fixed
- In the main menu, the controller no longer moves the game's menu while the TitanTrainer menu is open, and the left stick now works in it there too.

## [0.5.1] - 2026-12-28

### Changed
- Only the controls of what you are using are shown: PlayStation buttons, Xbox buttons, or the keyboard. It follows you when you switch. `tt_buttons` forces `playstation` or `xbox`.

### Fixed
- The game's reset button now starts the current demo or attempt over at once, demo car included, with no second reset later.

## [0.5.0] - 2026-12-28

### Added
- Choose the key and the controller button that open the menu, in F2 > Plugins > TitanTrainer. Warns when the key is already used.
- Menu and lesson list work fully with a controller, the keyboard or the mouse: Cross / A selects, Circle / B closes, and a cross closes them with the mouse.

### Changed
- While the menu or the lesson list is open, your car and the ball are held still, even if BakkesMod shortcuts are bound to the D-pad.
- The demo car is made of glass and nothing can touch it.

### Fixed
- Reset during a lesson: a bot appeared and drove around. Reset puts you back at the start again.
- Pressing jump once more after a complete chain no longer counts as a miss.

## [0.4.0] - 2026-12-28

### Added
- Six interface languages, switched live from the menu: English, French, Spanish, German, Italian, Portuguese (`tt_language`).
- Guided demo: it waits until you make the right move, and says what you did wrong.
- Practice now walks you through the jump and the lean before the first dash.

### Changed
- The wireframe ghost is now a real car that looks like yours.
- A stick up to 35 degrees off the expected direction counts as correct.

### Fixed
- Choppy demo: the car was moved only about 19 times per second. Titan clips no longer stutter from uneven replay timing.

## [0.3.0] - 2026-12-28

### Added
- New interface: menu with lesson details and one-click Practice / Watch demo, and a redrawn HUD.
- The instruction card changes colour: green to dash, yellow to wait, red for a miss.
- Speed bar with the supersonic mark, and demo inputs overlaid on yours.
- Progress saved per lesson, and an Open Free Play button.

### Changed
- Misses stay on screen longer than successes.

## [0.2.0] - 2026-12-28

### Added
- Six dash chain lessons recorded in real game physics, and four real Titan sequences.
- Dash coach: live `DASH NOW` cue and a reason for every miss. Mirror mode, in-game lesson list, `tt_menu`.
- `tools/lab`: records lessons and tests the coach inside the game.

### Changed
- Practice no longer takes over A/B/X: only the D-Pad / arrow keys control the plugin.
- Drill format version 2. Version 1 drills are skipped.

### Fixed
- Extractor: pitch and roll were inverted, and repeated network frames were treated as real poses.
- The ghost was hidden during practice, and the score rose without driving.
- Slow motion below about 0.40x was not applied at high frame rates.

### Removed
- Step-by-Step / Guided / Adaptive modes, `tt_pause` and `drills/index.json`.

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
