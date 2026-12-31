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

// To call from HandleKeyPress: the game then finds nothing to do with this key, until ReturnKeys on the next frame.
// Only the copy of the player's keys that the game reads while playing is changed, never the saved one.
void TakeKey(GameWrapper& game, const std::string& key);
void ReturnKeys(GameWrapper& game);

// Left stick as the menus read it (there is no car to read it from), up and right positive.
bool Stick(GameWrapper& game, float& x, float& y);

// Any stick is pushed, in game too. False when it cannot be told.
bool AnyStick(GameWrapper& game, float least);

// The menus' own cursor, in pixels. The Windows one is kept in the middle of the screen and tells nothing.
bool Mouse(GameWrapper& game, float& x, float& y);

} // namespace GameMenu
