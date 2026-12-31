#include <windows.h>

#include "TitanTrainer.h"
#include "News.h"
#include "Preview.h"
#include "VideoExport.h"
#include "bakkesmod/wrappers/GameObject/CameraSettingsActorWrapper.h"
#include "Reflect.h"
#include "GameMenu.h"
#include "GhostLook.h"
#include "UiTheme.h"
#include "imgui.h"
#include "bakkesmod/wrappers/GuiManagerWrapper.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;
using TitanTrainerData::Drill;
using TitanTrainerData::DrillFrame;

BAKKESMOD_PLUGIN(TitanTrainer, "TitanTrainer", TITAN_TRAINER_VERSION, PLUGINTYPE_FREEPLAY)

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr float kRotToDeg = 180.0f / 32768.0f;
constexpr float kMinSpeed = 0.15f;
constexpr float kGhostLane = 230.0f, kGhostAhead = 260.0f; // where the demo car drives, seen from the player

double NowSec() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::string SpeedText(float v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%.2fx", v);
    return b;
}

constexpr int kHoldJump = 1, kHoldSlide = 2, kHoldBoost = 4; // holdButtons_

std::string Utf8(const fs::path& p) { // string() throws on what the Windows code page does not have
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

} // namespace

void TitanTrainer::onLoad() {
    drillsDir_ = gameWrapper->GetDataFolder() / "TitanTrainer" / "drills";
    std::error_code ec;
    fs::create_directories(drillsDir_, ec); // also holds the progress and the car picture, one level up
    CarPhoto::Load(gameWrapper->GetDataFolder() / "TitanTrainer" / "car.bin");
    takesDir_ = gameWrapper->GetDataFolder() / "TitanTrainer" / "recordings";
    LoadProgress();
    LoadDrills();
    LoadTakes();
    LoadBook();
    RegisterCommands();
    RegisterKeys();
    RestoreSettings();
    // The contributors have the button that the warnings had until 1.2.1.
    if (const int people = keys_[static_cast<int>(Action::MenuPeople)][1]; people >= 0 && people == keys_[static_cast<int>(Action::Warnings)][1]) cvarManager->getCvar("tt_pad_menu_warnings").setValue(std::string("XboxTypeS_Back"));
    LoadRoadmap();
    RecoverTake();
    RestoreGraphics(); // the game stopped during a video
    RecoverBinds();
    RefreshBinds();
    RequestFonts();

    gameWrapper->RegisterDrawable([this](CanvasWrapper c) { RenderCanvas(c); });

    // Real-time work (demo playback, menus) runs per rendered frame; anything about driving runs per physics tick.
    gameWrapper->HookEvent("Function Engine.GameViewportClient.Tick", [this](std::string) { OnFrame(); });
    gameWrapper->HookEventWithCaller<CarWrapper>(
        "Function TAGame.Car_TA.SetVehicleInput",
        [this](CarWrapper car, void* params, std::string) {
            if (params && !car.IsNull()) OnVehicleInput(car, *static_cast<ControllerInput*>(params));
        });

    gameWrapper->HookEventWithCaller<ActorWrapper>("Function TAGame.GameViewportClient_TA.HandleKeyPress",
        [this](ActorWrapper, void* params, std::string) { if (params) OnKey(params); });

    // The game moves the ball with the D-pad in Free Play, the same buttons as our menu. The command it is about to run
    // is a text: emptied, it does nothing.
    gameWrapper->HookEventWithCaller<ActorWrapper>("Function TAGame.PlayerController_TA.FreeplayCommand", [this](ActorWrapper, void* params, std::string) {
        if (params && (UiOpen() || running_) && inFreeplay_) Reflect::Poke<int>(reinterpret_cast<uintptr_t>(params) + offsetof(Reflect::Array, count), 0);
    });

    gameWrapper->HookEvent("Function TAGame.GameEvent_Soccar_TA.Destroyed", [this](std::string) {
        if (running_) Stop("Left Free Play.");
        StopPlaying(false);
        StopRecording();
    });

    cvarManager->log("TitanTrainer v" TITAN_TRAINER_VERSION ": " + loadReport_);
}

void TitanTrainer::onUnload() {
    GameMenu::ReturnKeys(*gameWrapper);
    ParkBinds(true);
    if (film_.started) FilmSpeed(0.0f);
    StopPlaying(false);
    if (gameWrapper->IsInFreeplay()) OpenGoals(true);
    StopRecording();
    if (running_) Stop();
    RemoveGhost();
    if (gameMenuBlocked_) GameMenu::Block(*gameWrapper, false);
    if (CarWrapper car = FindCar(photoCar_); !car.IsNull()) car.SetHidden2(0);
    VideoExport::Shutdown();
    RestoreGraphics();
    web_.stop();
    shareWeb_.stop();
    std::lock_guard<std::mutex> lock(uiMutex_); // the window may be being drawn
    unloading_ = true;
    CarPhoto::Shutdown();
    Preview::Shutdown();
}

