#pragma once
// Turns the demo car into a glass copy of itself. Game thread only.

#include "bakkesmod/plugin/bakkesmodplugin.h"

namespace GhostLook {

// Safe to call again and again: does nothing while the car is already glass. If the game's internals are not
// what we expect (after a game update for example) the car simply keeps its normal look.
void MakeGlass(GameWrapper& game, CarWrapper car);

} // namespace GhostLook
