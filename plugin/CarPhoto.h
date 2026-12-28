#pragma once
// A drawing of the player's own car: two pictures of the screen, with and without the car, give its cut-out,
// which is then turned into flat colours with thick dark lines. Render thread only.

#include "imgui.h"

#include <filesystem>

namespace CarPhoto {

struct Region { float x = 0, y = 0, size = 0; }; // square around the car, as fractions of the screen height

void Load(const std::filesystem::path& file); // the last drawing; new ones are saved there

// Copies the screen as the game drew it, before any plugin window. first: with the car, otherwise without it.
bool Grab(const Region& region, bool first);
void Develop(); // both pictures taken: make the drawing, in the background

// The drawing, or null if there is none yet. Left half: the car. Right half: its white silhouette, a bit larger.
// The car is centred and kCarPart of the half's width.
constexpr float kCarPart = 0.78f;
ImTextureID Texture();

void Shutdown();

} // namespace CarPhoto