void TitanTrainer::RegisterCommands() {
    auto cvar = [this](const char* name, const char* def, const char* desc, float lo, float hi, auto apply) {
        auto c = cvarManager->registerCvar(name, def, desc, true, true, lo, true, hi);
        c.addOnValueChanged([apply](std::string, CVarWrapper v) { apply(v); });
        apply(c);
    };
    cvar("tt_replay_speed", "0.5", "Playback speed of the Titan clips", kMinSpeed, 1.0f, [this](CVarWrapper v) { replaySpeed_ = std::clamp(v.getFloatValue(), kMinSpeed, 1.0f); });
    cvar("tt_speed", "0.35", "Practice game speed", kMinSpeed, 1.0f, [this](CVarWrapper v) {
        practiceSpeed_ = std::clamp(v.getFloatValue(), kMinSpeed, 1.0f);
        if (running_ && (phase_ == Phase::Attempt || phase_ == Phase::Ready)) SetGameSpeed(practiceSpeed_);
    });
    cvar("tt_autospeed", "1", "Adapt practice speed to your results", 0, 1, [this](CVarWrapper v) { autoSpeed_ = v.getBoolValue(); });
    cvar("tt_ghost", "1", "Show the ghost car", 0, 1, [this](CVarWrapper v) { showGhost_ = v.getBoolValue(); });
    cvar("tt_miss", "2", "After a miss: 0 restart at once, 1 show the message for 2 seconds, 2 until a key is pressed", 0, 2, [this](CVarWrapper v) { miss_ = static_cast<Miss>(std::clamp(v.getIntValue(), 0, 2)); });
    cvar("tt_inputs", "1", "Show the stick and buttons panel", 0, 1, [this](CVarWrapper v) { showInputs_ = v.getBoolValue(); });

    cvar("tt_video_size", "1080", "Lines of the videos: 720, 1080, or 0 as the screen", 0, 4320, [this](CVarWrapper v) { videoSize_ = v.getIntValue(); });
    cvar("tt_video_best", "1", "Detailed graphics during a video, then yours again", 0, 1, [this](CVarWrapper v) { videoBest_ = v.getBoolValue(); });
    cvar("tt_video_sound", "1", "Sound of the game in the videos", 0, 1, [this](CVarWrapper v) { videoSound_ = v.getBoolValue(); });
    cvar("tt_conflicts", "1", "Warn when a key of the plugin also does something in the game", 0, 1, [this](CVarWrapper v) { conflictsShown_ = v.getBoolValue(); });
    cvar("tt_menubutton", "1", "Show the TitanTrainer button in the main menu", 0, 1, [this](CVarWrapper v) { homeWanted_ = v.getBoolValue(); });

    cvarManager->registerCvar("tt_news_seen", "", "The last version whose news were shown", false);
    cvarManager->registerCvar("tt_roadmap_seen", "", "The last \"What's next?\" that was read", false);
    cvarManager->registerCvar("tt_record_given", "0", "The default keys that record have been set", false, true, 0, true, 1);
    cvarManager->registerCvar("tt_shortcut_given", "0", "The default button of the menu has been set", false, true, 0, true, 1);

    auto buttons = cvarManager->registerCvar("tt_buttons", "auto", "Controller buttons shown: auto, playstation, xbox");
    auto setButtons = [this](CVarWrapper v) {
        const std::string s = v.getStringValue();
        padStyle_ = s == "playstation" ? 1 : s == "xbox" ? 2 : 0;
        nextPadCheck_ = 0.0;
    };
    buttons.addOnValueChanged([setButtons](std::string, CVarWrapper v) { setButtons(v); });
    setButtons(buttons);

    RegisterLook();

    auto lang = cvarManager->registerCvar("tt_language", "auto", "Interface language: auto, en, fr, es, de, it, pt");
    lang.addOnValueChanged([this](std::string, CVarWrapper v) { SetLanguage(v.getStringValue()); });
    SetLanguage(lang.getStringValue());

    auto cmd = [this](const char* name, const char* desc, std::function<void(std::vector<std::string>)> fn) {
        cvarManager->registerNotifier(name, std::move(fn), desc, PERMISSION_ALL);
    };
    cmd("tt_start", "Start a lesson: tt_start [number]", [this](std::vector<std::string> a) {
        int i = selected_;
        if (a.size() > 1) i = std::atoi(a[1].c_str()) - 1;
        Start(i);
    });
    cmd("tt_stop", "Stop and restore normal speed", [this](std::vector<std::string>) { Stop("Stopped."); });
    cmd("tt_restart", "Restart the current demo or attempt", [this](std::vector<std::string>) { running_ ? Restart() : Start(selected_); });
    cmd("tt_next", "Next lesson", [this](std::vector<std::string>) { SelectRelative(1); });
    cmd("tt_prev", "Previous lesson", [this](std::vector<std::string>) { SelectRelative(-1); });
    cmd("tt_demo", "Watch the demo of the current lesson", [this](std::vector<std::string>) { if (running_) StartDemo(); });
    cmd("tt_practice", "Practice the current lesson", [this](std::vector<std::string>) { if (running_) StartPractice(); });
    cmd("tt_continue", "Continue the paused demo", [this](std::vector<std::string>) { DemoContinue(); });
    cmd("tt_slower", "Practice or playback speed -0.10x", [this](std::vector<std::string>) { ChangeSpeed(-0.10f); });
    cmd("tt_faster", "Practice or playback speed +0.10x", [this](std::vector<std::string>) { ChangeSpeed(0.10f); });
    cmd("tt_mirror", "Switch between leaning right and left", [this](std::vector<std::string>) { ToggleMirror(); });
    cmd("tt_menu", "Open or close the TitanTrainer window", [this](std::vector<std::string>) {
        std::string key;
        { std::lock_guard<std::mutex> lock(uiMutex_); key = bindPad_; }
        if (!UiOpen() && InMatch()) return; // the button has its own use there; F2 still opens it
        // The same key records when it is held: the menu waits until it is up (RecordButton).
        if (!UiOpen() && inFreeplay_ && !running_ && !gameWrapper->IsPaused() && ((RecordShared(true) && !KeyDown(MenuKey())) || (RecordShared(false) && !padMenuDown_))) { menuAsked_ = Now(); return; }
        if (UiOpen() && usingPad_ && (UsedInMenu(key, true) || Now() - menuOpenedAt_ < 0.05)) return; // the same button moves around in the menu
        ToggleMenu();
    });
    cmd("tt_export", "Make a video of the latest recording", [this](std::vector<std::string>) { if (!takes_.empty()) ExportTake(takes_[0].path); });
    cmd("tt_record", "Start or stop recording a mechanic", [this](std::vector<std::string>) { ToggleRecording(); });
    cmd("tt_reload", "Reload lesson files", [this](std::vector<std::string>) {
        if (running_) Stop();
        LoadDrills();
        cvarManager->log("TitanTrainer: " + loadReport_);
    });
}

// BakkesMod reads its config file when the game starts, but not when a plugin is loaded or updated later: without
// this, the settings would go back to the defaults, and the next save would make that permanent.
void TitanTrainer::RestoreSettings() {
    std::ifstream in(gameWrapper->GetBakkesModPath() / "cfg" / "config.cfg");
    bool known = false; // has already had the plugin
    for (std::string line; std::getline(in, line);) { // tt_name "value" //description
        if (line.rfind("tt_", 0) != 0) continue;
        known = true;
        const size_t space = line.find(' '), open = line.find('"'), close = open == std::string::npos ? open : line.find('"', open + 1);
        if (close == std::string::npos || space > open) continue;
        if (CVarWrapper c = cvarManager->getCvar(line.substr(0, space)); !c.IsNull()) c.setValue(line.substr(open + 1, close - open - 1));
    }
    CVarWrapper seen = cvarManager->getCvar("tt_news_seen");
    if (known) newsUnseen_ = seen.getStringValue() != kNews[0].version;
    else seen.setValue(std::string(kNews[0].version)); // nothing is new to a new player
}

// "What's next?": the one built into the plugin, or the last one read from the website if it is not older.
void TitanTrainer::LoadRoadmap() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&SpeedText), &self);
    Roadmap r, kept;
    if (HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(401), RT_RCDATA)) ReadRoadmap(std::string(static_cast<const char*>(LockResource(LoadResource(self, res))), SizeofResource(self, res)), r);
    std::ifstream in(gameWrapper->GetDataFolder() / "TitanTrainer" / "roadmap.json", std::ios::binary);
    std::string text(70000, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<size_t>(in.gcount()));
    if (ReadRoadmap(text, kept) && kept.updated >= r.updated) r = std::move(kept);
    CVarWrapper seen = cvarManager->getCvar("tt_roadmap_seen");
    if (seen.getStringValue().empty()) seen.setValue(r.mark); // nothing is new to a new player
    roadmapUnseen_ = seen.getStringValue() != r.mark;
    std::lock_guard<std::mutex> lock(uiMutex_);
    roadmap_ = std::move(r);
}

// Every frame: asks the website now and then, never during a match.
void TitanTrainer::UpdateRoadmap() {
    constexpr double kEvery = 3600.0; // seconds
    if (Now() >= nextRoadmap_ && !gameWrapper->IsInOnlineGame()) {
        nextRoadmap_ = Now() + kEvery;
        web_.ask({ L"legerycheese.github.io", L"/TitanTrainer/roadmap.json" });
    }
    Web::Reply got;
    Roadmap r;
    if (!web_.take(got) || got.status != 200 || !ReadRoadmap(got.body, r)) return;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        if (r.mark == roadmap_.mark || r.updated < roadmap_.updated) return;
        roadmap_ = r;
    }
    std::ofstream(gameWrapper->GetDataFolder() / "TitanTrainer" / "roadmap.json", std::ios::binary) << got.body;
    roadmapUnseen_ = cvarManager->getCvar("tt_roadmap_seen").getStringValue() != r.mark;
    cvarManager->log("TitanTrainer: \"What's next?\" of " + r.updated);
}

