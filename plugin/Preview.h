#pragma once
// Moving pictures of the lessons for the menu, built into the plugin (TitanTrainer.rc): a still JPEG from 201 and an
// H.264 video from 301, whose first picture is the still. Read in the background. Render thread only.

#include "imgui.h"

namespace Preview {

// The still, or the video when moving. One video plays at a time. Null: not there, or not read yet.
// Without a video decoder (Windows N, Wine), the still stays.
ImTextureID Get(int still, bool moving);

void Shutdown();

} // namespace Preview
