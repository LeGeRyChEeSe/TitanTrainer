#pragma once

#include "bakkesmod/plugin/bakkesmodplugin.h"
#include "bakkesmod/plugin/pluginwindow.h"
#include "bakkesmod/plugin/PluginSettingsWindow.h"

#include "CarPhoto.h"
#include "DashCoach.h"
#include "DrillData.h"
#include "Lang.h"
#include "Look.h"

#include <chrono>
#include <cmath>
#include "imgui.h"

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
enum class Action { Lessons, Switch, Left, Right, NavUp, NavDown, NavLeft, NavRight, Accept, Back, PrevTab, NextTab, MenuLook, MenuKeys, MenuLang, MenuNews, Warnings, Hide, Usual, Smaller, Bigger, Home, Count };
constexpr int kActionCount = static_cast<int>(Action::Count);

// Name of a key or button for the player, on their own controller.
inline double Now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
std::string KeyLabel(const std::string& key, bool playStation);
std::string ActionLabel(int action); // an Action, or TitanTrainer::kMenuShortcut

// Translated name and description of a drill (its JSON text when it is not a built-in one).
std::string LessonName(const TitanTrainerData::Drill& d);
std::string LessonSummary(const TitanTrainerData::Drill& d);

// Everything the HUD shows, rebuilt on the game thread each frame and drawn on the render thread.
struct HudState {
    bool menuHint = false; // Free Play without a lesson: only the menu shortcut
    enum class Tone { Info, Neutral, Wait, Go, Good, Bad };
    enum class TileState { Idle, Current, Good, Partial, Bad }; // Partial: done, without the powerslide
    enum class Icon { None, Jump, Lean, Steer, Dash };
    struct Tile { Icon icon; DashCoach::Dir dir; TileState state; }; // Lean, Steer: dir is L or R
    struct Pad { float x = 0, y = 0; bool jump = false, slide = false, gas = false, roll = false; };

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
    float leanSide = 0;        // 1 right, -1 left, 0: nothing to aim for
    float leanMin = 0, leanMax = 0; // the right lean, degrees towards that side
    float leanEnd = 0;         // where the lean will be on landing if the roll key is released now
    bool leanGauge = false;    // show it with the instructions
    struct { std::string jump, slide, gas, roll; } keys; // what the player has chosen in the game for each move
    bool yourMove = false;     // guided demo waiting for the player
    bool ghostVisible = false;
    float ghostX = 0, ghostY = 0; // label above the demo car, screen pixels
    bool showInputs = true, hasTarget = false, hasYou = false;
    Pad target, you;
    bool listOpen = false;
    bool shared[4] = {};       // lesson actions whose key also drives, same order as Action
    std::string conflict;
};