// How the plugin looks (Look.h). The display page changes look_ itself, then saves it here with SaveLook.
void TitanTrainer::RegisterLook() {
    auto text = [this](const std::string& name, const std::string& def, const char* desc, auto apply) {
        auto c = cvarManager->registerCvar(name, def, desc);
        auto read = [this, apply](CVarWrapper v) {
            if (savingLook_) return;
            const std::string t = v.getStringValue();
            std::lock_guard<std::mutex> lock(uiMutex_);
            apply(t);
        };
        c.addOnValueChanged([read](std::string, CVarWrapper v) { read(v); });
        read(c);
    };
    const Ui::Look usual;
    for (int i = 0; i < Ui::kElements; ++i)
        text(std::string("tt_ui_") + Ui::kElementIds[i], Ui::ToText(usual.spots[i]), "Place on the screen: x y size shown",
             [this, i](const std::string& t) { look_.spots[i] = Ui::ReadSpot(t, i == static_cast<int>(Ui::Element::Menu)); });
    for (int i = 0; i < Ui::kRoles; ++i)
        text(std::string("tt_color_") + Ui::kRoleIds[i], Ui::ToText(usual.colors[i]), "Colour: #RRGGBB",
             [this, i, def = usual.colors[i]](const std::string& t) { look_.colors[i] = Ui::ReadColor(t, def); });
    text("tt_ui_opacity", "0.92", "Opacity of the panels on the screen, 0.2 to 1",
         [this](const std::string& t) { look_.opacity = std::clamp(static_cast<float>(std::atof(t.c_str())), 0.2f, 1.0f); });

    auto font = cvarManager->registerCvar("tt_ui_font", Ui::kFonts[0].name, "Font: Roboto, Ubuntu, Segoe UI, Bahnschrift, Trebuchet, Verdana, Comic Sans, Consolas");
    auto setFont = [this](CVarWrapper v) {
        const std::string name = v.getStringValue();
        bool ask;
        {
            std::lock_guard<std::mutex> lock(uiMutex_);
            look_.font = 0;
            for (int i = 0; i < static_cast<int>(std::size(Ui::kFonts)); ++i) if (_stricmp(name.c_str(), Ui::kFonts[i].name) == 0) look_.font = i;
            ask = !fontNames_.empty(); // else onLoad does it, once the settings are read
        }
        if (ask) RequestFonts();
    };
    font.addOnValueChanged([setFont](std::string, CVarWrapper v) { setFont(v); });
    setFont(font);
}

// Render thread.
void TitanTrainer::SaveLook(Actions& todo) {
    lookChanged_ = false;
    lookSavedAt_ = Now();
    todo.push_back([this, l = look_] {
        auto set = [this](const std::string& name, const std::string& v) {
            if (CVarWrapper c = cvarManager->getCvar(name); !c.IsNull() && c.getStringValue() != v) c.setValue(v);
        };
        savingLook_ = true; // look_ may already be newer
        for (int i = 0; i < Ui::kElements; ++i) set(std::string("tt_ui_") + Ui::kElementIds[i], Ui::ToText(l.spots[i]));
        for (int i = 0; i < Ui::kRoles; ++i) set(std::string("tt_color_") + Ui::kRoleIds[i], Ui::ToText(l.colors[i]));
        char opacity[16];
        std::snprintf(opacity, sizeof(opacity), "%.2f", l.opacity);
        set("tt_ui_opacity", opacity);
        savingLook_ = false;
        set("tt_ui_font", Ui::kFonts[l.font].name);
    });
}

void TitanTrainer::SetLanguage(const std::string& code) {
    int i = Lang::Find(code);
    if (i < 0) { // auto: the Windows display language
        switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
        case LANG_FRENCH: i = Lang::Find("fr"); break;
        case LANG_SPANISH: i = Lang::Find("es"); break;
        case LANG_GERMAN: i = Lang::Find("de"); break;
        case LANG_ITALIAN: i = Lang::Find("it"); break;
        case LANG_PORTUGUESE: i = Lang::Find("pt"); break;
        default: i = 0; break;
        }
    }
    Lang::current = i;
}

void TitanTrainer::LoadDrills() {
    std::vector<Drill> loaded;
    int bad = 0;
    // The lessons built into the plugin (TitanTrainer.rc)...
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&SpeedText), &self);
    for (int id = 101; HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(id), RT_RCDATA); ++id) {
        const std::string text(static_cast<const char*>(LockResource(LoadResource(self, res))), SizeofResource(self, res));
        Drill d;
        std::string err;
        if (TitanTrainerData::LoadDrill(text, d, err)) { d.preview = id + 100; loaded.push_back(std::move(d)); }
        else ++bad;
    }
    // ...then any others found in the data folder.
    std::error_code ec;
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(drillsDir_, ec)) {
        if (e.path().extension() == ".json" && e.path().filename() != "index.json") files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& p : files) {
        Drill d;
        std::string err;
        if (TitanTrainerData::LoadDrillFromFile(p, d, err)) {
            if (std::none_of(loaded.begin(), loaded.end(), [&](const Drill& have) { return have.id == d.id; })) loaded.push_back(std::move(d));
        }
        else {
            ++bad;
            cvarManager->log("TitanTrainer: skipped " + Utf8(p.filename()) + ": " + err);
        }
    }
    std::lock_guard<std::mutex> lock(uiMutex_);
    library_ = std::move(loaded);
    selected_ = std::clamp(selected_, 0, std::max(0, static_cast<int>(library_.size()) - 1));
    loadReport_ = library_.empty() ? std::string("No lessons found") : std::to_string(library_.size()) + " lessons loaded";
    if (bad) loadReport_ += ", " + std::to_string(bad) + " skipped (see F6 console)";
}

const Drill& TitanTrainer::Current() const {
    return mirror_ && library_[selected_].isLesson() ? mirrored_ : library_[selected_];
}

// One "lesson_id speed" line per lesson.
void TitanTrainer::LoadProgress() {
    std::ifstream in(gameWrapper->GetDataFolder() / "TitanTrainer" / "progress.txt");
    for (std::string line; std::getline(in, line);) {
        const size_t space = line.rfind(' '); // a lesson of one's own may have spaces in its id
        float v = 0.0f;
        if (space != std::string::npos && std::istringstream(line.substr(space)) >> v) best_[line.substr(0, space)] = std::clamp(v, 0.0f, 1.0f);
    }
}

void TitanTrainer::SaveProgress() {
    // In another file first: a crash or a full disk must not lose what was there.
    const fs::path path = gameWrapper->GetDataFolder() / "TitanTrainer" / "progress.txt", part = gameWrapper->GetDataFolder() / "TitanTrainer" / "progress.part";
    {
        std::ofstream out(part);
        for (const auto& [id, v] : best_) out << id << ' ' << v << '\n';
        if (!out.flush()) return;
    }
    std::error_code ec;
    fs::rename(part, path, ec);
}

float TitanTrainer::BestSpeed(const std::string& id) const {
    const auto it = best_.find(id);
    return it == best_.end() ? 0.0f : it->second;
}

// ---------------------------------------------------------------------------
// ImGui window: BakkesMod only calls Render() while it is open, so it stays open for the HUD too
// ---------------------------------------------------------------------------

