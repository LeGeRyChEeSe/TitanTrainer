#pragma once

#include "bakkesmod/plugin/bakkesmodplugin.h"
#include "bakkesmod/plugin/pluginwindow.h"
#include "bakkesmod/plugin/PluginSettingsWindow.h"

#include "CarPhoto.h"
#include "DashCoach.h"
#include "DrillData.h"
#include "Lang.h"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "version.h"
#define TITAN_TRAINER_REPO "LeGeRyChEeSe/TitanTrainer"

enum class Phase {
    Demo,     // the car is posed along the recording, pausing at each key moment
    Ready,    // practice: car held at the start until the player accelerates
    Attempt,  // practice: player drives with real physics, coach is watching
    Result    // practice: feedback stays up for a moment, then back to Ready
};


// Everything the player can put on another key or button (Input.cpp: kActions, same order).
enum class Action { Lessons, Switch, Left, Right, NavUp, NavDown, NavLeft, NavRight, Accept, Back, Home, Count };
constexpr int kActionCount = static_cast<int>(Action::Count);

// Name of a key or button for the player, on their own controller.
std::string KeyLabel(const std::string& key, bool playStation);

// Translated name and description of a drill (its JSON text when it is not a built-in one).
std::string LessonName(const TitanTrainerData::Drill& d);
std::string LessonSummary(const TitanTrainerData::Drill& d);

// Everything the HUD shows, rebuilt on the game thread each frame and drawn on the render thread.
struct HudState {
    enum class Tone { Info, Neutral, Wait, Go, Good, Bad };
    enum class TileState { Idle, Current, Good, Bad };
    enum class Icon { None, Jump, Lean, Dash };
    struct Tile { Icon icon; DashCoach::Dir dir; TileState state; }; // Lean: dir is L or R
    struct Pad { float x = 0, y = 0; bool jump = false, slide = false, gas = false; };

    bool visible = false;
    Phase phase = Phase::Demo;
    bool lesson = true;
    int number = 1;
    std::string name;
    std::vector<Tile> tiles;
    Tone tone = Tone::Neutral;
    Icon icon = Icon::None;
    DashCoach::Dir dir = DashCoach::Dir::None;
    std::string title, detail, note;
    float carSpeed = 0, gameSpeed = 1;
    int streak = 0;
    float roll = 0, pitch = 0; // degrees
    int contacts = 4;
    float targetRoll = 0;      // 0: no target line
    bool yourMove = false;     // guided demo waiting for the player
    bool ghostVisible = false;
    float ghostX = 0, ghostY = 0; // label above the demo car, screen pixels
    bool showInputs = true, hasTarget = false, hasYou = false;
    Pad target, you;
    bool listOpen = false;
};

