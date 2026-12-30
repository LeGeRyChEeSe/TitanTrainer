// Menu navigation with a controller, and the keys and buttons the player can change.
// Keyboard and mouse reach the menu through ImGui (render thread); controller buttons arrive here (game thread).
#include <windows.h>

#include "GameMenu.h"
#include "TitanTrainer.h"
#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cmath>

using Lang::Str;
using Lang::Tr;

namespace {

double Now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// Parameters of GameViewportClient_TA.HandleKeyPress
struct KeyParams {
    int controller;
    int key, keyNumber; // FName
    unsigned char type; // 0 pressed, 1 released, 2 repeat
    float amount;
    unsigned gamepad;
};

bool IsPadKey(const std::string& k) { return k.rfind("XboxTypeS_", 0) == 0 || k.rfind("Gamepad_", 0) == 0; }

struct Key {
    std::string name; // Unreal's (what binds use)
    int vk = 0;       // Windows key code (what ImGui reports), 0 for the mouse and controllers
    int mouse = -1;   // ImGui mouse button
};

// Every key and button that can be chosen. Escape is left out: BakkesMod closes its windows with it.
const std::vector<Key>& Keys() {
    static const std::vector<Key> keys = [] {
        std::vector<Key> k;
        static const char* const digits[] = { "Zero", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine" };
        for (int vk = 'A'; vk <= 'Z'; ++vk) k.push_back({ std::string(1, static_cast<char>(vk)), vk });
        for (int n = 0; n < 10; ++n) { k.push_back({ digits[n], '0' + n }); k.push_back({ std::string("NumPad") + digits[n], VK_NUMPAD0 + n }); }
        for (int n = 1; n <= 12; ++n) k.push_back({ "F" + std::to_string(n), VK_F1 + n - 1 });
        for (const auto& [vk, name] : std::initializer_list<std::pair<int, const char*>>{
                 { VK_UP, "Up" }, { VK_DOWN, "Down" }, { VK_LEFT, "Left" }, { VK_RIGHT, "Right" }, { VK_RETURN, "Enter" }, { VK_BACK, "BackSpace" },
                 { VK_TAB, "Tab" }, { VK_CAPITAL, "CapsLock" }, { VK_SPACE, "SpaceBar" }, { VK_PRIOR, "PageUp" }, { VK_NEXT, "PageDown" }, { VK_END, "End" },
                 { VK_HOME, "Home" }, { VK_INSERT, "Insert" }, { VK_DELETE, "Delete" }, { VK_MULTIPLY, "Multiply" }, { VK_ADD, "Add" },
                 { VK_SUBTRACT, "Subtract" }, { VK_DIVIDE, "Divide" }, { VK_OEM_1, "Semicolon" }, { VK_OEM_PLUS, "Equals" }, { VK_OEM_COMMA, "Comma" },
                 { VK_OEM_MINUS, "Underscore" }, { VK_OEM_PERIOD, "Period" }, { VK_OEM_2, "Slash" }, { VK_OEM_3, "Tilde" }, { VK_OEM_4, "LeftBracket" },
                 { VK_OEM_5, "Backslash" }, { VK_OEM_6, "RightBracket" }, { VK_OEM_7, "Quote" } }) k.push_back({ name, vk });
        k.push_back({ "MiddleMouseButton", 0, 2 });
        k.push_back({ "ThumbMouseButton", 0, 3 });
        k.push_back({ "ThumbMouseButton2", 0, 4 });
        for (const char* n : { "A", "B", "X", "Y", "LeftShoulder", "RightShoulder", "LeftTrigger", "RightTrigger", "Back", "Start", "LeftThumbStick",
                               "RightThumbStick", "DPad_Up", "DPad_Down", "DPad_Left", "DPad_Right" }) k.push_back({ std::string("XboxTypeS_") + n });
        return k;
    }();
    return keys;
}

int FindKey(const std::string& name) {
    const auto& keys = Keys();
    for (size_t i = 0; i < keys.size(); ++i) if (_stricmp(keys[i].name.c_str(), name.c_str()) == 0) return static_cast<int>(i);
    return -1;
}

// Same order as Action. Two actions of the same group cannot share a key.
struct ActionInfo { const char* id; const char* keyboard; const char* pad; int group; };
constexpr const char* kNoKey = "none";
constexpr ActionInfo kActions[] = {
    { "lessons", "Up", "XboxTypeS_DPad_Up", 0 },
    { "switch", "Down", "XboxTypeS_DPad_Down", 0 },
    { "left", "Left", "XboxTypeS_DPad_Left", 0 },
    { "right", "Right", "XboxTypeS_DPad_Right", 0 },
    { "menu_up", "Up", "XboxTypeS_DPad_Up", 1 },
    { "menu_down", "Down", "XboxTypeS_DPad_Down", 1 },
    { "menu_left", "Left", "XboxTypeS_DPad_Left", 1 },
    { "menu_right", "Right", "XboxTypeS_DPad_Right", 1 },
    { "menu_select", "Enter", "XboxTypeS_A", 1 },
    { "menu_close", kNoKey, "XboxTypeS_B", 1 }, // Escape always closes
    { "home", kNoKey, "XboxTypeS_LeftShoulder", 2 }, // the game does not use L1 / LB on that screen
};
static_assert(std::size(kActions) == kActionCount);

std::string CvarName(int action, bool pad) { return std::string(pad ? "tt_pad_" : "tt_key_") + kActions[action].id; }

std::string ActionLabel(int action) {
    auto both = [](Str a, Str b) { return std::string(Lang::Raw(a)) + " / " + Lang::Raw(b); };
    switch (static_cast<Action>(action)) {
    case Action::Lessons: return Lang::Raw(Str::KeyLessons);
    case Action::Switch: return both(Str::Practice, Str::KeyDemo);
    case Action::Left: return both(Str::KeyRestart, Str::KeySlower);
    case Action::Right: return both(Str::KeySkip, Str::KeyFaster);
    case Action::NavUp: return Lang::Raw(Str::NavUp);
    case Action::NavDown: return Lang::Raw(Str::NavDown);
    case Action::NavLeft: return Lang::Raw(Str::NavLeft);
    case Action::NavRight: return Lang::Raw(Str::NavRight);
    case Action::Accept: return Lang::Raw(Str::KeySelect);
    case Action::Back: return Lang::Raw(Str::KeyClose);
    case Action::Home: return Lang::Raw(Str::BindHome);
    default: return Lang::Raw(Str::BindTitle);
    }
}

} // namespace

std::string KeyLabel(const std::string& key, bool playStation) {
    struct Name { const char* key; const char* ps; const char* xbox; };
    static const Name names[] = {
        { "XboxTypeS_LeftShoulder", "L1", "LB" }, { "XboxTypeS_RightShoulder", "R1", "RB" }, { "XboxTypeS_LeftTrigger", "L2", "LT" }, { "XboxTypeS_RightTrigger", "R2", "RT" },
        { "XboxTypeS_Back", "Share", "View" }, { "XboxTypeS_Start", "Options", "Menu" }, { "XboxTypeS_LeftThumbStick", "L3", "LS" }, { "XboxTypeS_RightThumbStick", "R3", "RS" },
        { "XboxTypeS_DPad_Up", "D-pad ^", "D-pad ^" }, { "XboxTypeS_DPad_Down", "D-pad v", "D-pad v" }, { "XboxTypeS_DPad_Left", "D-pad <", "D-pad <" }, { "XboxTypeS_DPad_Right", "D-pad >", "D-pad >" },
        { "MiddleMouseButton", "Mouse 3", "Mouse 3" }, { "ThumbMouseButton", "Mouse 4", "Mouse 4" }, { "ThumbMouseButton2", "Mouse 5", "Mouse 5" },
        { "Multiply", "Num *", "Num *" }, { "Add", "Num +", "Num +" }, { "Subtract", "Num -", "Num -" }, { "Divide", "Num /", "Num /" },
    };
    const std::pair<const char*, Str> faces[] = { { "XboxTypeS_A", Str::BtnCross }, { "XboxTypeS_B", Str::BtnCircle }, { "XboxTypeS_X", Str::BtnSquare }, { "XboxTypeS_Y", Str::BtnTriangle } };
    const std::pair<const char*, Str> words[] = { { "Up", Str::NavUp }, { "Down", Str::NavDown }, { "Left", Str::NavLeft }, { "Right", Str::NavRight }, { "Enter", Str::KeyEnter }, { "SpaceBar", Str::KeySpace } };
    for (const auto& [k, ps] : faces) if (key == k) return playStation ? Lang::Raw(ps) : key.substr(key.size() - 1);
    for (const auto& [k, w] : words) if (key == k) return Lang::Raw(w);
    for (const auto& n : names) if (key == n.key) return playStation ? n.ps : n.xbox;
    const int i = FindKey(key);
    if (i < 0) return key;
    const int vk = Keys()[i].vk;
    if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk));
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return "Num " + std::to_string(vk - VK_NUMPAD0);
    if (vk >= VK_OEM_1) { // what these keys print depends on the keyboard: show the player's own (the fonts stop at Latin-1)
        const UINT c = MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR) & 0x7FFF;
        if (c > 0x20 && c < 0x7F) return std::string(1, static_cast<char>(c));
        if (c > 0xA0 && c < 0x100) return { static_cast<char>(0xC0 | (c >> 6)), static_cast<char>(0x80 | (c & 0x3F)) };
    }
    return key;
}

