# Changelog

All notable changes to **TitanTrainer** will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [1.3.1] - 2026-12-31

### Fixed
- The right lean now follows the height of the jump, in the gauge, the car icon and the messages. The range shown (25 to 28 degrees) only worked for a tap of about 30 ms: after a normal press the car landed too flat, and the next press became a jump instead of a dash. It goes up to about 34 to 37 degrees for a long press. Reported by several players. The turn lesson keeps its range.
- The game crashed when it was closed after the plugin's menu had been opened.
- A recording file whose name holds letters of another alphabet no longer keeps the plugin from working.
- A dash pressed just before a wheel touches the grass was always called "too early", even when it worked and the chain went on. The coach now looks at the result: with a wheel down at once and the car still upright, the dash counts. Reported by mantissa.

## [1.3.0] - 2026-12-31

### Added
- Record what you do in Free Play, watch it again in the game, and cut clips of up to 30 seconds from it. A recording holds the car, the ball, the camera and your inputs, never a picture of the screen.
- Clips of 30 seconds or less show a moving preview on their line. The game films it behind the menu, several times faster than real time, the first time the list is open. It stays on your PC and is never sent.
- Send a clip to the plugin's developer, who may use its data to create lessons. The plugin first says what is sent and asks for your agreement. The nickname is optional, and nothing leaves your PC for a player who shares nothing.
- My shared clips: the preview of each clip, what became of it, and a button to delete it from the server. When a clip was used in a lesson, the page names the lesson and opens it in one click. Your public nickname is there too: give one, change it or erase it. A new one is checked before it is shown, and the old one stays until then. A nickname belongs to one player only. 3 changes a day; erasing it is always possible. A clip accepted for a lesson can no longer be deleted.
- Up to 5 clips can be shared per day. Past that, the form says so, and the clip leaves by itself the next day, or as soon as you delete one of the day.
- Make an MP4 video of a recording or a clip, up to the size of your screen, with the sound of the game. More detailed graphics can be used during the video, and your own settings come back right after.
- Contributors: the players whose clips help to make lessons, with the number of lessons, accepted clips and clips sent. The list opens from any page of the menu, with `L2` / `LT` or `T`. The more they helped, the livelier their nickname. A lesson made from shared clips names those who helped.
- A badge in the menu for a player whose clip became a lesson. Only that player sees it.
- One button can both open the menu (short press) and record (held). The key, and whether to press or hold it, can be changed on the Keys page. In Free Play, the key that records only records: what Rocket League or BakkesMod does with it is left out, and your settings are not changed.
- A short message at the top of the screen says that the recording has started, and which key stops it. Then only a small blinking red dot shows, in the top right corner. It can be moved, resized or hidden on the Display page.
- The player can be moved, resized and hidden with the mouse, the keyboard or the controller. Against the left or right edge of the screen, it stands upright.
- On-screen keyboard for the controller, with pages for symbols and accented letters.
- What's next is now read from the TitanTrainer site, so it stays up to date between two versions. The What's new button glows softly when it has changed.
- What's new shows the date of each version, and also lists the fixes of 1.2.1.

### Changed
- The guided demo is stricter on the stick. Pushed forward before a wheel touches, it has to come back to the centre before you go on, and a dash is refused if the stick is too far off its direction.
- The instructions ask for one short push of the stick, and to let go of it between two dashes.
- After a miss, the lesson now tells when the stick was the reason: pushed forward too soon, or how many degrees off it was.
- The key conflict warnings are now turned off with `Share` / `View` instead of `L2` / `LT`, which opens the contributors.

### Fixed
- In Free Play, a controller button pressed in the menu no longer also does what it does in the game or in BakkesMod. `Triangle` / `Y`, for example, also switched the ball camera.
- Moving only the right stick now switches the keys on screen to the controller.
- The white frame around the selected item no longer goes past the edge of a list.
- Going down a long list with the controller or the keyboard reaches its end before the footer.

## [1.2.1] - 2026-12-31

