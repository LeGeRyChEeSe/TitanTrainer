#include <windows.h>

#include "TitanTrainer.h"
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

} // namespace

void TitanTrainer::onLoad() {
    drillsDir_ = (gameWrapper->GetDataFolder() / "TitanTrainer" / "drills").string();
    std::error_code ec;
    fs::create_directories(drillsDir_, ec); // also holds the progress and the car picture, one level up
    CarPhoto::Load(gameWrapper->GetDataFolder() / "TitanTrainer" / "car.bin");
    LoadProgress();
    LoadDrills();
    RegisterCommands();
    RegisterKeys();
    RestoreSettings();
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

    gameWrapper->HookEvent("Function TAGame.GameEvent_Soccar_TA.Destroyed", [this](std::string) {
        if (running_) Stop("Left Free Play.");
    });

    cvarManager->log("TitanTrainer v" TITAN_TRAINER_VERSION ": " + loadReport_);
}

void TitanTrainer::onUnload() {
    if (running_) Stop();
    RemoveGhost();
    if (gameMenuBlocked_) GameMenu::Block(*gameWrapper, false);
    if (CarWrapper car = FindCar(photoCar_); !car.IsNull()) car.SetHidden2(0);
    CarPhoto::Shutdown();
}

void TitanTrainer::RegisterCommands() {
    auto cvar = [this](const char* name, const char* def, const char* desc, float lo, float hi, auto apply) {
        auto c = cvarManager->registerCvar(name, def, desc, true, true, lo, true, hi);
        c.addOnValueChanged([apply](std::string, CVarWrapper v) { apply(v); });
        apply(c);
    };
    cvar("tt_speed", "0.35", "Practice game speed", kMinSpeed, 1.0f, [this](CVarWrapper v) {
        practiceSpeed_ = std::clamp(v.getFloatValue(), kMinSpeed, 1.0f);
        if (running_ && (phase_ == Phase::Attempt || phase_ == Phase::Ready)) SetGameSpeed(practiceSpeed_);
    });
    cvar("tt_autospeed", "1", "Adapt practice speed to your results", 0, 1, [this](CVarWrapper v) { autoSpeed_ = v.getBoolValue(); });
    cvar("tt_ghost", "1", "Show the ghost car", 0, 1, [this](CVarWrapper v) { showGhost_ = v.getBoolValue(); });
    cvar("tt_inputs", "1", "Show the stick and buttons panel", 0, 1, [this](CVarWrapper v) { showInputs_ = v.getBoolValue(); });

    cvar("tt_menubutton", "1", "Show the TitanTrainer button in the main menu", 0, 1, [this](CVarWrapper v) { homeWanted_ = v.getBoolValue(); });

    auto buttons = cvarManager->registerCvar("tt_buttons", "auto", "Controller buttons shown: auto, playstation, xbox");
    auto setButtons = [this](CVarWrapper v) {
        const std::string s = v.getStringValue();
        padStyle_ = s == "playstation" ? 1 : s == "xbox" ? 2 : 0;
        nextPadCheck_ = 0.0;
    };
    buttons.addOnValueChanged([setButtons](std::string, CVarWrapper v) { setButtons(v); });
    setButtons(buttons);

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
    cmd("tt_slower", "Practice speed -0.10x", [this](std::vector<std::string>) { ChangeSpeed(-0.10f); });
    cmd("tt_faster", "Practice speed +0.10x", [this](std::vector<std::string>) { ChangeSpeed(0.10f); });
    cmd("tt_mirror", "Switch between leaning right and left", [this](std::vector<std::string>) { ToggleMirror(); });
    cmd("tt_menu", "Open or close the TitanTrainer window", [this](std::vector<std::string>) {
        ToggleMenu();
    });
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
    for (std::string line; std::getline(in, line);) { // tt_name "value" //description
        if (line.rfind("tt_", 0) != 0) continue;
        const size_t space = line.find(' '), open = line.find('"'), close = open == std::string::npos ? open : line.find('"', open + 1);
        if (close == std::string::npos || space > open) continue;
        if (CVarWrapper c = cvarManager->getCvar(line.substr(0, space)); !c.IsNull()) c.setValue(line.substr(open + 1, close - open - 1));
    }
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
        if (TitanTrainerData::LoadDrill(text, d, err)) loaded.push_back(std::move(d));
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
        if (TitanTrainerData::LoadDrillFromFile(p.string(), d, err)) {
            if (std::none_of(loaded.begin(), loaded.end(), [&](const Drill& have) { return have.id == d.id; })) loaded.push_back(std::move(d));
        }
        else {
            ++bad;
            cvarManager->log("TitanTrainer: skipped " + p.filename().string() + ": " + err);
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
    std::string id;
    for (float v; in >> id >> v;) best_[id] = std::clamp(v, 0.0f, 1.0f);
}

void TitanTrainer::SaveProgress() {
    std::ofstream out(gameWrapper->GetDataFolder() / "TitanTrainer" / "progress.txt");
    for (const auto& [id, v] : best_) out << id << ' ' << v << '\n';
}

float TitanTrainer::BestSpeed(const std::string& id) const {
    const auto it = best_.find(id);
    return it == best_.end() ? 0.0f : it->second;
}

// ---------------------------------------------------------------------------
// ImGui window: BakkesMod only calls Render() while it is open, so it stays open for the HUD too
// ---------------------------------------------------------------------------

void TitanTrainer::ToggleMenu() {
    TakeNav(); // forget anything pressed before
    menuKeyArmed_ = false;
    listOpen_ = false;
    menuVisible_ = !menuVisible_;
    if (menuVisible_) menuSelected_ = selected_;
}

void TitanTrainer::SyncWindow() {
    const bool wanted = running_ || menuVisible_ || home_;
    if (wanted == windowOpen_ || NowSec() < nextToggle_) return;
    nextToggle_ = NowSec() + 0.3;
    toggleExpected_ = true;
    cvarManager->executeCommand("togglemenu " + GetMenuName(), false);
}

// Asked for once: BakkesMod queues a font again each time it is asked for while still loading, and enough of
// them crash the game's rendering.
void TitanTrainer::RequestFonts() {
    const float scale = std::clamp(gameWrapper->GetScreenSize().Y / 1080.0f, 0.7f, 2.2f);
    GuiManagerWrapper gui = gameWrapper->GetGUIManager();
    std::set<std::string> asked; // on a small screen two sizes can round to the same font
    for (float px : Ui::kTextSizes) {
        const int size = static_cast<int>(std::lround(px * scale));
        fontNames_.push_back("TitanTrainer" + std::to_string(size));
        if (asked.insert(fontNames_.back()).second) gui.LoadFont(fontNames_.back(), "Roboto-Medium.ttf", size);
    }
}

// Render thread. The fonts are used only once all of them are there: each one that arrives rebuilds the others.
void TitanTrainer::UseFonts() {
    if (fontsReady_ || fontNames_.empty()) return;
    GuiManagerWrapper gui = gameWrapper->GetGUIManager();
    std::vector<ImFont*> fonts;
    for (const std::string& name : fontNames_) {
        ImFont* f = gui.GetFont(name);
        if (!f || !f->IsLoaded()) return;
        fonts.push_back(f);
    }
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
    selected_ = std::clamp(index, 0, static_cast<int>(library_.size()) - 1);
    mirrored_ = TitanTrainerData::MirrorDrill(library_[selected_]);
    running_ = true;
    listOpen_ = false;
    attempts_ = streak_ = failStreak_ = bestChain_ = 0;
    SetProgress("");
    lastFrame_ = NowSec();
    lastCar_ = 0;
    StartDemo();
}

void TitanTrainer::OpenFreeplay(int then) {
    if (gameWrapper->IsInOnlineGame() || gameWrapper->IsInFreeplay()) return;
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
    if (!inFreeplay_ || gameWrapper->GetLocalCar().IsNull()) { afterLoadingAt_ = 0.0; return; }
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
    demoTime_ = 0.0f;
    demoNextStep_ = demoShownStep_ = 0;
    demoPaused_ = false;
    blockJumpUntilRelease_ = true;
    coach_.reset({});
    demoError_.clear();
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
    coach_.reset(std::move(plan));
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

void TitanTrainer::DemoContinue() {
    if (running_ && phase_ == Phase::Demo) { demoPaused_ = false; demoError_.clear(); }
}

void TitanTrainer::ChangeSpeed(float delta) {
    const float v = std::clamp(std::round((practiceSpeed_ + delta) * 20.0f) / 20.0f, kMinSpeed, 1.0f);
    cvarManager->getCvar("tt_speed").setValue(v);
}

void TitanTrainer::ToggleMirror() {
    mirror_ = !mirror_;
    if (running_) Restart();
}

// ---------------------------------------------------------------------------
// Per rendered frame
// ---------------------------------------------------------------------------

void TitanTrainer::OnFrame() {
    inFreeplay_ = gameWrapper->IsInFreeplay();
    if (running_ && !inFreeplay_) Stop("Left Free Play.");
    if (!inFreeplay_) { photoBody_ = -1; photoTries_ = 0; }
    if (!inFreeplay_) heldBall_.set = heldCar_.set = false;
    AfterLoading();
    UpdateGameMenu();
    SyncWindow();
    UpdateNav();
    UpdateHud();
    if (!running_) return;
    LimitFrameRate();
    const double now = NowSec();
    lastFrame_ = now;
    if (gameWrapper->IsPaused()) return;

    PollButtons();
    if (!running_) return;
    if (phase_ == Phase::Result && now >= resultUntil_ && !UiOpen()) StartPractice();
    ManageGhost();
}

// The guided demo stops at each key moment until the player makes the right move.
void TitanTrainer::TryDemoAction(const ControllerInput& in, bool jumpEdge) {
    const auto& d = Current();
    if (!demoPaused_ || UiOpen() || !d.isLesson()) return;
    const auto& step = d.steps[demoShownStep_];
    auto wrong = [this](std::string text) { demoError_ = std::move(text); demoErrorUntil_ = NowSec() + 2.5; };

    if (step.action == "lean") {
        const float want = d.mirrored ? -1.0f : 1.0f;
        const float side = std::fabs(in.Roll) > 0.3f ? in.Roll : in.Handbrake ? (std::fabs(in.DodgeStrafe) > 0.3f ? in.DodgeStrafe : in.Steer) : 0.0f;
        if (side * want > 0.4f) DemoContinue();
        else if (side * want < -0.4f) wrong(Lang::Tr(Lang::Str::DemoWrongLean, Lang::DirText(want > 0 ? DashCoach::Dir::R : DashCoach::Dir::L)));
    } else if (jumpEdge) {
        const auto want = DashCoach::DirFromCode(step.dir), got = DashCoach::DirMeant(in.DodgeForward, in.DodgeStrafe, want);
        if (step.action != "dash" || got == want) DemoContinue();
        else wrong(Lang::Tr(Lang::Str::DemoWrongDir, Lang::DirText(want), Lang::DirText(got)));
    }
}

// Presses noted by OnKey (Input.cpp).
void TitanTrainer::PollButtons() {
    bool hit[4];
    for (int i = 0; i < 4; ++i) { hit[i] = lessonHit_[i] && !UiOpen(); lessonHit_[i] = false; }
    if (hit[0]) { TakeNav(); menuKeyArmed_ = false; listCursor_ = selected_; listOpen_ = true; }
    else if (hit[1]) { phase_ == Phase::Demo ? StartPractice() : StartDemo(); }
    else if (hit[2]) { phase_ == Phase::Demo ? StartDemo() : ChangeSpeed(-0.10f); }
    else if (hit[3]) { phase_ == Phase::Demo ? DemoContinue() : ChangeSpeed(0.10f); }
}

void TitanTrainer::AdvanceDemo(float dt) {
    const auto& d = Current();
    if (!demoPaused_ && !UiOpen()) {
        // Titan clips are watched at half speed without pauses; lessons are slowed around the dashes.
        demoTime_ += dt * DemoRate();
        if (demoNextStep_ < static_cast<int>(d.steps.size()) && demoTime_ >= d.steps[demoNextStep_].time) {
            demoShownStep_ = demoNextStep_++;
            if (d.isLesson()) {
                demoTime_ = d.steps[demoShownStep_].time;
                demoPaused_ = true;
            }
        }
        if (demoTime_ >= d.duration) {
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
    if (f.set && !a.IsNull()) { a.SetVelocity(f.speed); a.SetAngularVelocity(f.spin, false); }
    f.set = false;
}

void TitanTrainer::OnVehicleInput(CarWrapper car, ControllerInput& input) {
    if (!gameWrapper->IsInFreeplay()) return;
    CarWrapper mine = gameWrapper->GetLocalCar();
    if (mine.IsNull() || mine.memory_address != car.memory_address) return; // the demo car has inputs too
    if (UiOpen()) {
        ReadStick(input.DodgeStrafe, input.DodgeForward);
        input = ControllerInput{};
        holdButtons_ = true;
        holdThrottle_ = false; // only for a trigger that closes the menu: the others may already be driving again
        for (Action a : { Action::Accept, Action::Back }) holdThrottle_ |= KeyOf(a, true).find("Trigger") != std::string::npos;
        // BakkesMod shortcuts on the D-pad ("ballontop", "rebound_shoot"...) and the reset button cannot be blocked,
        // so the ball and the car are held in place instead. During a lesson the car is already placed by the lesson.
        if (ServerWrapper game = gameWrapper->GetCurrentGameState(); !game.IsNull()) Hold(heldBall_, ActorWrapper(game.GetBall().memory_address));
        if (running_) heldCar_.set = false;
        else Hold(heldCar_, ActorWrapper(car.memory_address));
    } else {
        stickNav_ = -1;
        stickArmed_ = false;
        if (heldBall_.set) if (ServerWrapper game = gameWrapper->GetCurrentGameState(); !game.IsNull()) Release(heldBall_, ActorWrapper(game.GetBall().memory_address));
        if (running_) heldCar_.set = false; // a lesson just started
        else if (heldCar_.set) Release(heldCar_, ActorWrapper(car.memory_address));
        if (holdButtons_) { // the button that closed the menu must not make the car jump
            holdButtons_ = input.Jump || input.Handbrake || input.ActivateBoost;
            input.Jump = input.Jumped = input.Handbrake = input.ActivateBoost = input.HoldingBoost = 0;
        }
        if (holdThrottle_) {
            holdThrottle_ = std::fabs(input.Throttle) > 0.05f;
            input.Throttle = 0.0f;
        }
    }
    if (running_) OnPhysicsTick(car, input);
}

void TitanTrainer::OnPhysicsTick(CarWrapper car, ControllerInput& input) {
    const Drill& d = Current();
    live_ = input;
    const Rotator rot = car.GetRotation();
    livePitch_ = rot.Pitch * kRotToDeg;
    liveRoll_ = rot.Roll * kRotToDeg;
    liveContacts_ = car.GetNumWheelContacts();
    const Vector vel = car.GetVelocity();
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
        input = ControllerInput{};
        AdvanceDemo(DashCoach::kTickSec);
        if (phase_ == Phase::Demo) PosePlayback(car, demoTime_, demoPaused_ || UiOpen() ? 0.0f : DemoRate(), 0.0f, 0.0f);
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
        }
        return;
    }

    if (phase_ == Phase::Attempt) {
        ++attemptTick_;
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
        t.stickSide = input.DodgeStrafe;
        coach_.update(t);
        // Nothing attempted for 3 s of game time: start over rather than drive into the wall.
        if (coach_.finished || (coach_.jumps == 0 && attemptTick_ > 360)) FinishAttempt();
    }
}

void TitanTrainer::FinishAttempt() {
    if (coach_.jumps == 0) { StartPractice(); return; }
    phase_ = Phase::Result;
    resultUntil_ = NowSec() + (coach_.succeeded() ? 2.0 : 3.5); // misses take longer to read
    ++attempts_;
    bestChain_ = std::max(bestChain_, coach_.goodDashes());
    SetProgress("");
    cvarManager->log("TitanTrainer: " + Current().name + (Current().mirrored ? " (mirrored) " : " ") + SpeedText(practiceSpeed_) + ": " +
                     std::to_string(coach_.goodDashes()) + "/" + std::to_string(coach_.plan.size()) + " " + coach_.message);
    if (coach_.succeeded()) {
        if (practiceSpeed_ > BestSpeed(Current().id) + 0.001f) {
            { std::lock_guard<std::mutex> lock(uiMutex_); best_[Current().id] = practiceSpeed_; }
            SaveProgress();
        }
        ++streak_;
        failStreak_ = 0;
        if (streak_ >= 3) {
            if (practiceSpeed_ >= 0.99f) SetProgress(Lang::Tr(Lang::Str::FullSpeed));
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
            if (!ghost_) return;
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
    PosePlayback(ghost, t, phase_ == Phase::Attempt ? 1.0f : 0.0f, kGhostAhead, kGhostLane);
}
