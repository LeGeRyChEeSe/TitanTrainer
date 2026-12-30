#pragma once
// The game's own menus: is the main menu showing, and keeping the controller away from it. Game thread only.
// If the game's internals change, everything here does nothing.

#include "bakkesmod/plugin/bakkesmodplugin.h"

namespace GameMenu {

// The main menu list (Play, Garage...) is on screen with nothing over it.
bool AtRoot(GameWrapper& game);

// Any of the game's menus is open, such as the pause menu.
bool Any(GameWrapper& game);

// While blocked, the menus ignore the controller; plugins still see it.
// A menu that opens while blocked stays deaf for good.
void Block(GameWrapper& game, bool blocked);

// Left stick as the menus read it (there is no car to read it from), up and right positive.
bool Stick(GameWrapper& game, float& x, float& y);

// The menus' own cursor, in pixels. The Windows one is kept in the middle of the screen and tells nothing.
bool Mouse(GameWrapper& game, float& x, float& y);

} // namespace GameMenu