class TitanTrainer : public BakkesMod::Plugin::BakkesModPlugin,
                     public BakkesMod::Plugin::PluginWindow,
                     public BakkesMod::Plugin::PluginSettingsWindow {
public:
    void onLoad() override;
    void onUnload() override;

    void Render() override;
    std::string GetMenuName() override;
    std::string GetMenuTitle() override;
    void SetImGuiContext(uintptr_t ctx) override;
    bool ShouldBlockInput() override;
    bool IsActiveOverlay() override;
    void OnOpen() override;
    void OnClose() override;
    std::string GetPluginName() override;
    void RenderSettings() override;

private:
    // Session control
    void RegisterCommands();
    void RestoreSettings();
    void LoadDrills();
    void Start(int index);
    void Stop(const std::string& why = "");
    void SetProgress(const std::string& text);
    void StartDemo();
    void StartPractice();
    void Restart();
    void SelectRelative(int delta);
    void DemoContinue();
    void ChangeSpeed(float delta);
    void ToggleMirror();
    void SetLanguage(const std::string& code);
    const TitanTrainerData::Drill& Current() const;

    // Per rendered frame (real time) and per physics tick (game time)
    void OnFrame();
    void OnVehicleInput(CarWrapper car, ControllerInput& input);
    void OnPhysicsTick(CarWrapper car, ControllerInput& input);
    void PollButtons();

    // Menu navigation (Input.cpp). While the menu or the lesson list is open, nothing reaches the car or the ball.
    enum class Nav { Up, Down, Left, Right, Accept, Back };
    // Where the ball and the car were when the menu opened (OnVehicleInput)
    struct Frozen { Vector at{}, speed{}, spin{}; Rotator rot{}; bool set = false; };
    static void Hold(Frozen& f, ActorWrapper a);
    static void Release(Frozen& f, ActorWrapper a);
    Frozen heldBall_, heldCar_;
    bool UiOpen() const { return menuVisible_ || listOpen_; }
    void OnKey(void* params);
    bool MenuKeyReleased();
    bool UiCloseKeyDown() const;
    void UpdateNav();
    void PushNav(Nav n);
    void DetectPad();
    std::vector<Nav> TakeNav();
    void ReadStick(float x, float y);
    void OpenFreeplay(int then = kThenMenu);
    void AfterLoading();

    // Main menu: a button under the game's own list, and the game's menu kept still while ours is open
    void UpdateGameMenu();
    void DrawHomeButton();
    bool MouseOnHomeButton() const;

    // Keys and buttons (Input.cpp). The one that opens the menu is a BakkesMod bind, the others are cvars.
    static constexpr int kMenuShortcut = -1; // instead of an Action
    void RegisterKeys();
    std::string KeyOf(Action a, bool pad) const;
    bool UiKeyPressed(Action a, bool repeat) const;
    void SetKey(int action, bool pad, int key);
    void ResetKeys();
    void OnBindKey(const std::string& key);
    void ApplyBind(int target, const std::string& key);
    void RemoveBinds(bool pad);
    void RefreshBinds();
    void RefreshGameKeys();
    void DrawBindSettings();
    void AdvanceDemo(float dt);
    float DemoRate() const { return Current().isLesson() ? demoSpeed_ : 0.5f; }
    void TryDemoAction(const ControllerInput& input, bool jumpEdge);
    void FinishAttempt();

    // Game state helpers
    void SetGameSpeed(float speed);
    void LimitFrameRate();
    void PoseCar(CarWrapper car, const TitanTrainerData::DrillFrame& f, bool keepVelocity);
    void PosePlayback(CarWrapper car, float t, float rate, float ahead, float side);
    void ParkBall();

    // Demo car: a clone of the player's car that drives the recording beside them during practice
    void ManageGhost();
    void PoseGhost();
    void RemoveGhost();
    uintptr_t SpawnedCar(ServerWrapper server);
    void RemoveSpawnedBot(ServerWrapper server);
    CarWrapper FindCar(uintptr_t address);

    // Picture of the player's car for the lean icon (CarPhoto.h): once per Free Play session and per car body,
    // while the car waits on the start line. The car is hidden for a moment to tell it from the background.
    enum class Photo { Idle, WithCar, Hide, WithoutCar };
    void UpdatePhoto(CanvasWrapper& canvas);
    void TakePhoto();

    // HUD content, game thread (HudContent.cpp)
    void RenderCanvas(CanvasWrapper canvas);
    void UpdateHud();
    void FillDemoHud(HudState& h, const TitanTrainerData::Drill& d);
    void FillPracticeHud(HudState& h, const TitanTrainerData::Drill& d);

    // Drawing, render thread (TitanTrainerGUI.cpp). Actions are queued, then run on the game thread.
    using Actions = std::vector<std::function<void()>>;
    void DrawHud(const HudState& h);
    void DrawLessonPicker(Actions& todo);
    void DrawMenu(Actions& todo);
    void DrawLessonRow(Actions& todo, int i, float width);
    void DrawLessonDetails(Actions& todo, float width);
    void ToggleMenu();
    void SyncWindow();
    void RequestFonts();
    void UseFonts();

    void LoadProgress();
    void SaveProgress();
    float BestSpeed(const std::string& id) const;

    // Library
    std::string drillsDir_;
    std::vector<TitanTrainerData::Drill> library_;
    TitanTrainerData::Drill mirrored_;
    int selected_ = 0;
    bool mirror_ = false;
    std::string loadReport_;

    // Session
    bool running_ = false;
    Phase phase_ = Phase::Demo;
    float demoTime_ = 0.0f;
    float demoSpeed_ = 0.25f;
    bool demoPaused_ = false;
    int demoNextStep_ = 0;
    int demoShownStep_ = 0;
    int attemptTick_ = 0;
    std::string demoError_;       // shown after a wrong input in the guided demo
    double demoErrorUntil_ = 0.0;
    uintptr_t ghost_ = 0;
    std::vector<uintptr_t> carsBeforeGhost_;
    bool ghostPending_ = false;
    double nextGhostTry_ = 0.0;
    double nextGhostLook_ = 0.0;
    std::vector<uintptr_t> prisBeforeGhost_;
    float ghostX_ = 0.0f, ghostY_ = 0.0f;
    bool ghostOnScreen_ = false;
    float throttleHeld_ = 0.0f;
    double resultUntil_ = 0.0;
    DashCoach::Coach coach_;
    int attempts_ = 0;
    int streak_ = 0;
    int failStreak_ = 0;
    int bestChain_ = 0;
    std::mutex uiMutex_; // guards what the render thread reads: hud_, library_, loadReport_, progress_, best_
    HudState hud_;
    std::map<std::string, float> best_; // lesson id -> fastest game speed with a clean chain
    std::string progress_;

    // Settings (persisted as cvars)
    float practiceSpeed_ = 0.35f;
    bool autoSpeed_ = true;
    bool showGhost_ = true;
    bool showInputs_ = true;

    // Frame/time bookkeeping
    double lastFrame_ = 0.0;
    float appliedSpeed_ = 1.0f;
    uintptr_t lastCar_ = 0; // the car of the previous physics tick; a reset gives the player a new one

    std::atomic<Photo> photo_{ Photo::Idle };
    CarPhoto::Region photoArea_;              // written before photo_ changes, read by the render thread after
    std::atomic<int> photoResult_{ 0 };       // render thread's answer: 1 taken, -1 failed
    uintptr_t photoCar_ = 0;                  // hidden car
    int photoBody_ = -1, photoTries_ = 0;     // body already drawn in this session
    double photoStill_ = 0.0, photoAt_ = 0.0;
    Vector photoEye_{};

    // UI input
    std::atomic<bool> windowOpen_{ false };   // the ImGui window hosts both the HUD and the menu
    std::atomic<bool> menuVisible_{ false };
    std::atomic<bool> toggleExpected_{ false };
    std::atomic<bool> inFreeplay_{ false };
    std::atomic<bool> home_{ false };         // the main menu button is on screen
    std::atomic<bool> homeHovered_{ false };
    std::atomic<bool> homeWanted_{ true };                  // tt_menubutton
    double homeSince_ = 0.0;                  // since when the main menu is in front, 0 if it is not
    bool atRoot_ = false;
    double nextRootCheck_ = 0.0;
    bool gameMenuBlocked_ = false;
    double blockAt_ = 0.0, unblockBy_ = 0.0;
    std::set<int> padDown_;                   // controller buttons held, as the game sees them
    static constexpr int kThenNothing = -1, kThenMenu = -2;
    int afterLoading_ = kThenNothing;         // what to do once in Free Play: open the menu, or start this lesson
    double afterLoadingAt_ = 0.0, afterLoadingBy_ = 0.0;
    double nextToggle_ = 0.0;
    int menuSelected_ = 0;
    int menuFrame_ = -10; // ImGui frame the menu was last drawn in
    float uiScale_ = 1.0f;
    bool fontsReady_ = false;
    std::vector<std::string> fontNames_; // one per Ui::kTextSizes
    std::atomic<bool> listOpen_{ false };
    std::atomic<int> listCursor_{ 0 };
    std::mutex navMutex_;
    std::vector<Nav> nav_;                    // guarded by navMutex_: game thread -> render thread
    std::atomic<bool> usingPad_{ false };     // what the player touched last: decides which controls are shown
    std::atomic<bool> playStation_{ false };  // and which buttons a controller has
    std::atomic<int> padStyle_{ 0 };          // tt_buttons: 0 detect, 1 PlayStation, 2 Xbox
    bool gamePad_ = false;                    // the game's own flag, to notice when it changes
    uintptr_t lastController_ = 0;
    double nextPadCheck_ = 0.0;
    bool padHeld_[4] = {};                    // menu directions held, same order as Nav
    int stickNav_ = -1, navDir_ = -1;         // Nav held on the left stick / being repeated, -1 for none
    bool stickArmed_ = false;                 // the stick was centred since the menu opened
    double navRepeatAt_ = 0.0;
    std::atomic<bool> menuKeyArmed_{ false };
    bool holdThrottle_ = false;               // the same for the triggers
    bool holdButtons_ = false;                // after closing: ignore buttons until they are released
    enum class Capture { None, Keyboard, Pad };
    std::atomic<Capture> capture_{ Capture::None };
    std::atomic<double> captureSeen_{ 0.0 };  // last time the settings page was drawn
    std::atomic<int> captureFor_{ kMenuShortcut }; // what the captured key is for: kMenuShortcut or an Action
    std::string bindKeyboard_, bindPad_, bindPending_, bindUsedBy_; // guarded by uiMutex_
    int bindPendingFor_ = kMenuShortcut;                            // guarded by uiMutex_
    std::map<std::string, std::string> gameKeys_; // driving key -> what the game does with it, guarded by uiMutex_
    std::atomic<bool> bindsKnown_{ false };
    std::atomic<int> keys_[kActionCount][2];  // [action][0 keyboard and mouse, 1 controller]: index in Keys(), -1 for none
    bool lessonHit_[4] = {};                  // lesson actions pressed since the last frame, same order as Action
    bool prevJumpInput_ = false;
    bool blockJumpUntilRelease_ = false;
    ControllerInput live_{};
    int liveContacts_ = 4;
    float livePitch_ = 0.0f;
    float liveRoll_ = 0.0f;
    float liveSpeed_ = 0.0f;
};
