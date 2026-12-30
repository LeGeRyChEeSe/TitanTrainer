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

Your progress is kept in `%APPDATA%\bakkesmod\bakkesmod\data\TitanTrainer`. Lesson files put in its `drills` folder are added to the list (see [DRILL_FORMAT.md](DRILL_FORMAT.md)).

---

## Updating TitanTrainer

Run the built-in update script from the repository folder:

```powershell
.\scripts\update.ps1
```

It downloads the latest GitHub Release of `LeGeRyChEeSe/TitanTrainer` and updates both `TitanTrainer.dll` and the bundled drills.

If you downloaded a new release ZIP manually, simply overwrite the files in `%APPDATA%\bakkesmod\bakkesmod\` and run `plugin reload titantrainer` in the `F6` console.

---

## Troubleshooting

- **Plugin does not appear in `F2 → Plugins`:** Confirm BakkesMod is injected (check the BakkesMod status window) and run `plugin load titantrainer` in the `F6` console.
- **No drills listed:** Make sure `.json` drill files exist in `%APPDATA%\bakkesmod\bakkesmod\data\TitanTrainer\drills\`, then click **Reload lessons** in the TitanTrainer menu.
- **"TitanTrainer.dll is in use" while installing:** run `plugin unload titantrainer` in the `F6` console, install, then `plugin load titantrainer`.
- **Game speed stays slow after stopping:** Run `sv_soccar_gamespeed 1` in the `F6` console (or press the Stop button in the menu, which resets it automatically).
