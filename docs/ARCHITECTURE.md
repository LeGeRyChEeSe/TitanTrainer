# Architecture Overview

```text
 .replay files -> tools/extractor (Rust) -> drills/titan_*.json --+
                                                                  +-> plugin/ (BakkesMod DLL)
 real game physics -> tools/lab (dev plugin + Python) -> drills/0*.json --+
```

## Plugin (`plugin/`)

| File | Role |
|---|---|
| `DashCoach.h` | Detects dashes and explains misses. Pure logic, no BakkesMod types, so it is tested on real physics logs. |
| `DrillData.h` | Loads and mirrors drills (schema v2). |
| `TitanTrainer.cpp` | Lesson flow: Demo, Ready, Attempt, Result. |
| `HudContent.cpp` | Game thread: `UpdateHud()` decides what the HUD says and fills `HudState`. |
| `Input.cpp` | Menu navigation with a controller, the keys and buttons the player can change, and the keys they drive with. |
| `GhostLook.cpp` | Gives the demo car its glass look, through Unreal's reflection data. Leaves the car opaque if the layout is not the expected one. |
| `GameMenu.cpp` | The game's own menus: is the main menu in front, keep the controller away from it, read its stick and cursor. |
| `CarPhoto.cpp` | The lean icon: two copies of the screen, with and without the car, give its cut-out; it is then drawn with flat colours and thick lines, and saved in `data/TitanTrainer/car.bin`. |
| `Reflect.h` | Guarded reads of Unreal's reflection data, shared by the files that need it. |
| `Preview.cpp` | The moving pictures of the menu: for each lesson, a 60 fps H.264 video and its first picture as a JPEG, in `drills/previews`, built into the plugin. Only the selected card plays; its video is decoded in the background by Media Foundation, found at run time. Without it (Windows N, Wine) the still picture stays. |
| `Recorder.cpp`, `Recording.h` | Records Free Play on every physics tick, with a journal on disk against crashes, and plays it back in the game. `Recording.h` is the file format, without BakkesMod types. |
| `Export.cpp`, `VideoExport.cpp` | MP4 of a recording: it is played in the game while the screen and the sound of the game are captured. |
| `Share.cpp`, `Sharing.cpp`, `Web.cpp` | Clip sharing: the list of sent clips and its rules (no BakkesMod types), what the game does with them, and the HTTPS requests. |
| `Roadmap.cpp` | "What's next", read from the site, with a copy built into the plugin. |
| `KeyIcons.h` | Keys and controller buttons drawn as icons, alone or inside a text. |
| `Lang.h`, `LangStrings.inc` | Interface texts, one line per text with its six languages. Latin-1 characters only (font limit). |
| `TitanTrainerGUI.cpp` | Render thread: draws the HUD, lesson list and menu with ImGui. Reaches the game only through queued actions, and shares data under `uiMutex_`. |
| `Look.h` | What the player can change in the display: place and size of each element, colours, opacity, font, and how they are saved. |
| `UiTheme.h` | Palette made from those colours (always kept readable), fonts and drawing helpers. |