void TitanTrainer::ToggleMenu() {
    if (!menuVisible_ && gameWrapper->IsInOnlineGame()) return;
    if (ignoreMenuKey_ && MenuKeyDown()) return; // held: it repeats, and one press is one change
    ignoreMenuKey_ = true;
    if (playing_) { StopPlaying(true); return; }
    if (!menuVisible_) StopRecording();
    TakeNav(); // forget anything pressed before
    menuKeyArmed_ = false;
    listOpen_ = langOpen_ = false;
    menuVisible_ = !menuVisible_;
    menuOpenedAt_ = Now();
    if (menuVisible_) { menuSelected_ = selected_; RefreshGameKeys(); }
}

// Playing anything else than Free Play.
bool TitanTrainer::InMatch() const {
    return !gameWrapper->IsInFreeplay() && (gameWrapper->IsInOnlineGame() || gameWrapper->IsInCustomTraining() || gameWrapper->IsInReplay() || gameWrapper->IsInGame());
}

void TitanTrainer::SyncWindow() {
    const bool wanted = running_ || menuVisible_ || home_ || inFreeplay_;
    if (wanted == windowOpen_ || NowSec() < nextToggle_) return;
    nextToggle_ = NowSec() + 0.3;
    toggleExpected_ = true;
    cvarManager->executeCommand("togglemenu " + GetMenuName(), false);
}

// Each is asked for once: BakkesMod queues a font again each time it is asked for while still loading, and enough of
// them crash the game's rendering.
void TitanTrainer::RequestFonts() {
    std::lock_guard<std::mutex> lock(uiMutex_);
    const float scale = std::clamp(gameWrapper->GetScreenSize().Y / 1080.0f, 0.7f, 2.2f);
    int chosen = look_.font;
    std::string file = Ui::kFonts[chosen].file;
    if (Ui::kFonts[chosen].windows) { // BakkesMod only reads its own folder
        wchar_t windows[MAX_PATH] = {};
        GetWindowsDirectoryW(windows, MAX_PATH);
        const fs::path ours = gameWrapper->GetDataFolder() / "fonts" / "TitanTrainer";
        std::error_code ec;
        fs::create_directories(ours, ec);
        if (!fs::exists(ours / file, ec)) fs::copy_file(fs::path(windows) / "Fonts" / file, ours / file, ec);
        if (fs::exists(ours / file, ec)) file = "TitanTrainer/" + file;
        else {
            cvarManager->log("TitanTrainer: " + std::string(Ui::kFonts[chosen].name) + " is not installed on this PC");
            chosen = 0;
            file = Ui::kFonts[0].file;
        }
    }
    GuiManagerWrapper gui = gameWrapper->GetGUIManager();
    fontNames_.clear();
    auto ask = [&](float px) { // on a small screen two sizes can round to the same font
        const int size = static_cast<int>(std::lround(px * scale));
        const std::string name = "TitanTrainer" + (chosen ? "_" + std::to_string(chosen) + "_" : std::string()) + std::to_string(size);
        fontNames_.push_back(name);
        if (fontsAsked_.insert(name).second) gui.LoadFont(name, file, size);
    };
    if (chosen) for (float px : Ui::kFewSizes) ask(px);
    else for (float px : Ui::kTextSizes) ask(px);
    fontsReady_ = false;
}

// Render thread. The fonts are used only once all of them are there: each one that arrives rebuilds the others.
void TitanTrainer::UseFonts() {
    std::lock_guard<std::mutex> lock(uiMutex_);
    if (fontsReady_ || fontNames_.empty()) return;
    GuiManagerWrapper gui = gameWrapper->GetGUIManager();
    std::vector<ImFont*> fonts;
    for (const std::string& name : fontNames_) {
        ImFont* f = gui.GetFont(name);
        if (!f || !f->IsLoaded()) return;
        fonts.push_back(f);
    }
    fonts.resize(std::size(Ui::textFonts), nullptr);
    for (size_t i = 0; i < fonts.size(); ++i) Ui::textFonts[i] = fonts[i];
    fontsReady_ = true;
}

// ---------------------------------------------------------------------------
// Session control
// ---------------------------------------------------------------------------

void TitanTrainer::Start(int index) {
    if (library_.empty()) return;
    if (!gameWrapper->IsInFreeplay()) {
        SetProgress(Lang::Tr(Lang::Str::NeedFreeplay));
        cvarManager->log("TitanTrainer: open Free Play first.");
        return;
    }
    StopPlaying(false);
    StopRecording();
    ForgetLast();
    if (!LessonMap()) { OpenFreeplay(std::clamp(index, 0, static_cast<int>(library_.size()) - 1)); return; }
    selected_ = std::clamp(index, 0, static_cast<int>(library_.size()) - 1);
    mirrored_ = TitanTrainerData::MirrorDrill(library_[selected_]);
    running_ = true;
    RefreshGameKeys();
    listOpen_ = false;
    attempts_ = streak_ = failStreak_ = bestChain_ = 0;
    SetProgress("");
    lastFrame_ = NowSec();
    lastCar_ = 0;
    StartDemo();
}

// The lessons start near a goal of a standard field: elsewhere they would start in a wall.
bool TitanTrainer::LessonMap() const {
    const std::string map = gameWrapper->GetCurrentMap();
    for (const char* other : { "Hoops", "Shatter", "Throwback", "Labs_", "KO_" }) if (map.find(other) != std::string::npos) return false;
    return true;
}

void TitanTrainer::OpenFreeplay(int then) {
    if (gameWrapper->IsInOnlineGame() || (gameWrapper->IsInFreeplay() && LessonMap())) return;
    afterLoading_ = then;
    afterLoadingAt_ = 0.0;
    afterLoadingBy_ = NowSec() + 60.0;
    gameWrapper->ExecuteUnrealCommand("start Stadium_P?Game=TAGame.GameInfo_Tutorial_TA?Freeplay?");
}

// Once Free Play has loaded and the car is there, carry on with what the player chose in the main menu.
void TitanTrainer::AfterLoading() {
    if (afterLoading_ == kThenNothing) return;
    const double now = NowSec();
    if (now > afterLoadingBy_ || gameWrapper->IsInOnlineGame()) { afterLoading_ = kThenNothing; return; }
    if (!inFreeplay_ || !LessonMap() || gameWrapper->GetLocalCar().IsNull()) { afterLoadingAt_ = 0.0; return; }
    if (afterLoadingAt_ == 0.0) afterLoadingAt_ = now + 0.5;
    if (now < afterLoadingAt_) return;
    const int then = afterLoading_;
    afterLoading_ = kThenNothing;
    if (then >= 0) { menuVisible_ = false; Start(then); }
    else if (!menuVisible_) ToggleMenu();
}

void TitanTrainer::Stop(const std::string& why) {
    if (running_) SetGameSpeed(1.0f);
    running_ = false;
    RemoveGhost();
    listOpen_ = false;
    SetProgress(why);
}

void TitanTrainer::SetProgress(const std::string& text) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    progress_ = text;
}

void TitanTrainer::StartDemo() {
    phase_ = Phase::Demo;
    demoDone_ = false;
    demoTime_ = 0.0f;
    demoNextStep_ = demoShownStep_ = 0;
    demoPaused_ = false;
    blockJumpUntilRelease_ = true;
    coach_.reset({});
    demoError_.clear();
    demoSlideMissed_.clear();
    demoSlideHeld_ = demoSlideSpan_ = 0;
    demoPush_ = 0.0f;
    demoRelease_ = false;
    // The world keeps its real speed: slowing it down would leave only 18 physics ticks per second to
    // move the car and read the player's buttons. The demo itself is played back slowly.
    SetGameSpeed(1.0f);
}

