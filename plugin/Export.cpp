// Makes a video of a recording: it is played again in the game, filmed by VideoExport. Game thread, unless said otherwise.
#include <windows.h>
#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

#include "TitanTrainer.h"
#include "VideoExport.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;
using Lang::Str;
using Lang::Tr;

namespace {

// The game's own "high" profile, without the blurs, which hide the car; then what makes the picture sharp.
constexpr std::pair<const char*, const char*> kBest[] = {
    { "DetailMode", "2" }, { "AmbientOcclusion", "True" }, { "Bloom", "True" }, { "bAllowLightShafts", "True" }, { "LensFlares", "True" }, { "DynamicShadows", "True" },
    { "MaxShadowResolution", "2048" }, { "MaxAnisotropy", "16" }, { "bAllowPostprocessMLAA", "True" }, { "ScreenPercentage", "100.000000" },
};

constexpr double kSettle = 1.5; // seconds for the graphics and the camera to be in place

fs::path Known(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path))) out = path;
    CoTaskMemFree(path);
    return out;
}

// What the game uses now: it writes its file at each change.
std::map<std::string, std::string> Graphics() {
    std::map<std::string, std::string> out;
    std::ifstream in(Known(FOLDERID_Documents) / "My Games" / "Rocket League" / "TAGame" / "Config" / "TASystemSettings.ini");
    bool here = false;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line[0] == '[') here = line == "[SystemSettings]";
        else if (const size_t at = line.find('='); here && at != std::string::npos) out[line.substr(0, at)] = line.substr(at + 1);
    }
    return out;
}

bool Plain(const std::string& v) { return !v.empty() && v.size() < 20 && std::all_of(v.begin(), v.end(), [](unsigned char c) { return std::isalnum(c) || c == '.' || c == '-'; }); }

} // namespace

fs::path TitanTrainer::VideoFolder() {
    static const fs::path folder = [] {
        const fs::path videos = Known(FOLDERID_Videos);
        return videos.empty() ? fs::path() : videos / "TitanTrainer";
    }();
    return folder;
}

fs::path TitanTrainer::GraphicsPath() const { return takesDir_.parent_path() / "graphics.txt"; }

// What the player had is on the disk before anything changes: put back at the next start if the game crashes meanwhile.
void TitanTrainer::RaiseGraphics() {
    std::error_code ec;
    if (fs::exists(GraphicsPath(), ec)) RestoreGraphics();
    const auto now = Graphics();
    std::ostringstream old;
    std::vector<std::string> changes;
    for (const auto& [key, best] : kBest) {
        const auto it = now.find(key);
        if (it == now.end() || !Plain(it->second) || it->second == best) continue;
        old << key << ' ' << it->second << '\n';
        changes.push_back(std::string("SCALE SET ") + key + ' ' + best);
    }
    if (changes.empty()) return;
    std::ofstream out(GraphicsPath(), std::ios::binary);
    out << old.str();
    out.close();
    if (!out) { fs::remove(GraphicsPath(), ec); cvarManager->log("Video: the graphics cannot be saved, they stay as they are"); return; }
    for (const std::string& c : changes) gameWrapper->ExecuteUnrealCommand(c);
}

void TitanTrainer::RestoreGraphics() {
    std::ifstream in(GraphicsPath(), std::ios::binary);
    if (!in) return;
    std::map<std::string, std::string> old;
    for (std::string key, value; in >> key >> value;)
        if (Plain(value) && std::any_of(std::begin(kBest), std::end(kBest), [&](const auto& b) { return key == b.first; })) old[key] = value;
    in.close();
    const auto now = Graphics();
    for (const auto& [key, value] : old) if (const auto it = now.find(key); it == now.end() || it->second != value) gameWrapper->ExecuteUnrealCommand("SCALE SET " + key + ' ' + value);
    const auto after = Graphics();
    bool same = true;
    for (const auto& [key, value] : old) if (const auto it = after.find(key); it != after.end()) same &= it->second == value;
    if (!same) cvarManager->log("Video: the graphics could not all be put back");
    std::error_code ec;
    fs::remove(GraphicsPath(), ec);
}

void TitanTrainer::VideoNote(const std::string& text, bool bad) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    videoNote_ = text;
    videoNoteBad_ = bad;
}