- Driving logic runs in the `SetVehicleInput` hook: exactly one call per 120 Hz physics tick at any game speed.
- **Slow motion floor:** Unreal never simulates less than 0.5 ms per frame, so at 800 FPS a requested 0.20x really ran at 0.40x. While slowed down, the plugin holds each frame just long enough for the speed to be true.
- **One ImGui window for HUD and menu:** BakkesMod only draws plugins whose window is open, so `SyncWindow()` keeps it open while a lesson runs. `IsActiveOverlay()` returns true only for the menu and the lesson list, because true shows the mouse cursor.
- **Input while the menu is open:** `ShouldBlockInput()` keeps keyboard and mouse from the game, but not the controller, and changing the `HandleKeyPress` parameters has no effect. What works: when a button of ours is pressed, its name is emptied in the game's own lists of keys (`PlayerInput.GamepadBindings`, 0x2C bytes a line, the key at +8) from `HandleKeyPress` until the next frame, so the game finds nothing to do with it. The saved settings are another copy. The same goes for the key that records. BakkesMod runs its shortcuts before a plugin hears of the key: `ParkBinds()` removes them for as long as ours come first and gives them back, with a copy in `shortcuts.txt` in case the game stops in between. As a second barrier, car inputs are zeroed in `SetVehicleInput`, the text of the Free Play commands on the D-pad is emptied in `PlayerController_TA.FreeplayCommand`, and the ball and the car are put back in place every tick.
- **Main menu:** the game's menus only listen to the local player they belong to, so while our menu is open over one of them their `LocalPlayerOwnerIndex` is set to a second player who does not exist. This starts and ends only when no controller button is held: a menu that misses a release believes the button is still down (R3 then opens the music playlists). A game menu that opens while blocked stays deaf, so in Free Play nothing is blocked unless one is already open, and ours closes when the pause menu arrives.
- **Main menu button:** shown when `RootMenuMovie` is the top menu, no other scene is on it (dialogs) and `PlayerInput.DisabledActions` is empty (the news page opens over the list without being a menu, but disables actions). The Windows cursor is held in the middle of the screen there; the real one is inside the Flash player, at `pMovie+0x40 -> +0x1228`, in twentieths of a pixel. If an update moves it, only the mouse click stops working.
- **Smooth playback:** recorded cars are moved on physics ticks only, with the velocity that leads to the next position, so the game interpolates them like a car really driving. The demo keeps the world at normal speed and plays the recording slowly: slowing the world to 0.15x left 18 ticks per second.
- **Demo car:** spawned with `SpawnCar`, then given the player's PRI just long enough to copy their loadout. `SpawnCar` also adds a bot player: it is removed at once, or every reset would give it a car of its own. Only `SetBlockRigidBody2(0)` makes the car pass through others; `SetbCollideActors(0)` breaks `SetLocation`.
- **When the card turns green:** a dodge is available with a wheel on the grass and, for a sideways dash after a diagonal one, the car has rocked back at least 6 degrees. Measured in game: pressing earlier rolls the car over.

- **Turning with dashes:** the same chain as lesson 5, with the car already steering in the air and the stick held into the turn between dashes. Measured in game: the sideways dash passes with the car level (roll from +1 to -8 degrees towards the turn); sooner, it rolls over, often one dash later. Powerslide is held before a sideways dash and released before a diagonal one.

- **Lean on landing:** the first dash passes from about 15 to 33 degrees, but a chain needs 25 to 28 after the shortest hop (jump held 25 ms). A higher jump lands harder and needs more: `DashCoach::LeanShift` adds 6.2 degrees for every 100 uu/s of fall above 245 (about +2 for 50 ms, +5 for 85 ms, +9 for 115 ms). The turn lesson does not need it. The key is released near 4 degrees and the car rolls the rest by itself, so the gauge predicts the landing: `roll + rate / 5.2 * (1 - exp(-5.2 * time to land))`, within about 2 degrees.
- **Powerslide:** `DashCoach` counts how long it is held after each dash that asks for it. Missing it never fails the chain: the run is only `partial()`, shown in yellow.
- **After a miss** (`tt_miss`): the message waits for a key, goes away after two seconds, or never shows; the attempt is then cut at the first fault instead of when the car has settled.
- **What's new:** when `tt_news_seen` is not `TITAN_TRAINER_NEWS` (`version.h`), opening the menu shows the texts `News` and `Ideas` of `LangStrings.inc` once. A first installation is marked as seen without showing anything.
- **Driving keys:** `RefreshGameKeys` reads them from the game when a lesson starts and when the pause menu closes. Whether the car leans is read from the game's own `Roll` input, so any key setup works.

## Extractor (`tools/extractor`)

Decodes replays with `boxcars`, finds low dodges less than a moment apart, and exports chains. Network timestamps are irregular, so `retime` rebuilds them from distance and speed. Replays hold about 30 updates per second and neither wheel contacts nor the air stick, so Titan sequences are for watching, not for scoring.

## Lab (`tools/lab`, not shipped)

`TTLab.dll` plays input scripts through the real game in Free Play. `record_lessons.py` records the lessons and refuses any that rolls over, slides more than 25 degrees or misses a dash. `coach_test.cpp` replays the logs through `DashCoach`.

`photo_test.cpp` runs the lean icon's drawing on saved pictures, outside the game. The lines on the ground shimmer from one picture to the next: test each car against several pictures of the empty ground, not just its own.