void TitanTrainer::StartPractice() {
    if (!Current().isLesson()) { StartDemo(); return; }
    phase_ = Phase::Ready;
    throttleHeld_ = 0.0f;
    std::vector<DashCoach::Dir> plan;
    for (const auto* d : Current().dashes()) plan.push_back(DashCoach::DirFromCode(d->dir));
    coach_.reset(std::move(plan), Current().turn);
    SetGameSpeed(practiceSpeed_);
}

void TitanTrainer::Restart() {
    if (phase_ == Phase::Demo) StartDemo();
    else StartPractice();
}

void TitanTrainer::SelectRelative(int delta) {
    const int n = static_cast<int>(library_.size());
    if (n) Start(((selected_ + delta) % n + n) % n);
}

void TitanTrainer::WaitForKey() {
    waitKey_ = true;
    keyPressed_ = false;
    waitKeySince_ = NowSec();
}

void TitanTrainer::DemoContinue() {
    if (!running_ || phase_ != Phase::Demo) return;
    if (demoDone_) { StartPractice(); return; }
    demoPaused_ = demoRelease_ = false;
    demoError_.clear();
}

void TitanTrainer::ChangeSpeed(float delta) {
    const bool clip = running_ && !Current().isLesson();
    const float v = std::clamp(std::round(((clip ? replaySpeed_ : practiceSpeed_) + delta) * 20.0f) / 20.0f, kMinSpeed, 1.0f);
    cvarManager->getCvar(clip ? "tt_replay_speed" : "tt_speed").setValue(v);
}

void TitanTrainer::ToggleMirror() {
    mirror_ = !mirror_;
    if (running_) Restart();
}

// ---------------------------------------------------------------------------
// Per rendered frame
// ---------------------------------------------------------------------------

void TitanTrainer::OnFrame() {
    GameMenu::ReturnKeys(*gameWrapper);
    ParkBinds();
    ExportFrame();
    FilmFrame();
    ShareFrame();
    RecordButton();
    UpdateRoadmap();
    SeekFrame();
    if (recording_ && (UiOpen() || gameWrapper->IsPaused())) StopRecording();
    const bool wasInFreeplay = inFreeplay_.exchange(gameWrapper->IsInFreeplay());
    if (inFreeplay_ && !wasInFreeplay) { // BakkesMod may read its key file after loading the plugins
        RecoverBinds(true);
        CVarWrapper given = cvarManager->getCvar("tt_shortcut_given");
        if (given.getBoolValue()) RefreshBinds();
        else { // only once: a player who removes it does not want it back
            given.setValue(1);
            DefaultShortcut();
            cvarManager->executeCommand("writeconfig", false);
        }
        if (CVarWrapper rec = cvarManager->getCvar("tt_record_given"); !rec.getBoolValue()) {
            rec.setValue(1);
            DefaultRecordKeys();
            cvarManager->executeCommand("writeconfig", false);
        }
    }
    if (running_ && !inFreeplay_) Stop("Left Free Play.");
    if (!inFreeplay_ && (wasInFreeplay || playing_ || recording_)) { StopPlaying(false); StopRecording(); ForgetLast(); }
    if (!inFreeplay_) { photoBody_ = -1; photoTries_ = 0; }
    if (!inFreeplay_) { heldBall_.set = heldCar_.set = false; closedGoals_.clear(); }
    AfterLoading();
    if (menuVisible_ && gameWrapper->IsInOnlineGame()) ToggleMenu(); // one starts while it is open
    UpdateGameMenu();
    SyncWindow();
    UpdateNav();
    UpdateHud();
    if (!running_) return;
    LimitFrameRate();
    const double now = NowSec();
    lastFrame_ = now;
    const bool paused = gameWrapper->IsPaused();
    if (wasPaused_ && !paused && running_) RefreshGameKeys();
    wasPaused_ = paused;
    if (paused) return;

    PollButtons();
    if (!running_) return;
    if (!UiOpen() && (Waiting() ? keyPressed_ || (miss_ != Miss::Key && now - waitKeySince_ >= 2.0) : phase_ == Phase::Result && now >= resultUntil_)) StartPractice();
    ManageGhost();
}

// The guided demo stops at each key moment until the player makes the right move.
void TitanTrainer::TryDemoAction(const ControllerInput& in, bool jumpEdge) {
    const auto& d = Current();
    if (!demoPaused_ || UiOpen() || !d.isLesson()) return;
    const auto& step = d.steps[demoShownStep_];
    auto wrong = [this](std::string text) { demoError_ = std::move(text); }; // until the next press

    if (demoRelease_) { // the stick was pushed too soon: back to the centre first
        if (std::hypot(in.DodgeForward, StickSide(in)) >= DashCoach::kNosePush) return;
        demoRelease_ = false;
        demoError_.clear();
    }
    if (step.action == "lean") {
        const float want = d.mirrored ? -1.0f : 1.0f;
        // The game itself says whether the car would roll: powerslide only does when it shares its key with free air roll.
        const auto side = want > 0 ? DashCoach::Dir::R : DashCoach::Dir::L;
        if (in.Roll * want > 0.4f) DemoContinue();
        else if (in.Handbrake && std::fabs(in.Steer) > 0.4f && std::fabs(in.Roll) < 0.1f) wrong(Lang::Tr(Lang::Str::DemoLeanSlide, LeanKeys(side)));
        else if (in.Roll * want < -0.4f) wrong(Lang::Tr(Lang::Str::DemoWrongLean, Lang::DirText(side)));
    } else if (step.action == "steer") {
        const float want = step.dir == "L" ? -1.0f : 1.0f;
        if (!in.Handbrake && in.Steer * want > 0.4f) DemoContinue();
        else if (!in.Handbrake && in.Steer * want < -0.4f) wrong(Lang::Tr(Lang::Str::DemoWrongSteer, Lang::DirText(DashCoach::DirFromCode(step.dir))));
    } else if (jumpEdge) {
        const auto want = DashCoach::DirFromCode(step.dir), got = DashCoach::DirMeant(in.DodgeForward, StickSide(in), want);
        // Stricter than the practice, where time is short: here the right move is what there is to learn.
        const float drift = step.action == "dash" && got == want ? DashCoach::Drift(in.DodgeForward, StickSide(in), want, SampleDrillFrame(d, step.time).roll) : 0.0f;
        if (drift > DashCoach::MaxDrift(want) || drift < -25.0f) wrong(Lang::Tr(Lang::Str::DemoStickOff, Lang::DirText(want), std::to_string(std::lround(std::fabs(drift)))));
        else if (step.action != "dash" || got == want) {
            if (demoShownStep_ > 0) JudgeDemoSlide(demoShownStep_ - 1, in.Handbrake != 0);
            demoSlideHeld_ = demoSlideSpan_ = 0;
            DemoContinue();
        }
        else wrong(Lang::Tr(Lang::Str::DemoWrongDir, Lang::DirText(want), Lang::DirText(got)));
    }
}

