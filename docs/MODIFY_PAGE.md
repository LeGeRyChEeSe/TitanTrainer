# Text for the Modify (BakkesPlugins) page

- **Name:** TitanTrainer
- **Summary:** Learn the ground dash chains the Titan bot uses to go supersonic without boost, with step-by-step lessons in Free Play.
- **Website:** https://legerycheese.github.io/TitanTrainer/
- **Source code:** https://github.com/LeGeRyChEeSe/TitanTrainer
- **Files:** `TitanTrainer-v1.2.1-windows-x64.zip` (plugin), `TitanTrainer-v1.2.1-source.zip` (source)

## Description

Titan, the bot that beats pros, never stops dashing on the ground. TitanTrainer teaches you how, one dash at a time.

**[See it in video](https://legerycheese.github.io/TitanTrainer/)**

### What you get

- **7 lessons, from 1 to 7 dashes, the last one turning like Titan**, recorded in the real game physics.
- **Guided demo:** it waits at each step until you make the move yourself.
- **A coach:** the card turns green when the dash will work, and tells you why you missed.
- **Slow motion** that speeds up as you succeed.
- **A see-through demo car** that shows the run beside you.
- **4 real Titan sequences** taken from its replays, up to 31 dashes.
- **Your own keys and buttons on screen**, drawn as on your keyboard, PlayStation or Xbox controller. All of them can be changed in the menu.
- **Your own display:** move, resize, recolour or hide everything.
- Controller, keyboard or mouse, in 6 languages.

### How to start

In the main menu, click **TITAN TRAINER** or press **L1 / LB**. In Free Play, press **R3 / RS**. Anywhere else: `F2` > Plugins > TitanTrainer.

### Offline only

TitanTrainer works in Free Play only and gives no advantage online.

### Notes for reviewers

- **Offline:** driving inputs are only read or changed in Free Play.
- **Memory:** four small features use Unreal's reflection data because the SDK does not cover them. `GhostLook.cpp` replaces the material of the demo car the plugin spawned. `GameMenu.cpp` keeps the controller away from the main menu while the plugin's own menu is open. `CarPhoto.cpp` copies a part of the picture on screen to draw the player's car as an icon. `TitanTrainer.cpp` empties the Free Play command the game is about to run from the D-pad while the menu or a lesson uses it. Reads are guarded, and nothing is written if the layout is not the expected one.
- **No network:** the plugin sends and downloads nothing.
- **Files:** it writes its progress and the icon in `data/TitanTrainer`. If the player picks a Windows font, it copies that font file to `data/fonts/TitanTrainer`, because BakkesMod only reads fonts from there.
- **Pictures of the menu:** short videos built into the DLL, decoded with Windows Media Foundation.