// The game names every controller's buttons after Xbox ones, so ask Windows whether a Sony controller is connected.
// It comes first when there are several: tools like DS4Windows show one PlayStation controller as both.
void TitanTrainer::DetectPad() {
    if (padStyle_) { playStation_ = padStyle_ == 1; return; }
    if (Now() < nextPadCheck_) return;
    nextPadCheck_ = Now() + 1.0;
    RAWINPUTDEVICELIST list[128];
    UINT size = 128;
    const UINT count = GetRawInputDeviceList(list, &size, sizeof(RAWINPUTDEVICELIST));
    if (count == static_cast<UINT>(-1)) return;
    bool sony = false;
    for (UINT i = 0; i < count; ++i) {
        if (list[i].dwType != RIM_TYPEHID) continue;
        RID_DEVICE_INFO info{};
        info.cbSize = size = sizeof(info);
        if (static_cast<int>(GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICEINFO, &info, &size)) <= 0) continue;
        const bool gamepad = info.hid.usUsagePage == 1 && (info.hid.usUsage == 4 || info.hid.usUsage == 5);
        sony |= gamepad && info.hid.dwVendorId == 0x054C;
    }
    playStation_ = sony;
}

// ---------------------------------------------------------------------------
// Navigation
// ---------------------------------------------------------------------------