// The powerslide asked for after a dash of the demo: not holding it does not stop the lesson, but it shows.
void TitanTrainer::JudgeDemoSlide(int step, bool atPress) {
    const auto& d = Current();
    if (d.steps[step].action != "dash" || std::find(demoSlideMissed_.begin(), demoSlideMissed_.end(), step) != demoSlideMissed_.end()) return;
    std::vector<DashCoach::Dir> plan;
    size_t at = 0;
    for (int i = 0; i < static_cast<int>(d.steps.size()); ++i) {
        if (i == step) at = plan.size();
        if (d.steps[i].action == "dash") plan.push_back(DashCoach::DirFromCode(d.steps[i].dir));
    }
    DashCoach::Coach turn;
    turn.reset(plan, d.turn);
    if (demoSlideSpan_ > 0 && DashCoach::AsksSlide(plan, at, turn.turnSide()) && !DashCoach::SlideHeld(atPress, demoSlideHeld_, demoSlideSpan_)) demoSlideMissed_.push_back(step);
}

// Presses noted by OnKey (Input.cpp).
void TitanTrainer::PollButtons() {
    bool hit[4];
    for (int i = 0; i < 4; ++i) { hit[i] = lessonHit_[i] && !UiOpen(); lessonHit_[i] = false; }
    const bool guided = phase_ == Phase::Demo && Current().isLesson(); // clips only play: they have the speed controls
    if (hit[0]) { TakeNav(); menuKeyArmed_ = false; listCursor_ = selected_; listOpen_ = true; }
    else if (hit[1]) { phase_ == Phase::Demo ? StartPractice() : StartDemo(); }
    else if (hit[2]) { guided ? StartDemo() : ChangeSpeed(-0.10f); }
    else if (hit[3]) { guided ? DemoContinue() : ChangeSpeed(0.10f); }
}

void TitanTrainer::AdvanceDemo(float dt) {
    const auto& d = Current();
    if (!demoPaused_ && !demoDone_ && !UiOpen()) {
        // Titan clips play without pauses, at the speed the player chose; lessons are slowed around the dashes.
        demoTime_ += dt * DemoRate();
        const int next = demoNextStep_;
        const bool beforeDash = d.isLesson() && next > 0 && next < static_cast<int>(d.steps.size()) && d.steps[next].action == "dash" && d.steps[next - 1].action != "dash";
        if (beforeDash && live_.DodgeForward > DashCoach::kNosePush) demoPush_ += DemoRate();
        if (demoNextStep_ < static_cast<int>(d.steps.size()) && demoTime_ >= d.steps[demoNextStep_].time) {
            demoShownStep_ = demoNextStep_++;
            if (d.isLesson()) {
                demoTime_ = d.steps[demoShownStep_].time;
                demoPaused_ = true;
                if (beforeDash && demoPush_ >= DashCoach::kNoseTicks) {
                    demoRelease_ = true;
                    demoError_ = Lang::Tr(Lang::Str::StickSoon, Lang::DirText(DashCoach::Dir::F));
                }
            }
        }
        if (demoTime_ >= d.duration) {
            if (d.isLesson() && !demoSlideMissed_.empty()) {
                demoTime_ = d.duration;
                demoDone_ = true;
                WaitForKey();
                return;
            }
            if (d.isLesson()) { StartPractice(); return; }
            demoTime_ = 0.0f;
            demoNextStep_ = demoShownStep_ = 0;
        }
    }
}

// ---------------------------------------------------------------------------
// Per physics tick
// ---------------------------------------------------------------------------

void TitanTrainer::Hold(Frozen& f, ActorWrapper a) {
    if (a.IsNull()) return;
    if (!f.set) f = { a.GetLocation(), a.GetVelocity(), a.GetAngularVelocity(), a.GetRotation(), true };
    a.SetLocation(f.at);
    a.SetRotation(f.rot);
    a.SetVelocity(Vector(0, 0, 0));
    a.SetAngularVelocity(Vector(0, 0, 0), false);
}

void TitanTrainer::Release(Frozen& f, ActorWrapper a) {
    if (f.set && !a.IsNull()) {
        a.SetLocation(f.at); // it may have been in a clip being filmed until now
        a.SetRotation(f.rot);
        a.SetVelocity(f.speed);
        a.SetAngularVelocity(f.spin, false);
    }
    f.set = false;
}

void TitanTrainer::OnVehicleInput(CarWrapper car, ControllerInput& input) {
    if (!gameWrapper->IsInFreeplay()) {
        if (menuVisible_ && !gameWrapper->IsInOnlineGame()) input = ControllerInput{};
        return;
    }
    CarWrapper mine = gameWrapper->GetLocalCar();
    if (mine.IsNull() || mine.memory_address != car.memory_address) return; // the demo car has inputs too
    if (playing_) { PlayTick(car, input); return; }
    if (UiOpen()) {
        ReadStick(StickSide(input), input.DodgeForward);
        input = ControllerInput{};
        holdButtons_ = kHoldJump | kHoldSlide | kHoldBoost;
        holdThrottle_ = false; // only for a trigger that closes the menu: the others may already be driving again
        for (Action a : { Action::Accept, Action::Back, Action::PrevTab, Action::NextTab }) holdThrottle_ |= KeyOf(a, true).find("Trigger") != std::string::npos;
        // BakkesMod shortcuts ("ballontop", "rebound_shoot"...) and the reset button cannot be blocked,
        // so the ball and the car are held in place instead. During a lesson the car is already placed by the lesson.
        if (heldBallCam_ < 0) heldBallCam_ = BallCam(car);
        if (ServerWrapper game = gameWrapper->GetCurrentGameState(); !game.IsNull()) Hold(heldBall_, ActorWrapper(game.GetBall().memory_address));
        // Nor can the ball camera button, which is also one of ours.
        if (running_) heldCar_.set = false;
        else Hold(heldCar_, ActorWrapper(car.memory_address));
        if (!FilmTick(car, input)) SetBallCam(car, heldBallCam_);
    } else {
        SetBallCam(car, heldBallCam_); // a recording may have changed it
        stickNav_ = heldBallCam_ = -1;
        stickArmed_ = false;
        if (heldBall_.set) if (ServerWrapper game = gameWrapper->GetCurrentGameState(); !game.IsNull()) Release(heldBall_, ActorWrapper(game.GetBall().memory_address));
        OpenGoals();
        if (running_) heldCar_.set = false; // a lesson just started
        else if (heldCar_.set) Release(heldCar_, ActorWrapper(car.memory_address));
        if (holdButtons_) { // the button that closed the menu must not make the car jump
            holdButtons_ &= (input.Jump ? kHoldJump : 0) | (input.Handbrake ? kHoldSlide : 0) | (input.ActivateBoost ? kHoldBoost : 0);
            if (holdButtons_ & kHoldJump) input.Jump = input.Jumped = 0;
            if (holdButtons_ & kHoldSlide) input.Handbrake = 0;
            if (holdButtons_ & kHoldBoost) input.ActivateBoost = input.HoldingBoost = 0;
        }
        if (holdThrottle_) {
            holdThrottle_ = std::fabs(input.Throttle) > 0.05f;
            input.Throttle = 0.0f;
        }
    }
    if (running_) OnPhysicsTick(car, input);
    else if (!UiOpen()) RecordTick(car, input); // the car is held still, or in a clip being filmed: not what the player did
}

