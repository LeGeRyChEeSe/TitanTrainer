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
| `Input.cpp` | Menu navigation with a controller, and the keys and buttons the player can change. |
| `GhostLook.cpp` | Gives the demo car its glass look, through Unreal's reflection data. Leaves the car opaque if the layout is not the expected one. |
| `GameMenu.cpp` | The game's own menus: is the main menu in front, keep the controller away from it, read its stick and cursor. |
| `CarPhoto.cpp` | The lean icon: two copies of the screen, with and without the car, give its cut-out; it is then drawn with flat colours and thick lines, and saved in `data/TitanTrainer/car.bin`. |
| `Reflect.h` | Guarded reads of Unreal's reflection data, shared by the two files above. |
| `Lang.h`, `LangStrings.inc` | Interface texts, one line per text with its six languages. Latin-1 characters only (font limit). |
| `TitanTrainerGUI.cpp` | Render thread: draws the HUD, lesson list and menu with ImGui. Reaches the game only through queued actions, and shares data under `uiMutex_`. |
| `UiTheme.h` | Colours, fonts and drawing helpers. |

- Driving logic runs in the `SetVehicleInput` hook: exactly one call per 120 Hz physics tick at any game speed.
- **Slow motion floor:** Unreal never simulates less than 0.5 ms per frame, so at 800 FPS a requested 0.20x really ran at 0.40x. While slowed down, the plugin holds each frame just long enough for the speed to be true.
- **One ImGui window for HUD and menu:** BakkesMod only draws plugins whose window is open, so `SyncWindow()` keeps it open while a lesson runs. `IsActiveOverlay()` returns true only for the menu and the lesson list, because true shows the mouse cursor.
- **Input while the menu is open:** `ShouldBlockInput()` keeps keyboard and mouse from the game, but not the controller, and changing the `HandleKeyPress` parameters has no effect. So car inputs are zeroed in `SetVehicleInput`, and the ball and the car are put back in place every tick.
- **Main menu:** the game's menus only listen to the local player they belong to, so while our menu is open their `LocalPlayerOwnerIndex` is set to a second player who does not exist. This starts and ends only when no controller button is held: a menu that misses a release believes the button is still down (R3 then opens the music playlists).
- **Main menu button:** shown when `RootMenuMovie` is the top menu, no other scene is on it (dialogs) and `PlayerInput.DisabledActions` is empty (the news page opens over the list without being a menu, but disables actions). The Windows cursor is held in the middle of the screen there; the real one is inside the Flash player, at `pMovie+0x40 -> +0x1228`, in twentieths of a pixel. If an update moves it, only the mouse click stops working.
- **Smooth playback:** recorded cars are moved on physics ticks only, with the velocity that leads to the next position, so the game interpolates them like a car really driving. The demo keeps the world at normal speed and plays the recording slowly: slowing the world to 0.15x left 18 ticks per second.
- **Demo car:** spawned with `SpawnCar`, then given the player's PRI just long enough to copy their loadout. `SpawnCar` also adds a bot player: it is removed at once, or every reset would give it a car of its own. Only `SetBlockRigidBody2(0)` makes the car pass through others; `SetbCollideActors(0)` breaks `SetLocation`.
- **When the card turns green:** a dodge is available with a wheel on the grass and, for a sideways dash after a diagonal one, the car has rocked back at least 6 degrees. Measured in game: pressing earlier rolls the car over.

## Extractor (`tools/extractor`)

Decodes replays with `boxcars`, finds low dodges less than a moment apart, and exports chains. Network timestamps are irregular, so `retime` rebuilds them from distance and speed. Replays hold about 30 updates per second and neither wheel contacts nor the air stick, so Titan sequences are for watching, not for scoring.

## Lab (`tools/lab`, not shipped)

`TTLab.dll` plays input scripts through the real game in Free Play. `record_lessons.py` records the lessons and refuses any that rolls over, slides more than 25 degrees or misses a dash. `coach_test.cpp` replays the logs through `DashCoach`.

`photo_test.cpp` runs the lean icon's drawing on saved pictures, outside the game. The lines on the ground shimmer from one picture to the next: test each car against several pictures of the empty ground, not just its own.
