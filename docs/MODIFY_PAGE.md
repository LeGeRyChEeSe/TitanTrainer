# Text for the Modify (BakkesPlugins) page

- **Name:** TitanTrainer
- **Summary:** Learn the ground dash chains the Titan bot uses to go supersonic without boost, with step-by-step lessons in Free Play.
- **Website:** https://legerycheese.github.io/TitanTrainer/
- **Source code:** https://github.com/LeGeRyChEeSe/TitanTrainer
- **Files:** `TitanTrainer-v1.3.1-windows-x64.zip` (plugin), `TitanTrainer-v1.3.1-source.zip` (source)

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
- **A recorder:** record what you do in Free Play, watch it again in the game, cut clips or make an MP4 video.
- **Clip sharing, if you want to:** send a clip to the plugin's developer, who may use its data to create a lesson.
- Controller, keyboard or mouse, in 6 languages.

### How to start

In the main menu, click **TITAN TRAINER** or press **L1 / LB**. In Free Play, press **R3 / RS**. Anywhere else: `F2` > Plugins > TitanTrainer.

### Offline only

TitanTrainer works in Free Play only and gives no advantage online.

### Notes for reviewers

- **Offline:** driving inputs are only read or changed in Free Play.
- **Memory:** a few small features use Unreal's reflection data because the SDK does not cover them. `GhostLook.cpp` replaces the material of the demo car the plugin spawned. `GameMenu.cpp` keeps the controller away from the main menu while the plugin's own menu is open, and hides from the game, until the next frame, a button the plugin has just used in Free Play. `Recorder.cpp` switches the goals off while a recording is played again. `CarPhoto.cpp` copies a part of the picture on screen to draw the player's car as an icon. `TitanTrainer.cpp` empties the Free Play command the game is about to run from the D-pad while the menu or a lesson uses it. Reads are guarded, and nothing is written if the layout is not the expected one.
- **Network:** the plugin downloads two small public files from its site (`roadmap.json`, `share.json`) and, if sharing is open, the list of contributors. It sends a clip only when the player presses Send after agreeing. What is sent, for how long it is kept and how to delete it: https://legerycheese.github.io/TitanTrainer/privacy.html. The server is in `tools/server`.
- **Videos:** to make an MP4, the plugin plays the recording and captures the picture and the sound of the game only, when the player asks for it. More detailed graphics can be set during the video; the player's own settings come back right after, even after a crash.
- **BakkesMod shortcuts:** the ones on a button the plugin is using are removed for that time, then given back.
- **Files:** it writes its progress, the icon, the recordings and the list of shared clips in `data/TitanTrainer`. MP4 videos go to the Videos folder. If the player picks a Windows font, it copies that font file to `data/fonts/TitanTrainer`, because BakkesMod only reads fonts from there.
- **Pictures of the menu:** short videos built into the DLL, decoded with Windows Media Foundation.