// Where the player holds the stick, to the side. While free air roll is held the game leaves DodgeStrafe at 0
// (measured, every direction): the same button as powerslide by default, so held in every chain. Steer still has it.
inline float StickSide(const ControllerInput& in) { return std::fabs(in.DodgeStrafe) > std::fabs(in.Steer) ? in.DodgeStrafe : in.Steer; }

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
    // Same order as Action::NavUp... Those after the tabs are shortcuts (QuickKey): the buttons at the top of the
    // menu, then what the display page does most. The page decides which ones count.
    enum class Nav { Up, Down, Left, Right, Accept, Back, PrevTab, NextTab, MenuLook, MenuKeys, MenuLang, MenuNews, Warnings, Hide, Usual, Smaller, Bigger };
    static constexpr int kNavCount = 8;
    static constexpr Nav kQuick[] = { Nav::MenuLook, Nav::MenuKeys, Nav::MenuLang, Nav::MenuNews, Nav::Warnings, Nav::Hide, Nav::Usual, Nav::Smaller, Nav::Bigger };
    // Where the ball and the car were when the menu opened (OnVehicleInput)
    struct Frozen { Vector at{}, speed{}, spin{}; Rotator rot{}; bool set = false; };
    static void Hold(Frozen& f, ActorWrapper a);
    static void Release(Frozen& f, ActorWrapper a);
    Frozen heldBall_, heldCar_;
    int heldBallCam_ = -1; // the same for the camera that follows the ball: 0 or 1, -1 while the menu is closed
    bool UiOpen() const { return menuVisible_ || listOpen_; }
    void OnKey(void* params);
    bool MenuKeyReleased();
    bool UiCloseKeyDown() const;
    void UpdateNav();
    void PushNav(Nav n);
    std::string QuickKey(Nav n, bool pad) const;
    void ReadQuickKeys();
    void DetectPad();
    std::vector<Nav> TakeNav();
    void ReadStick(float x, float y);
    void OpenFreeplay(int then = kThenMenu);
    void AfterLoading();

    // Main menu: a button under the game's own list, and the game's menu kept still while ours is open
    void UpdateGameMenu();
    void DrawHomeButton();
    void DrawMenuHint();
    bool MouseOnHomeButton() const;

    // Keys and buttons (Input.cpp). The one that opens the menu is a BakkesMod bind, the others are cvars.
    static constexpr int kMenuShortcut = -1; // instead of an Action
    void RegisterKeys();
    std::string KeyOf(Action a, bool pad) const;
    bool UiKeyPressed(Action a, bool repeat) const;
    bool UsedInMenu(const std::string& key, bool pad) const;
    void SetKey(int action, bool pad, int key);
    void ResetKeys();
    void OnBindKey(const std::string& key);
    void ApplyBind(int target, const std::string& key);
    void RemoveBinds(bool pad);
    void RefreshBinds();
    void DefaultShortcut();
    void RefreshGameKeys();
    std::string LeanKeys(DashCoach::Dir side, bool brief = false) const;
    std::string StickKeys(DashCoach::Dir d) const;
    std::string WithKeys(std::string text) const;
    void DrawBindSettings();
    void StartCapture(int target, bool pad);
    void ReadCapturedKey();
    std::string Conflict(int target, bool pad) const; // what the game does with this key while driving, empty when nothing
    void FixConflict(int target, bool pad);
    void AdvanceDemo(float dt);
    float DemoRate() const { return Current().isLesson() ? demoSpeed_ : replaySpeed_; }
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
    enum class Page { Packs, Clips, Lessons, Lesson, Keys, Look, Layout }; // Packs and Clips are the two tabs
    struct Pack { std::string id, name, summary; std::vector<int> drills; };
    std::vector<Pack> Packs() const; // in the order of the lessons
    void OpenPage(Page page);
    void StepLesson(int by); // to the next or previous one of its pack
    void DrawPacks(float width);
    void DrawTabs(float width);
    void OpenTab(bool clips);
    void DrawPackLessons(float width);
    void DrawLessonPage(Actions& todo, ImVec2 size);
    void DrawLessonDetails(Actions& todo, float width);
    void DrawNews();
    void DrawKeysPage(Actions& todo, float width);
    void DrawLookPage(Actions& todo, float width);
    void DrawLayout(Actions& todo); // Page::Layout: the menu makes room for the things to move
    ImVec2 Place(Ui::Element e, ImVec2 size, ImVec2 usual, float ax, float ay);
    bool Shown(Ui::Element e) const { return placing_ || look_.at(e).shown; }
    void SaveLook(Actions& todo);
    void DrawLanguages(Actions& todo, ImVec2 a, bool onButton); // the list under its button
    void OpenLanguages(bool open);
    void ChooseLanguage(Actions& todo);
    void ToggleMenu();
    bool InMatch() const;
    bool LessonMap() const;
    void SyncWindow();
    void RegisterLook();
    void RequestFonts();
    void UseFonts();

    void LoadProgress();
    void SaveProgress();
    float BestSpeed(const std::string& id) const;

    // Library
    std::filesystem::path drillsDir_;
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
    int demoSlideHeld_ = 0, demoSlideSpan_ = 0; // ticks since the last dash of the demo
    std::vector<int> demoSlideMissed_;          // steps
    void JudgeDemoSlide(int step, bool atPress);
    int attemptTick_ = 0;
    std::string demoError_;       // shown after a wrong input in the guided demo
    bool demoDone_ = false;       // the guided demo is over, and something was missing: wait for a key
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
    // A message about something missed stays until a key is pressed, but not one pressed in the heat of the dash.
    void WaitForKey();
    bool Waiting() const { return waitKey_ && ((phase_ == Phase::Demo && demoDone_) || phase_ == Phase::Result); }
    bool waitKey_ = false, keyPressed_ = false;
    // After a miss (tt_miss): restart as soon as it happens, show the message for a moment, or until a key is pressed
    enum class Miss { Restart, Message, Key };
    Miss miss_ = Miss::Key;
    double waitKeySince_ = 0.0;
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
    float attemptSpeed_ = 0.35f; // the slowest the current attempt has been: that is what it is worth
    float replaySpeed_ = 0.5f; // Titan clips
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
    std::atomic<bool> conflictsShown_{ true };              // tt_conflicts
    std::atomic<bool> newsUnseen_{ false };                 // just updated: opening the menu shows what is new first (tt_news_seen)
    bool newsOpen_ = false;                                 // a small window of its own, in place of the menu until it is closed
    int newsTab_ = 0;                                       // 0: what is new, 1: ideas
    std::atomic<bool> homeWanted_{ true };                  // tt_menubutton
    double homeSince_ = 0.0;                  // since when the main menu is in front, 0 if it is not
    bool atRoot_ = false;
    double nextRootCheck_ = 0.0;
    bool gameMenuBlocked_ = false;
    bool gameMenuUnder_ = false; // one was already open when ours came
    double blockAt_ = 0.0, unblockBy_ = 0.0;
    std::set<int> padDown_;                   // controller buttons held, as the game sees them
    static constexpr int kThenNothing = -1, kThenMenu = -2;
    int afterLoading_ = kThenNothing;         // what to do once in Free Play: open the menu, or start this lesson
    double afterLoadingAt_ = 0.0, afterLoadingBy_ = 0.0;
    double nextToggle_ = 0.0;
    int menuSelected_ = 0;
    Page page_ = Page::Packs, pageBefore_ = Page::Packs; // pageBefore_: where the keys or display page was opened from
    int menuFrame_ = -10; // ImGui frame the menu was last drawn in
    float uiScale_ = 1.0f, menuScale_ = 1.0f; // menuScale_: with the size the player chose for the menu
    std::atomic<bool> keepPage_{ false };     // the window comes back by itself: stay on the same page
    ImVec2 menuPos_{};
    bool langOpen_ = false;
    int langCursor_ = 0;
    Ui::Look look_;                           // guarded by uiMutex_
    bool lookChanged_ = false;                // to save once the mouse is released
    double lookSavedAt_ = 0.0;                // to write to the settings file a moment later
    bool savingLook_ = false;                 // game thread
    bool placing_ = false;                    // while drawing Page::Layout
    struct Placed { ImVec2 a, b, raw; bool on = false; }; // raw: before being kept on the screen
    Placed placed_[Ui::kElements];
    Ui::Element layoutPick_ = Ui::Element::Coach;
    bool layoutPanel_ = false;                // the directions go through the panel instead of moving the element
    bool fontsReady_ = false;
    std::vector<std::string> fontNames_; // the ones to use, guarded by uiMutex_
    std::set<std::string> fontsAsked_;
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
    int quickHeld_ = -1;                      // Nav::Smaller or Bigger while its button is down, -1 for none
    double quickRepeatAt_ = 0.0;
    std::atomic<bool> menuKeyArmed_{ false };
    double menuOpenedAt_ = 0.0; // game thread
    bool holdThrottle_ = false;               // the same for the triggers
    int holdButtons_ = 0;                     // after closing: ignore each button until it is released (kHold...)
    enum class Capture { None, Keyboard, Pad };
    std::atomic<Capture> capture_{ Capture::None };
    int captureFrame_ = 0;                    // ImGui frame it was chosen in
    bool unloading_ = false;                  // guarded by uiMutex_: nothing may be drawn, it would start threads again
    std::atomic<double> captureSeen_{ 0.0 };  // last time the settings page was drawn
    std::atomic<int> captureFor_{ kMenuShortcut }; // what the captured key is for: kMenuShortcut or an Action
    std::string bindKeyboard_, bindPad_, bindPending_, bindUsedBy_; // guarded by uiMutex_
    int bindPendingFor_ = kMenuShortcut;                            // guarded by uiMutex_
    std::map<std::string, std::string> gameKeys_; // driving key -> what the game does with it, guarded by uiMutex_
    // The driving keys of the game, [0] keyboard and mouse, [1] controller. Game thread only.
    enum Drive { DriveJump, DriveGas, DriveSlide, DriveRollLeft, DriveRollRight, DriveFreeRoll, DriveLeft, DriveRight, DriveForward, DriveBack, kDriveCount };
    std::string drive_[2][kDriveCount];
    bool wasPaused_ = false;                  // the player may have changed them in the pause menu
    bool leanDirect_ = false;                 // last leaned with a dedicated air roll key, not free air roll + stick
    std::atomic<bool> bindsKnown_{ false };
    std::atomic<int> keys_[kActionCount][2];  // [action][0 keyboard and mouse, 1 controller]: index in Keys(), -1 for none
    bool lessonHit_[4] = {};                  // lesson actions pressed since the last frame, same order as Action
    bool prevJumpInput_ = false;
    bool blockJumpUntilRelease_ = false;
    ControllerInput live_{};
    int liveContacts_ = 4;
    float livePitch_ = 0.0f;
    float liveRoll_ = 0.0f;
    float landingRoll_ = 0.0f; // expected on landing if the roll key is released now
    float liveSpeed_ = 0.0f;
};