// The recording is played from start to end while the game's picture and sound go to a video.
void TitanTrainer::ExportTake(const fs::path& path) {
    if (export_ != Export::None || filming_ || VideoFolder().empty()) return;
    Rec::Take info;
    if (!LoadTake(path, info)) { LoadTakes(); return; }
    // <name> - TitanTrainer.mp4, or (2), (3)... The end also keeps Windows from refusing names such as "con".
    std::string name;
    for (char c : info.name) name += static_cast<unsigned char>(c) < 32 || std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos ? ' ' : c;
    name = Text::Clean(name, Rec::kNameLetters);
    if (name.empty()) name = path.stem().string();
    std::error_code ec;
    fs::create_directories(VideoFolder(), ec);
    for (int k = 1; k < 1000; ++k) {
        const std::string file = name + " - TitanTrainer" + (k > 1 ? " (" + std::to_string(k) + ")" : "") + ".mp4";
        exportFile_ = VideoFolder() / fs::path(std::u8string(file.begin(), file.end()));
        if (!fs::exists(exportFile_, ec)) break;
    }
    PlayTake(path, info.from);
    if (!playing_) return;
    shown_.from = info.from;
    shown_.to = info.to;
    playAt_ = info.from;
    playMoving_ = false; // the first picture, until the video has started
    VideoNote("", false);
    exportCancelled_ = false;
    exportSince_ = Now();
    exportUntil_ = 0.0;
    export_ = Export::Settling;
    if (videoBest_) RaiseGraphics();
}

// Every frame.
void TitanTrainer::ExportFrame() {
    if (export_ == Export::None) return;
    if (!playing_ && export_ != Export::Finishing) exportCancelled_ = true; // the player left, or pressed "back"
    if (export_ == Export::Settling) {
        std::string error;
        if (!exportCancelled_) {
            if (Now() - exportSince_ < kSettle) return;
            VideoExport::Settings to;
            to.file = exportFile_;
            to.height = videoSize_;
            to.sound = videoSound_;
            if (VideoExport::Start(to, error)) { export_ = Export::Starting; return; }
            cvarManager->log("Video: " + error);
        }
        VideoNote(Tr(exportCancelled_ ? Str::VideoCancelled : Str::VideoFailed), true);
        EndExport();
        return;
    }
    const VideoExport::Info v = VideoExport::Status();
    const bool over = v.state == VideoExport::State::Done || v.state == VideoExport::State::Failed;
    if (!over && exportCancelled_ && export_ != Export::Finishing) { VideoExport::Stop(); export_ = Export::Finishing; }
    if (export_ == Export::Starting && v.state == VideoExport::State::Recording) { playMoving_ = true; export_ = Export::Playing; }
    else if (export_ == Export::Playing && !playMoving_) {
        if (exportUntil_ == 0.0) exportUntil_ = Now() + 0.3; // the last sounds
        else if (Now() >= exportUntil_) { VideoExport::Stop(); export_ = Export::Finishing; }
    }
    if (!over) return;
    const bool failed = v.state == VideoExport::State::Failed;
    cvarManager->log("Video: " + (failed ? "failed, " + v.error : std::to_string(v.width) + "x" + std::to_string(v.height) + ", " + std::to_string(v.frames) +
        " pictures, " + std::to_string(v.repeated) + " repeated, " + std::to_string(v.dropped) + " lost, " + (v.hardware ? "hardware" : "software") + ", sound: " + v.soundMethod + (v.heard ? ", heard" : ", silent")));
    std::error_code ec;
    if (exportCancelled_) {
        if (!failed) fs::remove(exportFile_, ec);
        VideoNote(Tr(Str::VideoCancelled), true);
    } else if (failed) VideoNote(Tr(Str::VideoFailed), true);
    else {
        const std::u8string name = exportFile_.filename().u8string();
        std::string text = Tr(Str::VideoDone, std::string(name.begin(), name.end()));
        const bool jerky = (v.repeated + v.dropped) * 10 > v.frames, mute = videoSound_ && !v.sound;
        if (jerky) text += "\n" + Tr(Str::VideoJerky);
        if (mute) text += "\n" + Tr(Str::VideoMute);
        VideoNote(text, jerky || mute);
    }
    EndExport();
}

void TitanTrainer::EndExport() {
    RestoreGraphics();
    export_ = Export::None;
    StopPlaying(true);
}

void TitanTrainer::OpenVideos() {
    std::error_code ec;
    fs::create_directories(VideoFolder(), ec);
    ShellExecuteW(nullptr, L"open", VideoFolder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