void TitanTrainer::PushNav(Nav n) {
    std::lock_guard<std::mutex> lock(navMutex_);
    nav_.push_back(n);
}

std::vector<TitanTrainer::Nav> TitanTrainer::TakeNav() {
    std::lock_guard<std::mutex> lock(navMutex_);
    std::vector<Nav> out;
    out.swap(nav_);
    return out;
}

// Every key and button on its way to the game. This can only watch: changing the event has no effect.
void TitanTrainer::OnKey(void* params) {
    auto* k = static_cast<KeyParams*>(params);
    if (k->type > 1) return; // repeats
    const std::string key = gameWrapper->GetFNameByIndex(k->key); // as text, see Reflect.h
    auto is = [&](Action a) { return _stricmp(key.c_str(), KeyOf(a, k->gamepad != 0).c_str()) == 0; }; // the game writes both "SpaceBar" and "Spacebar"
    auto nav = [](int i) { return static_cast<Action>(static_cast<int>(Action::NavUp) + i); }; // same order as Nav
    if (k->gamepad) { if (k->type == 1) padDown_.erase(k->key); else padDown_.insert(k->key); }
    if (k->type == 1) {
        for (int i = 0; i < 4; ++i) if (is(nav(i))) padHeld_[i] = false;
        return;
    }
    if (k->type == 0) usingPad_ = k->gamepad != 0;
    if (capture_ == Capture::Pad && k->type == 0) {
        if (IsPadKey(key) && FindKey(key) >= 0) {
            capture_ = Capture::None;
            OnBindKey(key);
        }
        return;
    }
    if (home_ && !UiOpen() && k->type == 0) {
        if (is(Action::Home) || (key == "LeftMouseButton" && MouseOnHomeButton())) { home_ = false; OpenFreeplay(); return; }
    }
    if (running_ && !UiOpen() && k->type == 0 && capture_ == Capture::None && !gameWrapper->IsPaused())
        for (int i = 0; i < 4; ++i) if (is(static_cast<Action>(i))) lessonHit_[i] = true;
    if (!UiOpen() || gameWrapper->IsInOnlineGame()) return;
    if (key == "XboxTypeS_Start" && k->type == 0) { menuVisible_ = listOpen_ = false; return; } // the pause menu is opening: leave it the screen
    if (!k->gamepad) return; // Render() reads the keyboard
    for (int i = 0; i < 6; ++i) {
        if (!is(nav(i))) continue;
        if (i < 4) padHeld_[i] = true;
        else if (k->type == 0) PushNav(static_cast<Nav>(i));
    }
}

