#pragma once

#include "bakkesmod/plugin/bakkesmodplugin.h"
#include "bakkesmod/plugin/pluginwindow.h"
#include "bakkesmod/plugin/PluginSettingsWindow.h"

#include "CarPhoto.h"
#include "DashCoach.h"
#include "DrillData.h"
#include "Lang.h"
#include "Look.h"
#include "Recording.h"
#include "Roadmap.h"
#include "Share.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include "imgui.h"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "version.h"
#include "Web.h"
#define TITAN_TRAINER_REPO "LeGeRyChEeSe/TitanTrainer"

enum class Phase {
    Demo,     // the car is posed along the recording, pausing at each key moment
    Ready,    // practice: car held at the start until the player accelerates
    Attempt,  // practice: player drives with real physics, coach is watching
    Result    // practice: feedback stays up for a moment, then back to Ready
};


// Everything the player can put on another key or button (Input.cpp: kActions, same order).
enum class Action { Lessons, Switch, Left, Right, NavUp, NavDown, NavLeft, NavRight, Accept, Back, PrevTab, NextTab, MenuLook, MenuKeys, MenuLang, MenuNews, MenuPeople, Warnings, Hide, Usual, Smaller, Bigger, ShowPlayer, MovePlayer, SeekFine, SeekFast, Home, Record, Count };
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
    struct { bool on = false; float seconds = 0; int tries = 1; std::string note; } rec;
    struct { bool on = false, video = false, moving = false; double at = 0; int from = 0, to = 0, count = 0; float rate = 1; std::string name; std::shared_ptr<const std::vector<int>> tries; } play;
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
    enum class Nav { Up, Down, Left, Right, Accept, Back, PrevTab, NextTab, MenuLook, MenuKeys, MenuLang, MenuNews, MenuPeople, Warnings, Hide, Usual, Smaller, Bigger, ShowPlayer, MovePlayer };
    static constexpr int kNavCount = 8;
    static constexpr Nav kQuick[] = { Nav::MenuLook, Nav::MenuKeys, Nav::MenuLang, Nav::MenuNews, Nav::MenuPeople, Nav::Warnings, Nav::Hide, Nav::Usual, Nav::Smaller, Nav::Bigger, Nav::ShowPlayer, Nav::MovePlayer };
    // Where the ball and the car were when the menu opened (OnVehicleInput)
    struct Frozen { Vector at{}, speed{}, spin{}; Rotator rot{}; bool set = false; };
    static void Hold(Frozen& f, ActorWrapper a);
    static void Release(Frozen& f, ActorWrapper a);
    Frozen heldBall_, heldCar_;
    int heldBallCam_ = -1; // the same for the camera that follows the ball: 0 or 1, -1 while the menu is closed
    bool UiOpen() const { return menuVisible_ || listOpen_ || playing_; }
    void CloseUi();
    void OnKey(void* params);
    std::set<int> swallowed_;                   // keys whose press the game did not see
    void ParkBinds(bool give = false);          // give: all of them back
    void RecoverBinds(bool last = false);
    std::string BindOf(const std::string& key) const;
    std::filesystem::path ParkFile() const { return takesDir_.parent_path() / "shortcuts.txt"; }
    std::map<std::string, std::string> parked_; // BakkesMod shortcuts put aside: key, command
    std::map<std::string, std::string> recovered_; // the same, from a session that ended badly
    std::filesystem::file_time_type parkedSince_{};
    std::string parkState_;
    double parkAgain_ = 0.0;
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
    int UiKeyDown(Action a) const;
    bool UsedInMenu(const std::string& key, bool pad) const;
    void SetKey(int action, bool pad, int key);
    void ResetKeys();
    void OnBindKey(const std::string& key);
    void ApplyBind(int target, const std::string& key);
    void RemoveBinds(bool pad);
    void RefreshBinds();
    void DefaultShortcut();
    void DefaultRecordKeys();
    void SwitchRecordMode(bool pad);
    int MenuKey() const; // of the keyboard, index in Keys()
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

    // Mechanics recorded by the player (Recorder.cpp)
    struct Saved { std::filesystem::path path; Rec::Take info; size_t bytes = 0; bool film = false; }; // without the samples; film: its moving picture is there
    void LoadTakes();
    void ToggleRecording();
    void StopRecording();
    void KeepLast();
    bool SaveTake(const std::vector<Rec::Sample>& samples);
    bool AddTake(Rec::Take& t, Lang::Str name);
    void Describe(Rec::Take& t);
    void StartFile();
    void WriteJournal();
    void RecoverTake();
    void MakeClip();
    static bool LoadTake(const std::filesystem::path& path, Rec::Take& out);
    void RenameTake(const std::filesystem::path& path, const std::string& name);
    void DeleteTake(const std::filesystem::path& path);
    void RecordTick(CarWrapper car, const ControllerInput& in);
    void ForgetLast();
    void PlayTake(const std::filesystem::path& path, int from = -1);
    void MoveEdge(bool end, int tick);
    void SeekFrame();
    static int BallCam(CarWrapper car);          // 1 ball, 0 car, -1 unknown
    static void SetBallCam(CarWrapper car, int on);
    void RecordButton();
    bool MenuKeyDown() const;
    // The key that records: pressed, or held. It can be the one that opens the menu, then always held: a short press opens the menu.
    bool RecordShared(bool pad) const;
    bool RecordHeld(bool pad) const { return recordHold_[pad] || RecordShared(pad); }
    bool RecordKeyDown(bool pad) const;
    static bool KeyDown(int key); // index in Keys(), keyboard and mouse
    void StopPlaying(bool backToMenu);
    void PlayTick(CarWrapper car, ControllerInput& input);
    void PlayerKey(Nav n);
    void SeekTake(double tick);
    void ExportTake(const std::filesystem::path& path);
    void ExportFrame();
    void EndExport();
    void VideoNote(const std::string& text, bool bad);
    static std::filesystem::path VideoFolder();
    static void OpenVideos();
    // Better graphics during a video, then the player's own again.
    std::filesystem::path GraphicsPath() const;
    void RaiseGraphics();
    void RestoreGraphics();
    static void FilmPicture();
    void Show(CarWrapper car, const Rec::Take& t, double at, float rate, ControllerInput& input);
    // Moving pictures of the clips for the list: while it is open, the game plays those that have none behind the menu,
    // one after the other, and films itself. They stay on this PC, beside the recordings.
    void FilmFrame();
    bool FilmTick(CarWrapper car, ControllerInput& input);
    void CloseGoals(ServerWrapper game);
    void OpenGoals(bool now = false);
    std::set<uintptr_t> closedGoals_;
    Vector leftBall_{}; // where the recording last put the ball
    void EndFilm(bool keep);
    void FilmSpeed(float speed);
    void DrawFilm(ImVec2 a, ImVec2 b, const Saved& take, float round, float zoom = 1.0f);
    std::filesystem::path FilmPath(const std::filesystem::path& take) const { return takesDir_.parent_path() / "previews" / take.filename().replace_extension(".mp4"); }
    struct { bool on = false, moving = false, started = false, cancelled = false; std::filesystem::path path; Rec::Take take; double at = 0.0, since = 0.0; double last = 0.0, step = 1.0 / 60; float speed = 1.0f; } film_; // game thread
    std::atomic<double> filmClock_{ 0.0 }; // seconds of the clip already shown
    std::atomic<bool> filming_{ false };
    std::set<std::filesystem::path> filmFailed_; // guarded by uiMutex_, as the next ones
    std::filesystem::path filmWanted_, filmNow_;
    double filmAsked_ = 0.0;                     // last time the list wanted one
    float filmDone_ = 0.0f;                      // 0 to 1
    std::filesystem::path takesDir_;
    std::vector<Saved> takes_;                // guarded by uiMutex_, the latest first
    int takeSelected_ = 0;                    // -1: gone, back to the list
    std::vector<Rec::Sample> take_, kept_;    // kept_: the last seconds, starting at keptAt_
    size_t keptAt_ = 0;
    int takeTries_ = 1;                       // in take_
    size_t takeTryAt_ = 0;
    uintptr_t recCar_ = 0;
    std::string recNote_;                     // guarded by uiMutex_
    double recNoteUntil_ = 0.0;
    std::atomic<bool> recording_{ false }, playing_{ false };
    std::atomic<bool> openTakes_{ false };    // the menu opens on the recordings
    std::atomic<int> keptTicks_{ 0 };
    Rec::Take shown_;                         // being played, game thread
    std::filesystem::path shownPath_;
    std::shared_ptr<const std::vector<int>> tries_; // where they start in shown_
    bool playMoving_ = false;
    std::filesystem::path clipPath_, clipSource_; // the last clip made and where it comes from, guarded by uiMutex_
    int clipSourceAt_ = 0;
    std::atomic<int> keySeek_{ 0 };           // arrow held on the keyboard: -1, 0 or 1
    std::atomic<bool> keyFine_{ false }, keyFast_{ false }, padFine_{ false }, padFast_{ false };
    double seekSince_ = 0.0, seekLast_ = 0.0;
    bool seekMoving_ = false, seekResume_ = false; // seekResume_: it was playing before
    std::atomic<bool> padMenuDown_{ false };  // the button that opens the menu
    bool ignoreMenuKey_ = false;
    std::atomic<bool> recordHold_[2] = { false, true }; // tt_key_record_hold, tt_pad_record_hold
    std::atomic<bool> padRecordDown_{ false };
    struct { bool on = false, pad = false, shared = false; double since = 0.0; } recPress_; // the key is down, game thread
    bool recWait_ = false;                    // it has recorded and is still down
    double recUsed_ = 0.0, menuAsked_ = 0.0;  // the same key also asks for the menu, on every repeat
    std::atomic<float> recHold_{ 0.0f };      // how far it has been held, 0 to 1
    std::atomic<bool> playerHidden_{ false }, playerMoving_{ false }; // nothing drawn over the game / the window is being placed
    std::atomic<double> hiddenAt_{ 0.0 };
    bool playerLong_ = false;                 // it also shows the bar of a long recording
    struct { bool on = false, sizing = false; ImVec2 grab{}, from{}; float flip = 0.0f, size = 1.0f; } playerDrag_;
    double nudgedAt_ = 0.0;
    int nudges_ = 0;
    std::atomic<double> recBegan_{ -99.0 };       // when the player started the recording
    std::atomic<bool> recNoteBad_{ false };
    double playAt_ = 0.0;                     // tick
    enum class Export { None, Settling, Starting, Playing, Finishing };
    std::atomic<Export> export_{ Export::None }; // the recording that is played also goes to a video
    double exportUntil_ = 0.0, exportSince_ = 0.0;
    bool exportCancelled_ = false;
    std::filesystem::path exportFile_;
    std::atomic<int> videoSize_{ 1080 };         // lines, 0 as the screen
    std::atomic<bool> videoBest_{ true }, videoSound_{ true };
    std::string videoNote_;                      // how the last one went; guarded by uiMutex_
    bool videoNoteBad_ = false;
    float playRate_ = 1.0f;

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
    enum class Page { Packs, Clips, Lessons, Lesson, Takes, Take, Video, Share, Shared, Keys, Look, People, Layout }; // Packs, Clips and Takes are the tabs
    struct Pack { std::string id, name, summary; std::vector<int> drills; };
    std::vector<Pack> Packs() const; // in the order of the lessons
    void OpenPage(Page page);
    void StepLesson(int by); // to the next or previous one of its pack
    void DrawPacks(float width);
    void DrawVideo(Actions& todo, float width);
    void DrawExport(const HudState& h, Actions& todo);
    void DrawShare(Actions& todo, float width);
    void DrawShared(Actions& todo, float width);
    void DrawPeople(float width);

    // Clips sent to the plugin's developer (Sharing.cpp)
    std::filesystem::path BookPath() const;
    void LoadBook();
    void SaveBook();
    const Share::Clip* SharedOf(const std::filesystem::path& take) const;
    void ShareNote(Lang::Str text, bool bad);
    void ShareTake(const std::filesystem::path& take, const std::string& name, const std::string& note, const std::string& nick, int difficulty);
    void Unshare(const std::string& id);
    void NickGone(); // no clip here gives it any more
    void UnshareTake(const std::filesystem::path& take); // deleted before it left
    static void OpenPrivacy();
    void ShareFrame();
    void ShareAnswer(const Web::Reply& r);
    Share::Book book_;                        // guarded by uiMutex_, as the next ones
    enum class Call { None, Door, Send, Delete, Nick, Rename, Status, Board } call_ = Call::None; // what shareWeb_ is asking; written by the game thread
    std::string callClip_, shareDelete_, shareNote_;
    bool shareNickOff_ = false, shareNoteBad_ = false;
    std::string nickAsk_, nickNote_;          // the nickname to ask for; what went wrong, beside the text box
    char nickText_[140] = {};
    bool nickOpen_ = false;                   // the text box to change it
    double shareSeen_ = -10.0, shareListSeen_ = -10.0, shareNoteUntil_ = 0.0; // the pages are open
    Share::Door door_;                        // written by the game thread, the only one to read it
    enum class DoorState { Unknown, Open, Closed, NoAnswer };
    std::atomic<DoorState> doorState_{ DoorState::Unknown };
    Share::Board board_;                          // guarded by uiMutex_, as the next one
    double boardSeen_ = -9.0;                     // last time a page showed it: only then is it asked for
    double nextBoard_ = 0.0;                      // game thread
    std::atomic<DoorState> boardState_{ DoorState::Unknown }; // Open: read
    double nextDoor_ = 0.0, nextStatus_ = 0.0, lastStatus_ = -1000.0; // game thread
    Web shareWeb_;                            // game thread
    struct { std::filesystem::path take; char name[260] = {}, note[820] = {}, nick[140] = {}; int difficulty = 0; bool agreed = false; } form_; // Page::Share
    void DrawTabs(float width);
    int Tab() const; // 0 lessons, 1 clips, 2 recordings
    void OpenTab(int tab);
    void DrawTakes(Actions& todo, float width);
    void DrawTake(Actions& todo, float width);
    void DrawRecording(const HudState& h);
    void DrawPlayer(const HudState& h, Actions& todo);
    void DrawHiddenPlayer(const HudState& h, Actions& todo);
    float PlayerScale() const;
    ImVec2 PlayerSize() const;
    ImVec2 PlacePlayer(); // its top left corner
    void PutPlayer(ImVec2 corner, bool snap);
    void DragPlayer(ImVec2 mouse);
    void NudgePlayer(Nav n);
    bool typing_ = false;                     // in a text box: letters are not shortcuts
    // The keyboard on the screen, for a controller. Render thread.
    struct Osk {
        std::atomic<bool> open{ false };
        std::string title, text;
        size_t at = 0;                        // where the next letter goes, in bytes
        int row = 1, col = 0, most = 0, page = 0; // most: letters
        bool shift = false;
        std::function<void(Actions&, const std::string&)> done;
    } osk_;
    void OpenOsk(const std::string& title, const std::string& text, int most, std::function<void(Actions&, const std::string&)> done);
    void OskKey(Nav n, Actions& todo);
    void OskPress(int row, int col, Actions& todo);
    void OskInsert(const std::string& letter);
    void OskErase();
    void OskMove(int by);
    void DrawOsk(Actions& todo, ImVec2 menu, ImVec2 size);
    void DrawSteps(float width, int current);
    bool DrawField(const char* id, const char* title, char* text, size_t size, int letters, float width); // true: the player is done with it
    char* fieldDone_ = nullptr;               // written with the on-screen keyboard
    char takeName_[260] = {};                 // the text box of Page::Take, and whose name it is
    std::filesystem::path takeNamed_;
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
    float demoPush_ = 0.0f;       // ticks of the demo with the stick forward before the first dash, which must not be
    bool demoRelease_ = false;    // so it must be let go of before the demo goes on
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
    int newsTab_ = 0;                                       // 0: what is new, 1: what is next
    void OpenNews(int tab);
    void LoadRoadmap();
    void UpdateRoadmap();
    Web web_;
    double nextRoadmap_ = 0.0;
    Roadmap roadmap_;                                       // guarded by uiMutex_
    std::atomic<bool> roadmapUnseen_{ false };              // it has changed since the player last read it (tt_roadmap_seen)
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
    bool lessonShared_ = false;                  // the lesson was opened from the shared clips: back goes there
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
    bool stickPushed_ = false;                // to notice when one starts to move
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
    std::map<std::string, std::string> gameExtra_; // keys that do something else in Free Play (the ball, the camera), same guard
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
    float leanShift_ = 0.0f;   // a higher jump needs more lean (DashCoach::LeanShift), degrees
    float landingRoll_ = 0.0f; // expected on landing if the roll key is released now
    float liveSpeed_ = 0.0f;
};
