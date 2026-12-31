# TitanTrainer

**TitanTrainer** is a **BakkesMod plugin** for *Rocket League* Free Play (offline, `-noeac`, Epic Games and Steam) that teaches the ground dash chains the **Titan** bot uses to reach and hold supersonic speed without boost.

[Presentation page with videos](https://legerycheese.github.io/TitanTrainer/)

![TitanTrainer](docs/media/banner.jpg)

## On console?

BakkesMod only runs on PC, so the plugin cannot be installed on console. But the dashes work on PlayStation, Xbox and Switch too, and the first six lessons are also a video: in slow motion, then at real speed, with the common mistakes and what the coach says about them. [Watch it on YouTube](https://youtu.be/UM0FH0vPD54), or [on the site](https://legerycheese.github.io/TitanTrainer/#console) with a button for each lesson. The runs in the video use scripted inputs.

Jump to a lesson: [1. The lean dash](https://youtu.be/UM0FH0vPD54?t=18) · [2. The second dash is free](https://youtu.be/UM0FH0vPD54?t=85) · [3. Side, then diagonal](https://youtu.be/UM0FH0vPD54?t=132) · [4. Keep it rocking](https://youtu.be/UM0FH0vPD54?t=181) · [5. Titan's chain: supersonic with no boost](https://youtu.be/UM0FH0vPD54?t=233) · [6. Seven dashes: never stop](https://youtu.be/UM0FH0vPD54?t=291)

## The mechanic

1. A dodge fired while only 1-2 wheels touch the grass turns the flip into speed.
2. When a 3rd wheel touches, the game gives you your jump and dodge back.
3. If the car then rocks back onto 1-2 wheels, the next jump press is a **dodge, not a jump**. Press again, and again: that is Titan's chain.

Rule of thumb: **dash away from the wheels that touch**. After a diagonal dash, wait for the car to rock back before the sideways one, or it rolls over.

## Features

- **7 lessons, from 1 to 7 dashes, the last one turning like Titan**, recorded in the real game physics and checked: the car lands upright and keeps going where it points.
- **4 real Titan sequences** taken from replays (6 to 31 dashes), to watch from 0.15x to real speed.
- **Demo, then practice.** The demo waits at each step until you make the right move yourself. In practice you drive, guided from the jump and the lean to the last dash, while a glass copy of your car shows the same run beside you. You can drive through it.
- **A coach that reads your car, 120 times per second:** the instruction card turns green when the dash will work, and each miss is explained (too early, too flat, too late, double jump, wrong way, weak dash, rolled over).
- **After a miss, your choice:** restart at once, show the message for 2 seconds, or keep it until you press a key.
- **True slow motion** down to 0.15x, which speeds up after 3 clean chains in a row and slows down after 5 misses.
- **Your own keys on screen:** each move shows the key or button you drive with, drawn as on your keyboard, PlayStation or Xbox controller.
- **Powerslide is checked too:** a chain done without it still counts, in yellow, and the coach says where it was missing.
- **A menu with moving pictures** of every lesson, and a tab to watch Titan.
- **Your own display**: move, resize or hide each element, and choose the colours, the opacity and the font.
- **Six languages**, switched live from the menu: English, French, Spanish, German, Italian, Portuguese.
- **Mirror mode** to learn both sides.
- **A recorder:** record what you do in Free Play, watch it again in the game, cut clips of up to 30 seconds, or make an MP4 video.
- **Clip sharing, if you want to:** send a clip to the plugin's developer, who may use its data to create a lesson. Nothing is sent unless you share, and you can [delete it](https://legerycheese.github.io/TitanTrainer/privacy.html).
- **What's new** is shown once after an update, with ideas for later.
- **Your progress is kept:** each lesson shows the fastest speed you cleared it at, and a tick at full speed.

---

## Quick Start

### 1. Launch Rocket League Offline (No Anti-Cheat)
> **Important:** Easy Anti-Cheat (EAC) blocks BakkesMod injection in online play. TitanTrainer is strictly for offline practice in Free Play.

- **Epic Games Launcher:** Library → `...` on Rocket League → **Manage** → enable **Launch Options** → enter `-noeac`.
- **Steam:** Library → Right-click Rocket League → **Properties** → **General** → **Launch Options** → enter `-noeac`.

Start **BakkesMod** first, then launch Rocket League and enter **Free Play**.

### 2. Install the Plugin
With the game open, click **Install** on [TitanTrainer's Modify page](https://modifyapp.com/rocket-league/plugins/wzwgk52p-titantrainer): BakkesMod downloads the plugin and turns it on, for the next launches too.

By hand: download `TitanTrainer-vX.Y.Z-windows-x64.zip` from [Releases](https://github.com/LeGeRyChEeSe/TitanTrainer/releases/latest) and extract it into `%APPDATA%\bakkesmod\bakkesmod\`. In game, press `F6` and type `plugin load titantrainer`. To load it at every start, tick it in `F2` > **Plugins** > **Plugin Manager**.

See [docs/INSTALL.md](docs/INSTALL.md) for full details and troubleshooting.

### 3. Play
In the main menu, click **TITAN TRAINER** under the list, or press `L1` / `LB`: Free Play opens with the lessons. In Free Play, press `R3` / `RS`. Anywhere else, press `F2` > **Plugins** > **TitanTrainer** > **Open TitanTrainer**. Then pick a lesson and click **Practice** or **Guided demo**. The **Keys** page of the menu changes **every key and controller button** of the plugin, including the one that opens the menu; `F2` does too. The tables below show the defaults.

In the menu and the lesson list:

| | Controller | Keyboard / mouse |
|---|---|---|
| Move | Left stick or D-pad | Arrow keys or mouse |
| Select | Cross / A | Enter, Space or click |
| Close | Circle / B | Escape or the cross |
| Change tab, or previous / next lesson | L1 / R1 (LB / RB) | Page Up / Page Down |
| Display, keys, language | Square, Triangle, R2 (X, Y, RT) | D, K, L |
| What's new | L3 / LS | N |
| Contributors | L2 / LT | T |
| Show or hide the key warnings | Share / View | C |

To record in Free Play, press `F9`, or hold `L3` / `LS`: the same again stops it. If the game or BakkesMod already uses one of them, the plugin takes a free one, or the button that opens its menu, held. The **Share a mechanic** tab and the **Keys** page show yours, and let you choose between a press and a hold.

During a lesson:

| D-Pad / arrow keys | In a demo | In practice |
|---|---|---|
| Up | Lesson list | Lesson list |
| Down | Go to practice | Back to the demo |
| Left | Restart | Slower |
| Right | Skip the step | Faster |

If you drive with the arrow keys, give these actions other keys on the **Keys** page. Every other button stays free for driving. In a demo, make the move shown on the yellow card to go on. In practice, hold accelerate to start.

Console commands: `tt_start [n]`, `tt_stop`, `tt_restart`, `tt_next`, `tt_prev`, `tt_demo`, `tt_practice`, `tt_continue`, `tt_slower`, `tt_faster`, `tt_mirror`, `tt_menu`, `tt_record`, `tt_export` (video of the latest recording), `tt_reload`. Settings: `tt_speed`, `tt_replay_speed`, `tt_autospeed`, `tt_ghost`, `tt_miss`, `tt_conflicts`, `tt_inputs`, `tt_language`, `tt_buttons`, `tt_menubutton`, `tt_video_size`, `tt_video_best`, `tt_video_sound`. Display: `tt_ui_*` (`card`, `coach`, `lean`, `controls`, `keys`, `menubutton`, `hint`, `menu`: `"x y size shown"`), `tt_ui_opacity`, `tt_ui_font`, and `tt_color_*` (`accent`, `background`, `success`, `warning`, `mistake`: `"#RRGGBB"`). Keys: `tt_key_*` (keyboard and mouse) and `tt_pad_*` (controller), with `lessons`, `switch`, `left`, `right`, `menu_up`, `menu_down`, `menu_left`, `menu_right`, `menu_select`, `menu_close`, `menu_prev_tab`, `menu_next_tab`, `menu_display`, `menu_keys`, `menu_language`, `menu_news`, `menu_people`, `menu_warnings`, `display_hide`, `display_reset`, `display_smaller`, `display_bigger`, `clip_show`, `clip_place`, `clip_fine`, `clip_fast`, `record` or `home`, for example `tt_key_lessons PageUp`; `none` removes the key.

---

## Extracting Titan Sequences from `.replay` Files

The extractor finds the dash chains of a player and exports the best ones as `drills/titan_*.json`.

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
- Rust (`cargo`) for the replay extractor
- BakkesMod (it comes with the SDK)

```powershell
.\scripts\build.ps1 -SkipExtractor -SkipExtract
.\scripts\install.ps1
```

Or open `TitanTrainer.sln` in Visual Studio. The project follows the BakkesMod plugin template: a build also installs the plugin and reloads it in the running game.

To make the release archives (the plugin, and the source code for BakkesPlugins):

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
│   ├── INSTALL.md                # Epic & Steam install / update guide
│   ├── index.html                # Presentation page (GitHub Pages)
│   ├── privacy.html              # What clip sharing sends, and for how long it is kept
│   └── roadmap.json, share.json  # Read by the plugin: What's next, and whether sharing is open
├── drills/                       # Lessons (01-07) and Titan sequences (titan_*), built into the DLL
├── plugin/                       # C++ BakkesMod plugin (TitanTrainer.dll)
├── replays/                      # Local .replay workspace (gitignored)
├── scripts/                      # Build, install, package, update, fetch scripts
├── tools/extractor/              # Rust CLI replay parser powered by boxcars
├── tools/lab/                    # Dev only: records lessons and tests the coach in game
├── tools/recordings/             # Dev only: reads recordings, analyses shared clips, makes a lesson from one
├── tools/server/                 # The small server that receives the shared clips
├── TitanTrainer.sln             # Visual Studio solution of the plugin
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

Licensed under the [MIT License](LICENSE). Includes [Dear ImGui](https://github.com/ocornut/imgui) (MIT). Not affiliated with Psyonix, Epic Games or the authors of Titan.