// Render thread, while the menu or the list is open. BakkesMod then keeps the whole keyboard and mouse from the
// game, so the shortcut has to be read here to close the menu again. On release: the game must not see the rest
// of the press once the menu is gone, or it would open it again.
bool TitanTrainer::MenuKeyReleased() {
    const int i = FindKey(bindKeyboard_); // Render() already holds uiMutex_
    if (i < 0) return false;
    const Key& k = Keys()[i];
    const bool down = k.vk ? ImGui::IsKeyDown(k.vk) : ImGui::IsMouseDown(k.mouse), released = k.vk ? ImGui::IsKeyReleased(k.vk) : ImGui::IsMouseReleased(k.mouse);
    const bool close = released && menuKeyArmed_; // not the end of the press that opened the menu
    if (!down) menuKeyArmed_ = true;
    return close;
}

// The chosen keys that close the menu or the list, for ShouldBlockInput.
bool TitanTrainer::UiCloseKeyDown() const {
    static const int mouse[] = { VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
    for (Action a : { Action::Accept, Action::Back }) {
        const int i = keys_[static_cast<int>(a)][0];
        if (i >= 0 && (GetAsyncKeyState(Keys()[i].vk ? Keys()[i].vk : mouse[Keys()[i].mouse - 2]) & 0x8000)) return true;
    }
    return false;
}

// The stick must come back to the centre once before it moves anything.
void TitanTrainer::ReadStick(float x, float y) {
    const float ax = std::fabs(x), ay = std::fabs(y);
    if (std::max(ax, ay) < 0.3f) { stickNav_ = -1; stickArmed_ = true; }
    else if (stickArmed_ && std::max(ax, ay) > 0.55f) stickNav_ = static_cast<int>(ay >= ax ? (y > 0 ? Nav::Up : Nav::Down) : (x > 0 ? Nav::Right : Nav::Left));
}

void TitanTrainer::UpdateGameMenu() {
    const double now = Now();
    const bool online = gameWrapper->IsInOnlineGame(), open = UiOpen() && !online;
    if (!open) blockAt_ = 0.0;
    else if (blockAt_ == 0.0) blockAt_ = now + 2.0;
    if (open) {
        // Not before the button that opened ours is up: the game would believe it is still held (R3: music playlists).
        if (gameMenuBlocked_ || padDown_.empty() || now > blockAt_) {
            GameMenu::Block(*gameWrapper, true); // every frame: a new screen may have opened
            gameMenuBlocked_ = true;
        }
        unblockBy_ = now + 2.0;
    } else if (gameMenuBlocked_ && (online || padDown_.empty() || now > unblockBy_)) {
        GameMenu::Block(*gameWrapper, false); // once the button that closed ours is up, or the game would go back too
        gameMenuBlocked_ = false;
    }
    if (!inFreeplay_) { // no car to read the stick from
        float x = 0, y = 0;
        if (!open) { stickNav_ = -1; stickArmed_ = false; }
        else if (GameMenu::Stick(*gameWrapper, x, y)) ReadStick(x, y);
    }
    if (now >= nextRootCheck_) { nextRootCheck_ = now + 0.05; atRoot_ = !inFreeplay_ && GameMenu::AtRoot(*gameWrapper); }
    if (!homeWanted_ || open || inFreeplay_ || afterLoading_ != kThenNothing || !atRoot_) homeSince_ = 0.0;
    else if (homeSince_ == 0.0) homeSince_ = now;
    home_ = homeSince_ != 0.0 && now - homeSince_ > 0.35; // the game's list slides in first
    homeHovered_ = home_ && MouseOnHomeButton();
}

// Turns a held direction into steps: one at once, then faster after a short wait.
void TitanTrainer::UpdateNav() {
    // Settings closed while waiting for a key: forget it, or the next button pressed in game would become the shortcut.
    if (capture_ != Capture::None && Now() - captureSeen_ > 0.3) capture_ = Capture::None;
    DetectPad();
    Lang::keyboard = !usingPad_;
    if (capture_ == Capture::Pad) { // in case the button does not come through HandleKeyPress
        for (const auto& k : Keys())
            if (IsPadKey(k.name) && gameWrapper->IsKeyPressed(gameWrapper->GetFNameIndexByString(k.name))) { capture_ = Capture::None; OnBindKey(k.name); break; }
    }
    if (!UiOpen()) {
        std::fill(std::begin(padHeld_), std::end(padHeld_), false);
        navDir_ = -1;
        PlayerControllerWrapper pc = gameWrapper->GetPlayerController();
        if (!pc.IsNull()) {
            const bool pad = pc.GetbUsingGamepad();
            if (pc.memory_address != lastController_) lastController_ = pc.memory_address; // new map: its flag starts at "keyboard"
            else if (gamePad_ != pad) usingPad_ = pad;
            gamePad_ = pad;
        }
        return;
    }
    int dir = stickNav_;
    if (dir >= 0) usingPad_ = true; // the keyboard does not reach the car while the menu is open
    for (int i = 0; i < 4; ++i) if (padHeld_[i]) dir = i;
    const double now = Now();
    if (dir < 0) { navDir_ = -1; return; }
    if (dir == navDir_ && now < navRepeatAt_) return;
    navRepeatAt_ = now + (dir == navDir_ ? 0.11 : 0.38);
    navDir_ = dir;
    PushNav(static_cast<Nav>(dir));
}

// ---------------------------------------------------------------------------
// Keys and buttons
// ---------------------------------------------------------------------------

void TitanTrainer::RegisterKeys() {
    for (int a = 0; a < kActionCount; ++a) {
        for (int pad = 0; pad < 2; ++pad) {
            const char* def = pad ? kActions[a].pad : kActions[a].keyboard;
            keys_[a][pad] = FindKey(def);
            auto apply = [this, a, pad](CVarWrapper v) {
                const std::string name = v.getStringValue();
                const int key = FindKey(name);
                if (key >= 0 ? IsPadKey(Keys()[key].name) == (pad == 1) : name.empty() || name == kNoKey) keys_[a][pad] = key;
                else cvarManager->log("TitanTrainer: " + CvarName(a, pad) + ": unknown key \"" + name + "\"");
            };
            auto c = cvarManager->registerCvar(CvarName(a, pad), def, pad ? "Controller button (Unreal name, or none)" : "Key (Unreal name, or none)");
            c.addOnValueChanged([apply](std::string, CVarWrapper v) { apply(v); });
            apply(c);
        }
    }
}

std::string TitanTrainer::KeyOf(Action a, bool pad) const {
    const int i = keys_[static_cast<int>(a)][pad];
    return i < 0 ? std::string() : Keys()[i].name;
}

// Render thread, while the menu or the list is open.
bool TitanTrainer::UiKeyPressed(Action a, bool repeat) const {
    auto pressed = [repeat](int i) {
        if (i < 0) return false;
        const Key& k = Keys()[i];
        return k.vk ? ImGui::IsKeyPressed(k.vk, repeat) : ImGui::IsMouseClicked(k.mouse, repeat);
    };
    const int key = keys_[static_cast<int>(a)][0];
    if (pressed(key)) return true;
    // Space also selects, as long as the player has not chosen otherwise.
    static const int space = FindKey("SpaceBar"), enter = FindKey("Enter");
    if (a != Action::Accept || key != enter) return false;
    for (int i = static_cast<int>(Action::NavUp); i <= static_cast<int>(Action::Back); ++i) if (keys_[i][0] == space) return false;
    return pressed(space);
}

// An action of the same group that already had this key takes the old one in exchange.
void TitanTrainer::SetKey(int action, bool pad, int key) {
    auto store = [this, pad](int a, int k) { cvarManager->getCvar(CvarName(a, pad)).setValue(k < 0 ? std::string(kNoKey) : Keys()[k].name); };
    const int old = keys_[action][pad];
    if (key >= 0)
        for (int a = 0; a < kActionCount; ++a)
            if (a != action && kActions[a].group == kActions[action].group && keys_[a][pad] == key) store(a, old);
    store(action, key);
    cvarManager->executeCommand("writeconfig", false);
}

// Keeps the key that opens the menu, unless a default needs it.
void TitanTrainer::ResetKeys() {
    for (int a = 0; a < kActionCount; ++a)
        for (int pad = 0; pad < 2; ++pad) cvarManager->getCvar(CvarName(a, pad)).setValue(std::string(pad ? kActions[a].pad : kActions[a].keyboard));
    RefreshBinds();
    std::string shortcut[2];
    { std::lock_guard<std::mutex> lock(uiMutex_); bindPending_.clear(); shortcut[0] = bindKeyboard_; shortcut[1] = bindPad_; }
    for (int pad = 0; pad < 2; ++pad)
        if (std::any_of(std::begin(kActions), std::end(kActions), [&](const ActionInfo& a) { return shortcut[pad] == (pad ? a.pad : a.keyboard); })) RemoveBinds(pad == 1);
    cvarManager->executeCommand("writeconfig", false);
}

// The keys the game drives, resets and pauses with: a lesson action on one of them would do both.
void TitanTrainer::RefreshGameKeys() {
    static const char* const actions[] = { "Throttle", "Steer", "Yaw", "Pitch", "Roll", "ToggleRoll", "Boost", "Jump", "Handbrake", "ResetTraining", "ToggleMidGameMenu" };
    std::map<std::string, std::string> found;
    auto add = [&](const std::vector<std::pair<std::string, std::string>>& binds) {
        for (auto [key, action] : binds) {
            if (const size_t at = key.find("TriggerAxis"); at != std::string::npos) key.resize(at + 7); // the same trigger, as a button
            const int i = FindKey(key);
            if (i >= 0 && std::any_of(std::begin(actions), std::end(actions), [&](const char* a) { return action.rfind(a, 0) == 0; })) found.emplace(Keys()[i].name, action);
        }
    };
    SettingsWrapper settings = gameWrapper->GetSettings();
    add(settings.GetAllPCBindings());
    add(settings.GetAllGamepadBindings());
    std::lock_guard<std::mutex> lock(uiMutex_);
    gameKeys_ = std::move(found);
}

void TitanTrainer::RefreshBinds() {
    std::string keyboard, pad;
    for (const auto& k : Keys())
        if (cvarManager->getBindStringForKey(k.name).find("tt_menu") != std::string::npos) (IsPadKey(k.name) ? pad : keyboard) = k.name;
    std::lock_guard<std::mutex> lock(uiMutex_);
    bindKeyboard_ = keyboard;
    bindPad_ = pad;
}

// The key that opens the menu works everywhere, so it cannot do anything else.
void TitanTrainer::OnBindKey(const std::string& key) {
    const int target = captureFor_;
    const std::string bound = cvarManager->getBindStringForKey(key);
    const bool opensMenu = bound.find("tt_menu") != std::string::npos;
    std::string used;
    if (target != kMenuShortcut) { if (opensMenu) used = Lang::Raw(Str::BindTitle); }
    else {
        if (!bound.empty() && !opensMenu) used = bound;
        for (int a = 0; a < kActionCount; ++a) if (KeyOf(static_cast<Action>(a), IsPadKey(key)) == key) used += (used.empty() ? "" : ", ") + ActionLabel(a);
    }
    if (used.empty()) { ApplyBind(target, key); return; }
    std::lock_guard<std::mutex> lock(uiMutex_);
    bindPending_ = key;
    bindPendingFor_ = target;
    bindUsedBy_ = used;
}

void TitanTrainer::ApplyBind(int target, const std::string& key) {
    const bool pad = IsPadKey(key);
    if (target == kMenuShortcut) {
        for (int a = 0; a < kActionCount; ++a) if (KeyOf(static_cast<Action>(a), pad) == key) SetKey(a, pad, -1);
        RemoveBinds(pad);
        cvarManager->setBind(key, "tt_menu");
        cvarManager->executeCommand("writeconfig", false);
    } else {
        if (cvarManager->getBindStringForKey(key).find("tt_menu") != std::string::npos) cvarManager->removeBind(key);
        SetKey(target, pad, FindKey(key));
    }
    { std::lock_guard<std::mutex> lock(uiMutex_); bindPending_.clear(); }
    RefreshBinds();
}

void TitanTrainer::RemoveBinds(bool pad) {
    for (const auto& k : Keys())
        if (IsPadKey(k.name) == pad && cvarManager->getBindStringForKey(k.name).find("tt_menu") != std::string::npos) cvarManager->removeBind(k.name);
    cvarManager->executeCommand("writeconfig", false);
    RefreshBinds();
}

// In the BakkesMod settings (F2 > Plugins > TitanTrainer), so it uses BakkesMod's own widgets.
void TitanTrainer::DrawBindSettings() {
    auto run = [this](std::function<void()> fn) { gameWrapper->Execute([fn = std::move(fn)](GameWrapper*) { fn(); }); };
    const ImVec4 yellow(1.0f, 0.77f, 0.18f, 1.0f);
    constexpr float kKeyX = 330, kPadX = 560, kCellW = 170;
    if (Now() - captureSeen_ > 1.0) run([this] { RefreshGameKeys(); }); // the page was just opened
    captureSeen_ = Now();
    if (!bindsKnown_.exchange(true)) run([this] { RefreshBinds(); });
    std::string keyboard, pad, pending, usedBy;
    std::map<std::string, std::string> gameKeys;
    int pendingFor;
    { std::lock_guard<std::mutex> lock(uiMutex_); gameKeys = gameKeys_; keyboard = bindKeyboard_; pad = bindPad_; pending = bindPending_; pendingFor = bindPendingFor_; usedBy = bindUsedBy_; }

    auto cell = [&](int target, bool isPad, const std::string& key) {
        const Capture kind = isPad ? Capture::Pad : Capture::Keyboard;
        const bool waiting = capture_ == kind && captureFor_ == target;
        const std::string name = waiting ? "..." : !key.empty() ? KeyLabel(key, playStation_)
                               : target == static_cast<int>(Action::Back) && !isPad ? Lang::Raw(Str::KeyEsc) : Lang::Raw(Str::BindNone);
        ImGui::PushID(isPad);
        ImGui::SameLine(isPad ? kPadX : kKeyX);
        // The menus keep their keys from the game, so only the shortcut and the lesson actions can clash with it.
        const auto game = target <= static_cast<int>(Action::Right) ? gameKeys.find(key) : gameKeys.end();
        const bool shared = game != gameKeys.end();
        if (shared) ImGui::PushStyleColor(ImGuiCol_Text, yellow);
        const bool clicked = ImGui::Button((name + (shared ? " (!)" : "") + "##key").c_str(), ImVec2(kCellW, 0));
        if (shared) {
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tr(Str::BindDrives, ActionLabel(target), name, game->second).c_str());
        }
        if (clicked) {
            captureFor_ = target;
            capture_ = kind;
            std::lock_guard<std::mutex> lock(uiMutex_);
            bindPending_.clear();
        }
        if (!key.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("x")) run([this, target, isPad] { target == kMenuShortcut ? RemoveBinds(isPad) : SetKey(target, isPad, -1); });
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Lang::Raw(Str::BindRemove));
        }
        ImGui::PopID();
    };
    auto row = [&](int target, const std::string& key, const std::string& button) {
        ImGui::PushID(target);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s", ActionLabel(target).c_str());
        cell(target, false, key);
        cell(target, true, button);
        ImGui::PopID();
    };
    auto rows = [&](Action first, Action last) {
        for (int a = static_cast<int>(first); a <= static_cast<int>(last); ++a) row(a, KeyOf(static_cast<Action>(a), false), KeyOf(static_cast<Action>(a), true));
    };
    auto heading = [](Str s) { ImGui::Spacing(); ImGui::TextDisabled("%s", Lang::Raw(s)); };

    // Messages stay above the table, on one line: the page is often taller than its window, and the rows must not move.
    if (capture_ != Capture::None) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(yellow, "%s: %s", ActionLabel(captureFor_).c_str(), Lang::Raw(capture_ == Capture::Pad ? Str::BindPressPad : Str::BindPressKey));
        ImGui::SameLine();
        if (ImGui::Button(Lang::Raw(Str::BindCancel))) capture_ = Capture::None;
    } else if (!pending.empty()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(yellow, "%s", Tr(Str::BindUsed, KeyLabel(pending, playStation_), usedBy).c_str());
        ImGui::SameLine();
        if (ImGui::Button(Lang::Raw(Str::BindReplace))) run([this, pendingFor, pending] { ApplyBind(pendingFor, pending); });
        ImGui::SameLine();
        if (ImGui::Button(Lang::Raw(Str::BindCancel))) { std::lock_guard<std::mutex> lock(uiMutex_); bindPending_.clear(); }
    } else if (ImGui::Button(Lang::Raw(Str::BindReset))) run([this] { ResetKeys(); });
    ImGui::Spacing();

    ImGui::Text("%s", Lang::Raw(Str::BindKeys));
    ImGui::SameLine(kKeyX);
    ImGui::Text("%s", Lang::Raw(Str::BindKeyboard));
    ImGui::SameLine(kPadX);
    ImGui::Text("%s", Lang::Raw(Str::BindPad));
    row(kMenuShortcut, keyboard, pad);
    rows(Action::Home, Action::Home);
    heading(Str::BindLesson);
    rows(Action::Lessons, Action::Right);
    heading(Str::BindMenu);
    rows(Action::NavUp, Action::Back);
    ImGui::Spacing();

    if (capture_ == Capture::Keyboard) {
        if (ImGui::IsKeyPressed(VK_ESCAPE, false)) { capture_ = Capture::None; return; }
        for (const auto& k : Keys()) {
            if (!(k.vk ? ImGui::IsKeyPressed(k.vk, false) : k.mouse >= 0 && ImGui::IsMouseClicked(k.mouse))) continue;
            run([this, name = k.name] { if (capture_ == Capture::Keyboard) { capture_ = Capture::None; OnBindKey(name); } }); // not before: the lesson would react to the key
            break;
        }
    }
}
