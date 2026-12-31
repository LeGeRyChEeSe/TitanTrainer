# Installation & Update Guide

TitanTrainer works with **both Epic Games and Steam** versions of *Rocket League* in **offline mode** (with Easy Anti-Cheat disabled).

## Prerequisites

- Windows 10/11 (64-bit). On console, the plugin cannot be installed: [watch the lessons on video](https://legerycheese.github.io/TitanTrainer/#console) instead.
- [BakkesMod](https://bakkesmod.com/) installed
- Rocket League launched offline with `-noeac`

---

## Launching Rocket League Without Anti-Cheat (`-noeac`)

BakkesMod cannot inject while Easy Anti-Cheat (EAC) is active. Online playlists (Casual, Ranked, Tournaments) require EAC, so remove `-noeac` when you want to play online again.

### Epic Games Launcher
1. Open **Library** and click the `...` menu on **Rocket League**.
2. Click **Manage**.
3. Enable **Launch Options** and add: `-noeac`
4. Open **BakkesMod**, then launch Rocket League.

### Steam
1. Open **Library**, right-click **Rocket League**, and click **Properties**.
2. Under **General → Launch Options**, enter: `-noeac`
3. Open **BakkesMod**, then launch Rocket League.

---

## Installing TitanTrainer

### One click
With the game open, click **Install** on [TitanTrainer's Modify page](https://modifyapp.com/rocket-league/plugins/wzwgk52p-titantrainer). BakkesMod downloads the plugin and turns it on, for the next launches too.

### From a release
1. Download `TitanTrainer-vX.Y.Z-windows-x64.zip` from [GitHub Releases](https://github.com/LeGeRyChEeSe/TitanTrainer/releases/latest).
2. Extract it into `%APPDATA%\bakkesmod\bakkesmod\`. The lessons are inside the DLL, there is nothing else to copy.
3. In game, press `F6` and type `plugin load titantrainer`.
4. To load it at every start, tick it in `F2` > **Plugins** > **Plugin Manager**.

### From source
```powershell
.\scripts\build.ps1 -SkipExtractor -SkipExtract
.\scripts\install.ps1
```
`install.ps1` copies the DLL and adds `plugin load titantrainer` to `cfg\plugins.cfg`.

Your progress and your recordings are kept in `%APPDATA%\bakkesmod\bakkesmod\data\TitanTrainer`, and the videos you make in the `TitanTrainer` folder of your Windows videos. Lesson files put in its `drills` folder are added to the list (see [DRILL_FORMAT.md](DRILL_FORMAT.md)).

---

## Updating TitanTrainer

If you installed it with the **Install** button of Modify, BakkesMod looks for a new version when the game starts and installs it by itself. Your settings, progress and recordings are kept, and the menu shows once what is new.

If you copied the files by hand, BakkesMod does not update them. Run the built-in update script from the repository folder:

```powershell
.\scripts\update.ps1
```

It downloads the latest GitHub Release of `LeGeRyChEeSe/TitanTrainer` and replaces `TitanTrainer.dll`. The lessons are inside it.

If you downloaded a new release ZIP manually, simply overwrite the files in `%APPDATA%\bakkesmod\bakkesmod\` and run `plugin reload titantrainer` in the `F6` console.

---

## Troubleshooting

- **Plugin does not appear in `F2 → Plugins`:** Confirm BakkesMod is injected (check the BakkesMod status window) and run `plugin load titantrainer` in the `F6` console.
- **A lesson file of yours is not listed:** put it in `%APPDATA%\bakkesmod\bakkesmod\data\TitanTrainer\drills\` and run `tt_reload` in the `F6` console, which also says why a file was skipped.
- **The car does not move but the menu works:** the game sees your controller as player 2. Restart the game with only that controller connected.
- **The menu button does nothing:** choose another one on the **Keys** page of the menu, or in `F2` > **Plugins** > **TitanTrainer**.
- **"TitanTrainer.dll is in use" while installing:** run `plugin unload titantrainer` in the `F6` console, install, then `plugin load titantrainer`.
- **Game speed stays slow after stopping:** Run `sv_soccar_gamespeed 1` in the `F6` console (or press the Stop button in the menu, which resets it automatically).
