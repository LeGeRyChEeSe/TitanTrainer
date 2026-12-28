# Installation & Update Guide

TitanTrainer works with **both Epic Games and Steam** versions of *Rocket League* in **offline mode** (with Easy Anti-Cheat disabled).

## Prerequisites

- Windows 10/11 (64-bit)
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

### Option A: From Source / Local Build
```powershell
.\scripts\install.ps1
```
This copies:
- `TitanTrainer.dll` → `%APPDATA%\bakkesmod\bakkesmod\plugins\TitanTrainer.dll`
- `drills\*.json` → `%APPDATA%\bakkesmod\bakkesmod\data\TitanTrainer\drills\`
- Registers `plugin load titantrainer` inside `%APPDATA%\bakkesmod\bakkesmod\cfg\plugins.cfg` (if not already present).

### Option B: From a GitHub Release ZIP
1. Download `TitanTrainer-vX.Y.Z-windows-x64.zip` from GitHub Releases.
2. Extract it into `%APPDATA%\bakkesmod\bakkesmod\`.
3. Open `%APPDATA%\bakkesmod\bakkesmod\cfg\plugins.cfg` and verify the line:
   ```text
   plugin load titantrainer
   ```
4. Reload in the BakkesMod `F6` console (or restart the game):
   ```text
   plugin load titantrainer
   ```

---

## Updating TitanTrainer

Run the built-in update script from the repository folder:

```powershell
.\scripts\update.ps1
```

It queries the latest GitHub Release for `LeGeRyChEeSe/TitanTrainer`, compares semantic versions against the installed plugin, downloads the release archive if a newer version is available, and updates both `TitanTrainer.dll` and the bundled drills.

If you downloaded a new release ZIP manually, simply overwrite the files in `%APPDATA%\bakkesmod\bakkesmod\` and run `plugin reload titantrainer` in the `F6` console.

---

## Troubleshooting

- **Plugin does not appear in `F2 → Plugins`:** Confirm BakkesMod is injected (check the BakkesMod status window) and run `plugin load titantrainer` in the `F6` console.
- **No drills listed:** Make sure `.json` drill files exist in `%APPDATA%\bakkesmod\bakkesmod\data\TitanTrainer\drills\`, then click **Reload Drills** in the TitanTrainer menu.
- **Game speed stays slow after stopping:** Run `sv_soccar_gamespeed 1` in the `F6` console (or press the Stop button in the menu, which resets it automatically).
