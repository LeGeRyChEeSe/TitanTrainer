#pragma once
// Records the game's picture and its own sound (not the rest of the PC) to an .mp4: H.264 and AAC.
// The picture is converted on the graphics card and encoded in the background.

#include <atomic>
#include <filesystem>
#include <string>

struct ID3D11Device;

namespace VideoExport {

struct Settings {
    std::filesystem::path file; // its folder must exist; written as <file>.part until it is complete
    int height = 1080;          // 0: as the screen
    int fps = 60;
    int bitrate = 0;            // bits per second, 0: automatic
    bool sound = true;
    // Seconds into the video that the game is showing, instead of real time: for a game that runs faster. No sound then.
    // Must outlive the recording.
    const std::atomic<double>* clock = nullptr;
};

enum class State {
    Idle,
    Starting,  // about half a second: nothing is recorded yet
    Recording,
    Finishing,
    Done,
    Failed,    // see error; no file is left
};

struct Info {
    State state = State::Idle;
    std::string error;
    int width = 0, height = 0;
    int frames = 0;       // written
    int repeated = 0;     // of which: the previous picture again, the game was slower than the video
    int dropped = 0;      // pictures lost because the encoder was too slow
    double seconds = 0.0; // length of the video so far
    bool hardware = false;
    bool sound = false;   // there is a sound track
    bool heard = false;   // and it is not only silence
    std::string soundMethod; // how the sound was captured, or why not
};

// False: nothing was started, see error.
bool Start(const Settings& settings, std::string& error);

// Render thread, once per rendered frame, with the back buffer as the render target. Keep calling it after Stop,
// until the state is Done or Failed: the last pictures are still on the graphics card.
void Frame(ID3D11Device* device);

void Stop();     // returns at once, the file is ready when the state is Done
Info Status();
void Shutdown(); // waits for the threads. A video still being recorded is thrown away, one being finished is kept.

} // namespace VideoExport