void TitanTrainer::OnPhysicsTick(CarWrapper car, ControllerInput& input) {
    const Drill& d = Current();
    live_ = input;
    const Rotator rot = car.GetRotation();
    livePitch_ = rot.Pitch * kRotToDeg;
    const float roll = rot.Roll * kRotToDeg, rollRate = std::remainder(roll - liveRoll_, 360.0f) / DashCoach::kTickSec;
    liveRoll_ = roll;
    liveContacts_ = car.GetNumWheelContacts();
    const Vector vel = car.GetVelocity();
    // Once the key is released the car keeps rolling, slower and slower, until it lands: about 20 degrees more after a short tap.
    // Measured in game: the rate drops by a factor e every 1/5.2 s. Gravity is 650, the first wheel touches at a height of about 26.
    const float fall = (vel.Z + std::sqrt(std::max(0.0f, vel.Z * vel.Z + 1300.0f * (car.GetLocation().Z - 26.0f)))) / 650.0f;
    landingRoll_ = liveContacts_ > 0 ? liveRoll_ : liveRoll_ + rollRate / 5.2f * (1.0f - std::exp(-5.2f * std::max(0.0f, fall)));
    if (std::fabs(input.Roll) > 0.3f) leanDirect_ = std::fabs(input.Steer) < 0.3f;
    liveSpeed_ = std::hypot(vel.X, vel.Y);
    ParkBall();

    // The game's own reset button gives the player a new car, in any phase: start the current demo or attempt over.
    // (StartNewRound cannot be relied on for this: it left the attempt running.)
    const bool wasReset = lastCar_ && lastCar_ != car.memory_address;
    lastCar_ = car.memory_address;
    if (wasReset) Restart();
    PoseGhost();

    const bool jumpEdge = input.Jump && !prevJumpInput_;
    prevJumpInput_ = input.Jump;

    if (phase_ == Phase::Demo) {
        if (blockJumpUntilRelease_) blockJumpUntilRelease_ = input.Jump;
        else TryDemoAction(input, jumpEdge);
        if (!demoPaused_ && !UiOpen() && d.isLesson()) {
            ++demoSlideSpan_;
            demoSlideHeld_ += input.Handbrake != 0;
            const int last = static_cast<int>(d.steps.size()) - 1;
            if (demoShownStep_ == last && demoTime_ - d.steps[last].time > DashCoach::kLastSlideTicks * DashCoach::kTickSec && demoSlideSpan_ > 0) {
                JudgeDemoSlide(last, false);
                demoSlideSpan_ = -1000000; // once
            }
        }
        input = ControllerInput{};
        AdvanceDemo(DashCoach::kTickSec);
        if (phase_ == Phase::Demo) PosePlayback(car, demoTime_, demoPaused_ || demoDone_ || UiOpen() ? 0.0f : DemoRate(), 0.0f, 0.0f);
        return;
    }

    if (phase_ == Phase::Ready || UiOpen()) {
        const float throttle = input.Throttle;
        input = ControllerInput{};
        PoseCar(car, d.frames.front(), false);
        if (UiOpen()) { if (phase_ != Phase::Ready) StartPractice(); return; }
        // Roll out after half a second of real time with the accelerator held.
        throttleHeld_ = throttle > 0.3f ? throttleHeld_ + DashCoach::kTickSec / practiceSpeed_ : 0.0f;
        if (throttleHeld_ >= 0.5f) {
            PoseCar(car, d.frames.front(), true);
            phase_ = Phase::Attempt;
            attemptTick_ = 0;
            attemptSpeed_ = practiceSpeed_;
        }
        return;
    }

    if (phase_ == Phase::Attempt) {
        ++attemptTick_;
        attemptSpeed_ = std::min(attemptSpeed_, practiceSpeed_);
        DashCoach::Tick t;
        t.contacts = liveContacts_;
        t.onGround = car.GetbOnGround();
        t.jumped = car.GetbJumped();
        t.doubleJumped = car.GetbDoubleJumped();
        t.dodging = car.IsDodging();
        t.pitchDeg = livePitch_;
        t.rollDeg = liveRoll_;
        t.z = car.GetLocation().Z;
        t.speed = liveSpeed_;
        t.stickFwd = input.DodgeForward;
        t.stickSide = StickSide(input);
        t.yawDeg = rot.Yaw * kRotToDeg;
        t.slide = input.Handbrake != 0;
        coach_.update(t);
        // Nothing attempted for 3 s of game time: start over rather than drive into the wall.
        const bool cut = miss_ == Miss::Restart && coach_.fault != DashCoach::Fault::None; // do not even wait for the car to settle
        if (coach_.finished || cut || (coach_.jumps == 0 && attemptTick_ > 360)) FinishAttempt();
    }
    if (Waiting()) input = ControllerInput{}; // the key that clears the message must not drive
}

void TitanTrainer::FinishAttempt() {
    if (coach_.jumps == 0) { StartPractice(); return; }
    phase_ = Phase::Result;
    resultUntil_ = NowSec() + 2.0;
    waitKey_ = false;
    if (!coach_.succeeded() || coach_.partial()) WaitForKey();
    ++attempts_;
    bestChain_ = std::max(bestChain_, coach_.goodDashes());
    SetProgress("");
    cvarManager->log("TitanTrainer: " + Current().name + (Current().mirrored ? " (mirrored) " : " ") + SpeedText(attemptSpeed_) + ": " +
                     std::to_string(coach_.goodDashes()) + "/" + std::to_string(coach_.plan.size()) + " " + coach_.message);
    if (coach_.succeeded()) {
        if (attemptSpeed_ > BestSpeed(Current().id) + 0.001f) {
            { std::lock_guard<std::mutex> lock(uiMutex_); best_[Current().id] = attemptSpeed_; }
            SaveProgress();
        }
        ++streak_;
        failStreak_ = 0;
        if (streak_ >= 3) {
            if (attemptSpeed_ >= 0.99f) SetProgress(Lang::Tr(Lang::Str::FullSpeed));
            else if (autoSpeed_) {
                ChangeSpeed(0.10f);
                SetProgress(Lang::Tr(Lang::Str::SpeedUp, SpeedText(practiceSpeed_)));
                streak_ = 0;
            }
        }
    } else {
        streak_ = 0;
        if (++failStreak_ >= 5 && autoSpeed_ && practiceSpeed_ > 0.26f) {
            ChangeSpeed(-0.05f);
            SetProgress(Lang::Tr(Lang::Str::SlowDown, SpeedText(practiceSpeed_)));
            failStreak_ = 0;
        }
        if (miss_ == Miss::Restart) StartPractice();
    }
}

// ---------------------------------------------------------------------------
// Game state helpers
// ---------------------------------------------------------------------------

void TitanTrainer::SetGameSpeed(float speed) {
    appliedSpeed_ = speed;
    CVarWrapper c = cvarManager->getCvar("sv_soccar_gamespeed");
    if (!c.IsNull()) c.setValue(speed);
}

// Unreal never simulates less than 0.5 ms per frame. At 800 FPS that silently turns 0.20x into 0.40x,
// so while slowed down we hold frames just long enough for the requested speed to be real.
void TitanTrainer::LimitFrameRate() {
    if (appliedSpeed_ > 0.95f) return;
    const double minFrame = 0.00055 / appliedSpeed_;
    while (NowSec() - lastFrame_ < minFrame) {}
}

// Plays the recording on a car. Called on physics ticks only. Position and matching velocity together let the game interpolate the car
// between ticks exactly like one that is really driving, at any frame rate. The velocity is the distance to
// the next tick's position: the one stored in replays does not quite match how far the car moves.
void TitanTrainer::PosePlayback(CarWrapper car, float t, float rate, float ahead, float side) {
    const auto& d = Current();
    DrillFrame f = SampleDrillFrame(d, t);
    const DrillFrame next = SampleDrillFrame(d, t + DashCoach::kTickSec * rate);
    f.vx = (next.x - f.x) / DashCoach::kTickSec;
    f.vy = (next.y - f.y) / DashCoach::kTickSec;
    f.vz = (next.z - f.z) / DashCoach::kTickSec;
    const float yaw0 = d.frames.front().yaw;
    f.x += std::cos(yaw0) * ahead - std::sin(yaw0) * side;
    f.y += std::sin(yaw0) * ahead + std::cos(yaw0) * side;
    PoseCar(car, f, true);
}