### Fixed
- The game could freeze in the lesson list, with the mouse resting on one lesson while another one was selected with the keyboard or the controller: their two videos kept restarting each other.
- Raising the practice speed right after the last dash counted the lesson as done at that speed. The slowest speed of the attempt is now what counts.
- The shortcut that opens the menu now works in Free Play and the main menu only: in custom training or a match it opened the menu while the car kept driving. `F2` > Plugins > TitanTrainer still opens it there, and the car no longer moves meanwhile. The menu closes when an online match starts.
- A lesson started on Hoops or another special arena began in a wall. A standard arena is now loaded first.
- The `tt_continue` command could leave the game in slow motion after a lesson was stopped.
- Escape while choosing a key left the Keys page.
- After closing the menu with powerslide or boost held, jumping did nothing until everything was released.
- Unloading or updating the plugin while its menu is open could crash the game.
- Lesson files of your own: one without steps crashed the game, and a name in another alphabet could keep the plugin from loading.
- A crash or a full disk while your progress is being saved no longer loses it.
- Dragging the menu past the edge of the screen, it no longer sticks there when you drag it back.

## [1.2.0] - 2026-12-30

### Added
- Lesson 7, "Titan's turn": five dashes that turn the car about 55 degrees by the last one, up to supersonic speed with no boost, on both sides. It adds a steering step in the air, and its own coaching: when the car is level enough for the sideways dash, and whether the car really turned.
- The lessons know the keys and buttons you drive with: they are read from the game and shown next to each move, on keyboard and controller.
- Lean gauge: the exact angle of the car, the angle it will have on landing, and the right range in green. After a miss, it says how far you were leaning.
- New menu: lessons are grouped in packs, each with a moving picture, and "Watch Titan" has its own tab.
- Keys page in the menu: change every key and button without leaving the plugin. Keys that also drive your car are shown in yellow there, in the menu and during the lesson, with a button that picks a free one.
- Display page in the menu: move, resize or hide everything a lesson shows, directly on the screen with the mouse, the keyboard or the controller; change the size and place of the menu, the colours (six themes, one for colour-blind players), the opacity and the font. Each action has its own button, shown next to it: `Square` / `X` hides, `Triangle` / `Y` puts back, `L2` / `R2` (`LT` / `RT`) resize. They can be changed on the keys page.
- Keys and buttons are drawn as they look on your keyboard, PlayStation or Xbox controller.
- The key that opens the menu can also be used inside it, for example the right arrow: there it moves instead of closing the menu.
- One button shows the language with its flag and opens the list. Display, keys and language each have a shortcut from anywhere in the menu: `Square`, `Triangle` and `R2` (`X`, `Y` and `RT`), or `D`, `K` and `L`; they can be changed.
- `L1` / `R1` (`LB` / `RB`, Page Up / Page Down) switch tabs in the menu, and go to the previous or next lesson on the page of a lesson; both can be changed.
- The menu offers every practice speed, from 0.15x in steps of 0.05.
- `R3` / `RS` opens the menu by default, unless you already chose a button or it is taken.
- The button that opens the menu is shown at the bottom of the screen in Free Play, and next to the controls during a lesson.
- Titan clips have their own playback speed, changed in the menu or with the slower / faster keys while they play.
- Air roll has its own indicator. Both ways of leaning work: an air roll left / right key, or free air roll with the stick.
- Powerslide is now checked in every lesson. It is not required: a chain done without it still counts, but its dashes turn yellow instead of green and the result says after which dash it was missing.
- Key conflict warnings can be turned off on the Keys page, with `L2` / `LT` or `C`. They are on by default, and the Keys page always shows what clashes.
- After an update, a small window shows what is new, once, when you open the menu. A second tab lists ideas for later. The What's new button at the bottom of the menu, `L3` / `LS` or `N`, opens it again. The version is shown next to it.

### Changed
- After a miss or a chain with something missing, the message stays until you press a key or a button, and lists everything that went wrong at once. "After a miss", on the page of a lesson, can also show it for two seconds only, or restart at the very first mistake without any message.
- The moving pictures of the lessons are mirrored when you choose to lean left.
- The demo car drives on the left when you practise the other side, so it is no longer in your way.

### Fixed
- Choosing a controller button no longer slows the game down, and no longer misses a short press.
- Pressing Options / Menu while choosing a button no longer freezes the pause menu.
- The D-pad no longer moves the ball behind the menu or during a lesson, and the ball camera no longer changes behind the menu.
- Sideways and diagonal dashes were refused ("Wrong way: neutral") and the stick on screen only moved up and down while powerslide was held, when powerslide and free air roll share a button. That blocked every lesson from the second one.
- The lessons asked for a 30 degree lean, reached before releasing. The car keeps rolling after the key is released, so that was too much: the right lean is 25 to 28 degrees on landing (20 to 30 in the first lesson), which takes a very short tap.
- The lessons said to lean with powerslide and the stick, which does nothing when powerslide and free air roll are on different buttons.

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