void TitanTrainer::PoseCar(CarWrapper car, const DrillFrame& f, bool keepVelocity) {
    constexpr float toRot = 32768.0f / kPi;
    car.SetLocation(Vector{ f.x, f.y, f.z });
    car.SetRotation(Rotator{ static_cast<int>(f.pitch * toRot), static_cast<int>(f.yaw * toRot), static_cast<int>(f.roll * toRot) });
    car.SetVelocity(keepVelocity ? Vector{ f.vx, f.vy, f.vz } : Vector{ 0.0f, 0.0f, 0.0f });
    car.SetAngularVelocity(Vector{ 0.0f, 0.0f, 0.0f }, false);
}

// Dash practice does not need the ball. It is held far away but straight ahead of the car, so that
// ball cam keeps looking forward and LEFT / RIGHT on screen match the stick.
void TitanTrainer::ParkBall() {
    ServerWrapper server = gameWrapper->GetCurrentGameState();
    if (server.IsNull()) return;
    BallWrapper ball = server.GetBall();
    if (ball.IsNull()) return;
    // Lessons start at x = 0 facing +Y. Titan clips turn around, so there it just sits in a far corner.
    ball.SetLocation(Current().isLesson() ? Vector{ 0.0f, 4700.0f, 93.0f } : Vector{ 3000.0f, 4700.0f, 93.0f });
    ball.SetVelocity(Vector{ 0.0f, 0.0f, 0.0f });
    ball.SetAngularVelocity(Vector{ 0.0f, 0.0f, 0.0f }, false);
}

// ---------------------------------------------------------------------------
// Demo car
// ---------------------------------------------------------------------------

CarWrapper TitanTrainer::FindCar(uintptr_t address) {
    ServerWrapper server = gameWrapper->GetCurrentGameState();
    if (address && !server.IsNull()) {
        auto cars = server.GetCars();
        for (int i = 0; i < cars.Count(); ++i) {
            CarWrapper c = cars.Get(i);
            if (!c.IsNull() && c.memory_address == address) return c;
        }
    }
    return CarWrapper(0);
}

void TitanTrainer::RemoveGhost() {
    // Spawned, but the lesson ended before the next frame: without this, the car and its bot would stay on the field.
    if (ghostPending_)
        if (ServerWrapper server = gameWrapper->GetCurrentGameState(); !server.IsNull()) {
            ghost_ = SpawnedCar(server);
            RemoveSpawnedBot(server);
        }
    CarWrapper ghost = FindCar(ghost_);
    ghost_ = 0;
    ghostPending_ = false;
    if (!ghost.IsNull()) ghost.Destroy();
}

// The car that was not there before SpawnCar, 0 if there is none.
uintptr_t TitanTrainer::SpawnedCar(ServerWrapper server) {
    CarWrapper me = gameWrapper->GetLocalCar(); // a reset gives the player a new car
    auto cars = server.GetCars();
    for (int i = 0; i < cars.Count(); ++i) {
        CarWrapper c = cars.Get(i);
        if (c.IsNull() || (!me.IsNull() && c.memory_address == me.memory_address)) continue;
        if (std::find(carsBeforeGhost_.begin(), carsBeforeGhost_.end(), c.memory_address) == carsBeforeGhost_.end()) return c.memory_address;
    }
    return 0;
}

void TitanTrainer::RemoveSpawnedBot(ServerWrapper server) {
    auto pris = server.GetPRIs();
    for (int i = pris.Count() - 1; i >= 0; --i) {
        PriWrapper p = pris.Get(i);
        if (p.IsNull() || std::find(prisBeforeGhost_.begin(), prisBeforeGhost_.end(), p.memory_address) != prisBeforeGhost_.end()) continue;
        if (ActorWrapper bot = p.GetOwner(); !bot.IsNull()) server.RemovePlayer(ControllerWrapper(bot.memory_address));
    }
}

// Creates and removes the demo car.
void TitanTrainer::ManageGhost() {
    const bool wanted = running_ && showGhost_ && phase_ != Phase::Demo && Current().isLesson();
    if (!wanted) { if (ghost_ || ghostPending_) RemoveGhost(); return; }
    ServerWrapper server = gameWrapper->GetCurrentGameState();
    CarWrapper me = gameWrapper->GetLocalCar();
    if (server.IsNull() || me.IsNull()) return;

    CarWrapper ghost = FindCar(ghost_);
    if (ghost.IsNull()) {
        ghost_ = 0;
        auto cars = server.GetCars();
        if (ghostPending_) { // spawned last frame: it is the car that was not there before
            ghostPending_ = false;
            ghost_ = SpawnedCar(server);
            if (!ghost_) { RemoveSpawnedBot(server); return; }
            ghost = FindCar(ghost_);
            // Borrow the player's profile just long enough to copy the look of their car. Detached at once,
            // so the clone gets no name tag, no score and no link with the player.
            ghost.SetbLoadoutSet(0);
            ghost.SetPRI(me.GetPRI());
            ghost.HandleLoadoutSelected(me.GetPRI());
            ghost.SetPRI(PriWrapper(0));
            me.GetPRI().SetCar(me);
            // SpawnCar also created a bot to drive it. Left in the game, it would get a car of its own at every reset.
            RemoveSpawnedBot(server);
            nextGhostLook_ = 0.0;
        } else {
            if (NowSec() < nextGhostTry_) return;
            nextGhostTry_ = NowSec() + 1.0;
            carsBeforeGhost_.clear();
            for (int i = 0; i < cars.Count(); ++i) if (CarWrapper c = cars.Get(i); !c.IsNull()) carsBeforeGhost_.push_back(c.memory_address);
            prisBeforeGhost_.clear();
            auto pris = server.GetPRIs();
            for (int i = 0; i < pris.Count(); ++i) if (PriWrapper p = pris.Get(i); !p.IsNull()) prisBeforeGhost_.push_back(p.memory_address);
            server.SpawnCar(me.GetLoadoutBody(), "Demo");
            ghostPending_ = true;
            return;
        }
    }
    // The look loads in the background and a reset can restore it, so keep checking.
    if (NowSec() < nextGhostLook_) return;
    nextGhostLook_ = NowSec() + 0.2;
    GhostLook::MakeGlass(*gameWrapper, ghost);
    // Solid to nothing: measured in game, a car driven straight at it passes through without losing speed.
    // (SetbCollidesWithVehicles does not do that, and SetbCollideActors(0) makes the car ignore SetLocation.)
    PrimitiveComponentWrapper body = ghost.GetCollisionComponent();
    if (!body.IsNull()) body.SetBlockRigidBody2(0);
}

void TitanTrainer::PoseGhost() {
    CarWrapper ghost = FindCar(ghost_);
    if (ghost.IsNull()) return;
    const float t = phase_ == Phase::Attempt || phase_ == Phase::Result ? attemptTick_ * DashCoach::kTickSec : 0.0f;
    PosePlayback(ghost, t, phase_ == Phase::Attempt ? 1.0f : 0.0f, kGhostAhead, Current().mirrored ? -kGhostLane : kGhostLane); // away from where the player drifts
}
