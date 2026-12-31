// Menu navigation with a controller, and the keys and buttons the player can change.
// Keyboard and mouse reach the menu through ImGui (render thread); controller buttons arrive here (game thread).
#include <windows.h>

#include "GameMenu.h"
#include "KeyIcons.h"
#include "TitanTrainer.h"
#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>

using Lang::Str;
using Lang::Tr;

namespace {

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
                 { VK_SHIFT, "LeftShift" }, { VK_CONTROL, "LeftControl" }, { VK_OEM_5, "Backslash" }, { VK_OEM_6, "RightBracket" }, { VK_OEM_7, "Quote" } }) k.push_back({ name, vk });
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
    { "menu_prev_tab", "PageUp", "XboxTypeS_LeftShoulder", 1 },
    { "menu_next_tab", "PageDown", "XboxTypeS_RightShoulder", 1 },
    { "menu_display", "D", "XboxTypeS_X", 3 },
    { "menu_keys", "K", "XboxTypeS_Y", 3 },
    { "menu_language", "L", "XboxTypeS_RightTrigger", 3 },
    { "menu_news", "N", "XboxTypeS_LeftThumbStick", 3 },
    { "menu_people", "T", "XboxTypeS_LeftTrigger", 3 },
    { "menu_warnings", "C", "XboxTypeS_Back", 3 },
    { "display_hide", "H", "XboxTypeS_X", 4 }, // not on the same pages as those above
    { "display_reset", "R", "XboxTypeS_Y", 4 },
    { "display_smaller", "O", "XboxTypeS_LeftTrigger", 4 },
    { "display_bigger", "P", "XboxTypeS_RightTrigger", 4 },
    { "clip_show", "U", "XboxTypeS_LeftThumbStick", 5 }, // while a recording is played
    { "clip_place", "M", "XboxTypeS_Back", 5 },
    { "clip_fine", "LeftControl", "XboxTypeS_LeftTrigger", 5 }, // with left and right, in a recording
    { "clip_fast", "LeftShift", "XboxTypeS_RightTrigger", 5 },
    { "home", kNoKey, "XboxTypeS_LeftShoulder", 2 }, // the game does not use L1 / LB on that screen
    { "record", kNoKey, kNoKey, 0 }, // see DefaultRecordKeys
};
static_assert(std::size(kActions) == kActionCount);

bool InMenu(int action) { return action >= static_cast<int>(Action::NavUp) && action <= static_cast<int>(Action::SeekFast); }

std::string CvarName(int action, bool pad) { return std::string(pad ? "tt_pad_" : "tt_key_") + kActions[action].id; }

} // namespace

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
    case Action::PrevTab: return Lang::Raw(Str::NavPrevTab);
    case Action::NextTab: return Lang::Raw(Str::NavNextTab);
    case Action::MenuLook: return Lang::Raw(Str::LookButton);
    case Action::MenuKeys: return Lang::Raw(Str::KeysButton);
    case Action::MenuLang: return Lang::Raw(Str::Language);
    case Action::MenuNews: return Lang::Raw(Str::NewsTitle);
    case Action::MenuPeople: return Lang::Raw(Str::PeopleTitle);
    case Action::Warnings: return Lang::Raw(Str::ConflictToggle);
    case Action::Hide: return Lang::Raw(Str::LookHide);
    case Action::Usual: return Lang::Raw(Str::LookResetOne);
    case Action::Smaller: return std::string(Lang::Raw(Str::LookSize)) + " -";
    case Action::Bigger: return std::string(Lang::Raw(Str::LookSize)) + " +";
    case Action::ShowPlayer: return Lang::Raw(Str::RecShowUi);
    case Action::MovePlayer: return Lang::Raw(Str::RecMoveUi);
    case Action::SeekFine: return both(Str::RecSeek, Str::RecFine);
    case Action::SeekFast: return both(Str::RecSeek, Str::RecFast);
    case Action::Home: return Lang::Raw(Str::BindHome);
    case Action::Record: return Lang::Raw(Str::RecKey);
    default: return Lang::Raw(Str::BindTitle);
    }
}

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
    const std::pair<const char*, Str> words[] = { { "Up", Str::NavUp }, { "Down", Str::NavDown }, { "Left", Str::NavLeft }, { "Right", Str::NavRight }, { "Enter", Str::KeyEnter }, { "SpaceBar", Str::KeySpace }, { "Escape", Str::KeyEsc } };
    for (const auto& [k, ps] : faces) if (key == k) return playStation ? Lang::Raw(ps) : key.substr(key.size() - 1);
    for (const auto& [k, w] : words) if (key == k) return Lang::Raw(w);
    for (const auto& n : names) if (key == n.key) return playStation ? n.ps : n.xbox;
    static const std::pair<const char*, const char*> others[] = { { "LeftShift", "Shift" }, { "RightShift", "Shift" }, { "LeftControl", "Ctrl" }, { "RightControl", "Ctrl" },
        { "LeftAlt", "Alt" }, { "RightAlt", "Alt Gr" }, { "LeftMouseButton", "Mouse 1" }, { "RightMouseButton", "Mouse 2" }, { "MouseScrollUp", "Mouse ^" }, { "MouseScrollDown", "Mouse v" } };
    for (const auto& [k, name] : others) if (key == k) return name;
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

// A shortcut of the menu. Left out when the player has given the same key to the navigation.
std::string TitanTrainer::QuickKey(Nav n, bool pad) const {
    const std::string key = KeyOf(static_cast<Action>(static_cast<int>(Action::NavUp) + static_cast<int>(n)), pad);
    for (int a = static_cast<int>(Action::NavUp); a <= static_cast<int>(Action::NextTab); ++a) if (KeyOf(static_cast<Action>(a), pad) == key) return "";
    return key;
}

// Render thread: the same on the keyboard.
void TitanTrainer::ReadQuickKeys() {
    for (Nav n : kQuick)
        if (!QuickKey(n, false).empty() && UiKeyPressed(static_cast<Action>(static_cast<int>(Action::NavUp) + static_cast<int>(n)), n == Nav::Smaller || n == Nav::Bigger)) { usingPad_ = false; PushNav(n); }
}

// The key that opens the menu can also do something inside it. It then no longer closes it.
bool TitanTrainer::UsedInMenu(const std::string& key, bool pad) const {
    if (key.empty()) return false;
    const Action last = playing_ ? Action::SeekFast : Action::Bigger; // the last ones only count while a recording is played
    for (int a = static_cast<int>(Action::NavUp); a <= static_cast<int>(last); ++a) if (KeyOf(static_cast<Action>(a), pad) == key) return true;
    return false;
}

// Every frame. BakkesMod runs its shortcuts before a plugin hears of the key, so those that would get in the way are put
// aside: of the key that records, while it can record, and of every key while our menu is open. They are kept in a file
// too, for the next start if the game stops in between.
void TitanTrainer::ParkBinds(bool give) {
    std::set<std::string> want;
    const bool online = gameWrapper->IsInOnlineGame();
    const bool menu = !give && !online && UiOpen(), record = !give && !online && inFreeplay_ && !running_;
    if (record) for (bool pad : { false, true }) if (const std::string key = KeyOf(Action::Record, pad); !key.empty()) want.insert(key);
    std::string state = menu ? "menu" : "";
    for (const std::string& key : want) state += " " + key;
    const double now = Now();
    if (!give && state == parkState_ && (state.empty() || now < parkAgain_)) return; // looked at again now and then: the player may add one
    parkState_ = state;
    parkAgain_ = now + 1.0;
    bool changed = false;
    for (auto it = parked_.begin(); it != parked_.end();) {
        if (want.count(it->first) || menu) { ++it; continue; }
        if (cvarManager->getBindStringForKey(it->first).empty()) cvarManager->setBind(it->first, it->second);
        it = parked_.erase(it);
        changed = true;
    }
    std::vector<std::string> keys(want.begin(), want.end());
    if (menu) for (const Key& k : Keys()) keys.push_back(k.name);
    std::vector<std::string> gone;
    for (const std::string& key : keys) {
        const std::string command = cvarManager->getBindStringForKey(key);
        if (command.empty() || command.find("tt_menu") != std::string::npos || (!want.count(key) && command.find("togglemenu") != std::string::npos)) continue;
        parked_[key] = command;
        gone.push_back(key);
    }
    if (!changed && gone.empty()) return;
    const std::filesystem::path file = ParkFile();
    std::error_code ec;
    // BakkesMod may have written its own file without them meanwhile: it has to write it again before ours can go.
    const auto written = std::filesystem::last_write_time(gameWrapper->GetBakkesModPath() / "cfg" / "binds.cfg", ec);
    const bool missing = changed && !ec && written >= parkedSince_;
    if (missing && give) return; // the plugin is leaving: RecoverBinds will see to it
    if (missing) cvarManager->executeCommand("writeconfig", false);
    if (!gone.empty() && parked_.size() == gone.size()) parkedSince_ = std::filesystem::file_time_type::clock::now();
    if (parked_.empty() && recovered_.empty()) std::filesystem::remove(file, ec);
    else {
        std::ofstream out(file, std::ios::trunc);
        for (const auto& [key, command] : recovered_) if (!parked_.count(key)) out << key << '\t' << command << '\n';
        for (const auto& [key, command] : parked_) out << key << '\t' << command << '\n';
        out.close();
        if (!out) { for (const std::string& key : gone) parked_.erase(key); return; } // nothing is taken away without its copy
    }
    for (const std::string& key : gone) cvarManager->removeBind(key);
}

// The game stopped while some were put aside. BakkesMod may read its own file after loading the plugins: only once in
// Free Play is it sure to have them all, and may it write them.
void TitanTrainer::RecoverBinds(bool last) {
    std::ifstream in;
    if (!last) in.open(ParkFile());
    for (std::string line; std::getline(in, line);)
        if (const size_t tab = line.find('\t'); tab != std::string::npos && FindKey(line.substr(0, tab)) >= 0) recovered_[line.substr(0, tab)] = line.substr(tab + 1);
    in.close();
    if (recovered_.empty()) return;
    for (const auto& [key, command] : recovered_) if (BindOf(key).empty()) cvarManager->setBind(key, command);
    if (!last) return;
    recovered_.clear();
    cvarManager->executeCommand("writeconfig", false);
    std::error_code ec;
    if (parked_.empty()) std::filesystem::remove(ParkFile(), ec);
}

// What BakkesMod runs with a key, put aside or not.
std::string TitanTrainer::BindOf(const std::string& key) const {
    const auto it = parked_.find(key);
    return it != parked_.end() ? it->second : cvarManager->getBindStringForKey(key);
}

// Every key and button on its way to the game. Changing the event has no effect, but the game can be told to ignore it.
void TitanTrainer::OnKey(void* params) {
    auto* k = static_cast<KeyParams*>(params);
    const std::string key = gameWrapper->GetFNameByIndex(k->key); // as text, see Reflect.h
    if (k->type > 1) { if (swallowed_.count(k->key)) GameMenu::TakeKey(*gameWrapper, key); return; } // repeats
    // In our menu a controller button only does what it does there, and the key that records only records. The game sees
    // the end of a press only if it saw its start.
    if (k->type == 1) { if (swallowed_.erase(k->key)) GameMenu::TakeKey(*gameWrapper, key); }
    else if (inFreeplay_ && !gameWrapper->IsInOnlineGame() && !gameWrapper->IsPaused()) {
        const bool pad = k->gamepad != 0, records = !running_ && !UiOpen() && _stricmp(key.c_str(), KeyOf(Action::Record, pad).c_str()) == 0;
        bool opens; // unless it also drives the car
        { std::lock_guard<std::mutex> lock(uiMutex_); opens = _stricmp(key.c_str(), (pad ? bindPad_ : bindKeyboard_).c_str()) == 0 && !gameKeys_.count(pad ? bindPad_ : bindKeyboard_); }
        if (records || (key != "XboxTypeS_Start" && (opens || (pad && (UiOpen() || capture_ == Capture::Pad))))) {
            swallowed_.insert(k->key);
            GameMenu::TakeKey(*gameWrapper, key);
            holdThrottle_ |= records && key.find("Trigger") != std::string::npos; // it is also an axis
        }
    }
    auto is = [&](Action a) { return _stricmp(key.c_str(), KeyOf(a, k->gamepad != 0).c_str()) == 0; }; // the game writes both "SpaceBar" and "Spacebar"
    auto nav = [](int i) { return static_cast<Action>(static_cast<int>(Action::NavUp) + i); }; // same order as Nav
    if (k->gamepad) {
        if (k->type == 1) padDown_.erase(k->key); else padDown_.insert(k->key);
        if (key == bindPad_) padMenuDown_ = k->type == 0;
        if (is(Action::Record)) padRecordDown_ = k->type == 0;
        if (is(Action::SeekFine)) padFine_ = k->type == 0;
        if (is(Action::SeekFast)) padFast_ = k->type == 0;
    }
    if (k->type == 1) {
        for (int i = 0; i < 4; ++i) if (is(nav(i))) padHeld_[i] = false;
        if (quickHeld_ >= 0 && key == QuickKey(static_cast<Nav>(quickHeld_), true)) quickHeld_ = -1;
        return;
    }
    if (k->type == 0) usingPad_ = k->gamepad != 0;
    if (key == "XboxTypeS_Start" && k->type == 0 && UiOpen()) { // the pause menu is opening: leave it the screen
        CloseUi();
        return;
    }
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
    {
        bool other = key != "Escape" && key != "XboxTypeS_Start"; // those open the pause menu
        for (int i = 0; i < 4; ++i) if (is(static_cast<Action>(i))) { lessonHit_[i] = true; other = false; }
        { std::lock_guard<std::mutex> lock(uiMutex_); other = other && key != (k->gamepad ? bindPad_ : bindKeyboard_); }
        if (other) {
            if (!demoRelease_) demoError_.clear(); // comes back at once if this press is wrong too; the stick to let go of stays asked for
            keyPressed_ = Waiting() && Now() - waitKeySince_ > 0.7;
        }
    }
    if (gameWrapper->IsInOnlineGame()) return;
    if (is(Action::Record) && k->type == 0 && inFreeplay_ && !running_ && !UiOpen() && capture_ == Capture::None && !gameWrapper->IsPaused()) {
        const bool pad = k->gamepad != 0;
        if (RecordHeld(pad)) { recPress_.on = true; recPress_.pad = pad; recPress_.shared = RecordShared(pad); recPress_.since = Now(); }
        else ToggleRecording();
        return;
    }
    // In Free Play BakkesMod leaves the D-pad to the game and does not run what is bound to it.
    if (!UiOpen() && inFreeplay_ && k->gamepad && k->type == 0 && key.find("DPad") != std::string::npos && Now() - menuOpenedAt_ > 0.05 && !gameWrapper->IsPaused()) {
        bool opens;
        { std::lock_guard<std::mutex> lock(uiMutex_); opens = key == bindPad_; }
        if (opens) { ToggleMenu(); return; }
    }
    if (!UiOpen()) return;
    if (!k->gamepad) return; // Render() reads the keyboard
    if (Now() - menuOpenedAt_ < 0.05) return; // the press that opened the menu
    for (int i = 0; i < kNavCount; ++i) {
        if (!is(nav(i))) continue;
        if (i < 4) padHeld_[i] = true;
        else if (k->type == 0) PushNav(static_cast<Nav>(i));
    }
    for (Nav n : kQuick) {
        if (k->type != 0 || key != QuickKey(n, true)) continue;
        PushNav(n);
        if (osk_.open ? n == Nav::Hide : (n == Nav::Smaller || n == Nav::Bigger) && (!playing_ || playerMoving_)) { quickHeld_ = static_cast<int>(n); quickRepeatAt_ = Now() + 0.35; }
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
    return close && !UsedInMenu(bindKeyboard_, false);
}

bool TitanTrainer::KeyDown(int key) {
    static const int mouse[] = { VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
    if (key < 0) return false;
    const Key& k = Keys()[key];
    const int vk = k.vk ? k.vk : k.mouse >= 2 ? mouse[k.mouse - 2] : 0;
    return vk && (GetAsyncKeyState(vk) & 0x8000);
}

int TitanTrainer::MenuKey() const { return FindKey(bindKeyboard_); }

// Game thread: the key or button that opens the menu, wherever it was pressed.
bool TitanTrainer::MenuKeyDown() const { return padMenuDown_ || KeyDown(MenuKey()); }

bool TitanTrainer::RecordKeyDown(bool pad) const { return pad ? padRecordDown_.load() : KeyDown(keys_[static_cast<int>(Action::Record)][0]); }

bool TitanTrainer::RecordShared(bool pad) const {
    const std::string key = KeyOf(Action::Record, pad);
    return !key.empty() && key == (pad ? bindPad_ : bindKeyboard_);
}

// The chosen keys that close the menu or the list, for ShouldBlockInput.
bool TitanTrainer::UiCloseKeyDown() const {
    return KeyDown(keys_[static_cast<int>(Action::Accept)][0]) || KeyDown(keys_[static_cast<int>(Action::Back)][0]);
}

// The stick must come back to the centre once before it moves anything.
void TitanTrainer::ReadStick(float x, float y) {
    const float ax = std::fabs(x), ay = std::fabs(y);
    if (std::max(ax, ay) < 0.3f) { stickNav_ = -1; stickArmed_ = true; }
    else if (stickArmed_ && std::max(ax, ay) > 0.55f) stickNav_ = static_cast<int>(ay >= ax ? (y > 0 ? Nav::Up : Nav::Down) : (x > 0 ? Nav::Right : Nav::Left));
}

void TitanTrainer::CloseUi() {
    capture_ = Capture::None;
    menuVisible_ = listOpen_ = false;
    StopPlaying(false);
}

void TitanTrainer::UpdateGameMenu() {
    const double now = Now();
    const bool online = gameWrapper->IsInOnlineGame(), under = UiOpen() && GameMenu::Any(*gameWrapper);
    // Paused behind ours, by a controller unplugged for example: leave it the screen.
    if (inFreeplay_ && under && blockAt_ != 0.0 && !gameMenuBlocked_ && !gameMenuUnder_) CloseUi();
    const bool open = UiOpen() && !online;
    if (!open) blockAt_ = 0.0;
    else if (blockAt_ == 0.0) { blockAt_ = now + 2.0; gameMenuUnder_ = under; }
    if (open && (under || !inFreeplay_)) {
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
    if (open && inFreeplay_ && !under) gameMenuUnder_ = false;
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
    // The game only tells which device was used last for some of its buttons, and never while the menu is open.
    if (const bool pushed = GameMenu::AnyStick(*gameWrapper, stickPushed_ ? 0.25f : 0.4f); pushed != stickPushed_) { stickPushed_ = pushed; if (pushed) usingPad_ = true; }
    Lang::keyboard = !usingPad_;
    if (!UiOpen()) {
        std::fill(std::begin(padHeld_), std::end(padHeld_), false);
        navDir_ = quickHeld_ = -1;
        PlayerControllerWrapper pc = gameWrapper->GetPlayerController();
        if (!pc.IsNull()) {
            const bool pad = pc.GetbUsingGamepad();
            if (pc.memory_address != lastController_) lastController_ = pc.memory_address; // new map: its flag starts at "keyboard"
            else if (gamePad_ != pad) usingPad_ = pad;
            gamePad_ = pad;
        }
        return;
    }
    if (quickHeld_ >= 0 && Now() >= quickRepeatAt_) { quickRepeatAt_ = Now() + 0.07; PushNav(static_cast<Nav>(quickHeld_)); }
    int dir = stickNav_;
    if (dir >= 0) usingPad_ = true; // the keyboard does not reach the car while the menu is open
    for (int i = 0; i < 4; ++i) if (padHeld_[i]) dir = i;
    const double now = Now();
    if (dir < 0) { navDir_ = -1; return; }
    if (dir == navDir_ && (now < navRepeatAt_ || (playing_ && !playerMoving_ && dir >= static_cast<int>(Nav::Left)))) return; // SeekFrame
    navRepeatAt_ = now + (dir == navDir_ ? 0.11 : 0.38);
    navDir_ = dir;
    PushNav(static_cast<Nav>(dir));
}

// ---------------------------------------------------------------------------
// Keys and buttons
// ---------------------------------------------------------------------------

void TitanTrainer::RegisterKeys() {
    for (int pad = 0; pad < 2; ++pad) {
        auto c = cvarManager->registerCvar(pad ? "tt_pad_record_hold" : "tt_key_record_hold", pad ? "1" : "0", "The key that records: 0 press, 1 hold", true, true, 0, true, 1);
        c.addOnValueChanged([this, pad](std::string, CVarWrapper v) { recordHold_[pad] = v.getBoolValue(); });
        recordHold_[pad] = c.getBoolValue();
    }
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

// Game thread. Nothing to choose while it is also the key of the menu.
void TitanTrainer::SwitchRecordMode(bool pad) {
    if (RecordShared(pad)) return;
    cvarManager->getCvar(pad ? "tt_pad_record_hold" : "tt_key_record_hold").setValue(!recordHold_[pad]);
    cvarManager->executeCommand("writeconfig", false);
}

std::string TitanTrainer::KeyOf(Action a, bool pad) const {
    const int i = keys_[static_cast<int>(a)][pad];
    return i < 0 ? std::string() : Keys()[i].name;
}

// Render thread, while the menu or the list is open.
bool TitanTrainer::UiKeyPressed(Action a, bool repeat) const {
    const int opener = menuKeyArmed_ ? -1 : FindKey(bindKeyboard_); // still down since it opened the menu
    auto pressed = [repeat, opener](int i) {
        if (i < 0 || i == opener) return false;
        const Key& k = Keys()[i];
        return k.vk ? ImGui::IsKeyPressed(k.vk, repeat) : ImGui::IsMouseClicked(k.mouse, repeat);
    };
    const int key = keys_[static_cast<int>(a)][0];
    if (pressed(key)) return true;
    // Space also selects, as long as the player has not chosen otherwise.
    static const int space = FindKey("SpaceBar"), enter = FindKey("Enter");
    if (a != Action::Accept || key != enter) return false;
    for (int i = static_cast<int>(Action::NavUp); i <= static_cast<int>(Action::Bigger); ++i) if (keys_[i][0] == space) return false;
    return pressed(space);
}

// Render thread: held on the keyboard.
int TitanTrainer::UiKeyDown(Action a) const {
    const int i = keys_[static_cast<int>(a)][0];
    return i >= 0 && (Keys()[i].vk ? ImGui::IsKeyDown(Keys()[i].vk) : ImGui::IsMouseDown(Keys()[i].mouse));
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
    cvarManager->getCvar("tt_key_record_hold").setValue(0);
    cvarManager->getCvar("tt_pad_record_hold").setValue(1);
    RefreshBinds();
    std::string shortcut[2];
    { std::lock_guard<std::mutex> lock(uiMutex_); bindPending_.clear(); shortcut[0] = bindKeyboard_; shortcut[1] = bindPad_; }
    for (int pad = 0; pad < 2; ++pad)
        if (std::any_of(std::begin(kActions), std::end(kActions), [&](const ActionInfo& a) { return !InMenu(static_cast<int>(&a - kActions)) && shortcut[pad] == (pad ? a.pad : a.keyboard); })) RemoveBinds(pad == 1);
    DefaultShortcut();
    DefaultRecordKeys();
    cvarManager->executeCommand("writeconfig", false);
}

// The keys the game drives, resets and pauses with: a lesson action on one of them would do both.
void TitanTrainer::RefreshGameKeys() {
    static const char* const actions[] = { "Throttle", "Steer", "Yaw", "Pitch", "Roll", "ToggleRoll", "Boost", "Jump", "Handbrake", "ResetTraining", "ToggleMidGameMenu" };
    static const char* const driving[] = { "Jump", "ThrottleForward", "Handbrake", "RollLeft", "RollRight", "ToggleRoll", "YawLeft", "YawRight", "PitchDown", "PitchUp" }; // same order as Drive
    static_assert(std::size(driving) == kDriveCount);
    // Only the key that records is compared with these: the lessons hold the ball and the camera still.
    static const char* const others[] = { "Freeplay", "SecondaryCamera", "RearCamera", "HoldToFreeLook", "ToggleScoreboard", "ToggleStatGraphs" };
    std::map<std::string, std::string> found, extra;
    SettingsWrapper settings = gameWrapper->GetSettings();
    const auto keyboard = settings.GetAllPCBindings(), pads = settings.GetAllGamepadBindings();
    auto add = [&](const std::vector<std::pair<std::string, std::string>>& binds) {
        std::string* drive = drive_[&binds == &pads];
        std::fill(drive, drive + kDriveCount, "");
        for (auto [key, action] : binds) {
            if (const size_t at = key.find("TriggerAxis"); at != std::string::npos) key.resize(at + 7); // the same trigger, as a button
            for (int a = 0; a < kDriveCount; ++a) if (action == driving[a] && drive[a].empty() && !key.empty() && key != "None") drive[a] = key;
            const int i = FindKey(key);
            if (i >= 0 && std::any_of(std::begin(actions), std::end(actions), [&](const char* a) { return action.rfind(a, 0) == 0; })) found.emplace(Keys()[i].name, action);
            else if (i >= 0 && std::any_of(std::begin(others), std::end(others), [&](const char* a) { return action.rfind(a, 0) == 0; }))
                if (std::string& has = extra[Keys()[i].name]; has.empty() || action.rfind("Freeplay", 0) == 0) has = action; // the ball first: that one is noticed
        }
    };
    add(keyboard);
    add(pads);
    std::lock_guard<std::mutex> lock(uiMutex_);
    gameKeys_ = std::move(found);
    gameExtra_ = std::move(extra);
}

// The stick pushed in a direction or, on keyboard, the keys that do it: "Z + D". Empty when they are unknown.
std::string TitanTrainer::StickKeys(DashCoach::Dir d) const {
    if (usingPad_) return Ui::StickToken(d);
    float fwd = 0.0f, side = 0.0f;
    DashCoach::DirVector(d, fwd, side);
    std::string out;
    for (const std::string& key : { fwd > 0 ? drive_[0][DriveForward] : fwd < 0 ? drive_[0][DriveBack] : std::string(), side > 0 ? drive_[0][DriveRight] : side < 0 ? drive_[0][DriveLeft] : std::string() }) {
        if (key.empty()) continue;
        if (FindKey(key) < 0 && KeyLabel(key, false) == key) return ""; // a mouse axis, a joystick...
        out += (out.empty() ? "" : " + ") + Ui::KeyToken(key);
    }
    return out;
}

// How this player leans the car: the air roll key of that side, free air roll with the stick, or both when both are set.
std::string TitanTrainer::LeanKeys(DashCoach::Dir side, bool brief) const {
    const std::string* k = drive_[usingPad_];
    std::string direct = k[side == DashCoach::Dir::L ? DriveRollLeft : DriveRollRight], free = k[DriveFreeRoll];
    // A key that also does something in the lessons would interrupt them: name the other one when there is a choice.
    auto taken = [this](const std::string& key) {
        for (int a = static_cast<int>(Action::Lessons); a <= static_cast<int>(Action::Right); ++a) if (KeyOf(static_cast<Action>(a), usingPad_) == key) return true;
        return false;
    };
    if (!direct.empty() && !free.empty()) {
        if (taken(free)) free.clear();
        else if (taken(direct)) direct.clear();
    }
    std::string out = Ui::KeyToken(direct);
    if (!free.empty()) {
        if (!out.empty()) out += brief ? " / " : std::string(" ") + Lang::Raw(Str::WordOr) + " ";
        out += Ui::KeyToken(free);
        if (!brief) { const std::string keys = StickKeys(side); out += " + " + (keys.empty() ? Tr(Str::WordStick, Lang::DirText(side)) : keys); }
    }
    return out.empty() && !brief ? Lang::Raw(Str::LeanNoKey) : out;
}

void TitanTrainer::RefreshBinds() {
    std::string keyboard, pad;
    for (const auto& k : Keys())
        if (cvarManager->getBindStringForKey(k.name).find("tt_menu") != std::string::npos) (IsPadKey(k.name) ? pad : keyboard) = k.name;
    std::lock_guard<std::mutex> lock(uiMutex_);
    bindKeyboard_ = keyboard;
    bindPad_ = pad;
}

// Game thread. R3 opens the menu, unless the player has another button for it or R3 already does something.
void TitanTrainer::DefaultShortcut() {
    const std::string key = "XboxTypeS_RightThumbStick";
    RefreshBinds();
    RefreshGameKeys();
    bool used = !bindPad_.empty() || gameKeys_.count(key) || !BindOf(key).empty();
    for (int a = 0; a < kActionCount; ++a) used |= KeyOf(static_cast<Action>(a), true) == key;
    if (!used) ApplyBind(kMenuShortcut, key);
}

// Game thread. Recording works anywhere in Free Play: only keys that did nothing until now. On most controllers every
// button already does something there: then it is the one of the menu, held.
void TitanTrainer::DefaultRecordKeys() {
    RefreshBinds();
    RefreshGameKeys();
    for (const auto& [pad, keys] : { std::pair<bool, std::vector<std::string>>{ false, { "F9", "F8", "F10" } }, { true, { "XboxTypeS_LeftThumbStick", "XboxTypeS_RightThumbStick", "XboxTypeS_Back" } } }) {
        if (!KeyOf(Action::Record, pad).empty()) continue;
        for (const std::string& key : keys) {
            bool used = gameKeys_.count(key) || gameExtra_.count(key) || !BindOf(key).empty() || key == (pad ? bindPad_ : bindKeyboard_);
            for (int a = 0; a < kActionCount; ++a) used |= !InMenu(a) && a != static_cast<int>(Action::Home) && KeyOf(static_cast<Action>(a), pad) == key;
            if (!used) { SetKey(static_cast<int>(Action::Record), pad, FindKey(key)); break; }
        }
        if (KeyOf(Action::Record, pad).empty()) SetKey(static_cast<int>(Action::Record), pad, FindKey(pad ? bindPad_ : bindKeyboard_));
    }
}

// The key that opens the menu works everywhere else, so it can only be shared with the actions of the menu itself.
void TitanTrainer::OnBindKey(const std::string& key) {
    const int target = captureFor_;
    const std::string bound = BindOf(key);
    const bool opensMenu = bound.find("tt_menu") != std::string::npos;
    std::string used;
    if (target != kMenuShortcut) { if (opensMenu && !InMenu(target) && target != static_cast<int>(Action::Record)) used = Lang::Raw(Str::BindTitle); }
    else {
        if (!bound.empty() && !opensMenu) used = bound;
        for (int a = 0; a < kActionCount; ++a) if (!InMenu(a) && a != static_cast<int>(Action::Record) && KeyOf(static_cast<Action>(a), IsPadKey(key)) == key) used += (used.empty() ? "" : ", ") + ActionLabel(a);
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
        const int record = static_cast<int>(Action::Record);
        for (int a = 0; a < kActionCount; ++a) if (!InMenu(a) && a != record && KeyOf(static_cast<Action>(a), pad) == key) SetKey(a, pad, -1);
        if (RecordShared(pad)) SetKey(record, pad, FindKey(key)); // they stay together
        RemoveBinds(pad);
        parked_.erase(key); // the player agreed to replace it
        cvarManager->setBind(key, "tt_menu");
        cvarManager->executeCommand("writeconfig", false);
    } else {
        if (!InMenu(target) && target != static_cast<int>(Action::Record) && cvarManager->getBindStringForKey(key).find("tt_menu") != std::string::npos) cvarManager->removeBind(key);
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

// Render thread, holding uiMutex_.
void TitanTrainer::StartCapture(int target, bool pad) {
    captureFor_ = target;
    captureFrame_ = ImGui::GetFrameCount();
    captureSeen_ = Now();
    capture_ = pad ? Capture::Pad : Capture::Keyboard;
    bindPending_.clear();
}

// The menus keep their keys from the game, so only the shortcut and the lesson actions can clash with it.
// Reads gameKeys_: on the game thread, or holding uiMutex_.
std::string TitanTrainer::Conflict(int target, bool pad) const {
    if (target > static_cast<int>(Action::Right) && target != static_cast<int>(Action::Record)) return "";
    if (target == static_cast<int>(Action::Record) && RecordShared(pad)) return ""; // said once, for the menu
    const auto it = gameKeys_.find(target == kMenuShortcut ? (pad ? bindPad_ : bindKeyboard_) : KeyOf(static_cast<Action>(target), pad));
    if (it == gameKeys_.end()) return ""; // the key that records takes the place of anything else: the ball, the cameras...
    static const std::pair<const char*, Str> names[] = { { "Jump", Str::GameJump }, { "Throttle", Str::GameThrottle }, { "Handbrake", Str::GameSlide }, { "ToggleRoll", Str::GameFreeRoll }, { "Roll", Str::GameRoll },
        { "Boost", Str::GameBoost }, { "ResetTraining", Str::GameReset }, { "ToggleMidGameMenu", Str::GamePause } };
    for (const auto& [action, name] : names) if (it->second.rfind(action, 0) == 0) return Lang::Raw(name);
    return Lang::Raw(Str::GameSteer);
}

// Game thread. Gives the action the first key that nothing uses.
void TitanTrainer::FixConflict(int target, bool pad) {
    static const std::vector<std::string> keyboard = { "Up", "Down", "Left", "Right", "F5", "F6", "F7", "F8", "PageUp", "PageDown", "Insert", "End", "K", "L", "J" };
    static const std::vector<std::string> buttons = { "XboxTypeS_DPad_Up", "XboxTypeS_DPad_Down", "XboxTypeS_DPad_Left", "XboxTypeS_DPad_Right", "XboxTypeS_LeftThumbStick", "XboxTypeS_RightThumbStick",
        "XboxTypeS_Y", "XboxTypeS_X", "XboxTypeS_B", "XboxTypeS_LeftShoulder", "XboxTypeS_RightShoulder" };
    const bool record = target == static_cast<int>(Action::Record);
    for (const std::string& key : pad ? buttons : keyboard) {
        bool used = gameKeys_.count(key) || !BindOf(key).empty();
        for (int a = 0; a < kActionCount; ++a) used |= (a <= static_cast<int>(Action::Right) || a == static_cast<int>(Action::Record)) && KeyOf(static_cast<Action>(a), pad) == key;
        if (!used) { ApplyBind(target, key); return; }
    }
    if (record) SetKey(target, pad, FindKey(pad ? bindPad_ : bindKeyboard_)); // the one of the menu, held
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
    int pendingFor;
    { std::lock_guard<std::mutex> lock(uiMutex_); keyboard = bindKeyboard_; pad = bindPad_; pending = bindPending_; pendingFor = bindPendingFor_; usedBy = bindUsedBy_; }

    const Ui::Painter icons{ ImGui::GetWindowDrawList(), ImGui::GetFrameHeight() / 27.0f, true };
    auto cell = [&](int target, bool isPad, const std::string& key) {
        const Capture kind = isPad ? Capture::Pad : Capture::Keyboard;
        const bool waiting = capture_ == kind && captureFor_ == target;
        const std::string shown = key.empty() && target == static_cast<int>(Action::Back) && !isPad ? "Escape" : key;
        const std::string name = waiting ? "..." : shown.empty() ? Lang::Raw(Str::BindNone) : "";
        ImGui::PushID(isPad);
        ImGui::SameLine(isPad ? kPadX : kKeyX);
        // The menus keep their keys from the game, so only the shortcut and the lesson actions can clash with it.
        std::string clash;
        { std::lock_guard<std::mutex> lock(uiMutex_); clash = Conflict(target, isPad); }
        const bool shared = !clash.empty();
        if (shared) ImGui::PushStyleColor(ImGuiCol_Text, yellow);
        const bool clicked = ImGui::Button((name + "##key").c_str(), ImVec2(kCellW, 0));
        if (name.empty()) {
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            const std::string text = Ui::KeyToken(shown) + (shared ? " (!)" : "");
            const ImVec2 m = Ui::Rich(icons, a, text, 15, 0, playStation_, 0, false);
            Ui::Rich(icons, ImVec2((a.x + b.x - m.x) / 2, (a.y + b.y - m.y) / 2), text, 15, ImGui::GetColorU32(ImGuiCol_Text), playStation_);
        }
        if (shared) {
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", (target == static_cast<int>(Action::Record) ? Tr(Str::RecClash, KeyLabel(key, playStation_), clash) : Tr(Str::BindDrives, ActionLabel(target), KeyLabel(key, playStation_), clash)).c_str());
        }
        if (clicked) {
            std::lock_guard<std::mutex> lock(uiMutex_);
            StartCapture(target, isPad);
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
        const std::string text = Tr(Str::BindUsed, Ui::KeyToken(pending), usedBy);
        const ImVec2 at = ImGui::GetCursorScreenPos(), m = Ui::Rich(icons, at, text, 15, 0, playStation_, 0, false);
        Ui::Rich(icons, ImVec2(at.x, at.y + (ImGui::GetFrameHeight() - m.y) / 2), text, 15, ImGui::GetColorU32(yellow), playStation_);
        ImGui::Dummy(ImVec2(m.x, ImGui::GetFrameHeight()));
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
    rows(Action::Home, Action::Record);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", Lang::Raw(Str::RecMode));
    for (int isPad = 0; isPad < 2; ++isPad) {
        ImGui::SameLine(isPad ? kPadX : kKeyX);
        bool held;
        { std::lock_guard<std::mutex> lock(uiMutex_); held = RecordHeld(isPad == 1); }
        if (ImGui::Button((std::string(Lang::Raw(held ? Str::RecModeHold : Str::RecModePress)) + (isPad ? "##padmode" : "##keymode")).c_str(), ImVec2(kCellW, 0)))
            run([this, isPad] { SwitchRecordMode(isPad == 1); });
    }
    heading(Str::BindLesson);
    rows(Action::Lessons, Action::Right);
    heading(Str::BindMenu);
    rows(Action::NavUp, Action::Warnings);
    heading(Str::LookButton);
    rows(Action::Hide, Action::Bigger);
    heading(Str::RecTab);
    rows(Action::ShowPlayer, Action::SeekFast);
    ImGui::Spacing();

    ReadCapturedKey();
}

// Render thread: the next key pressed is the one for captureFor_.
void TitanTrainer::ReadCapturedKey() {
    auto run = [this](std::function<void()> fn) { gameWrapper->Execute([fn = std::move(fn)](GameWrapper*) { fn(); }); };
    if (ImGui::GetFrameCount() <= captureFrame_) return; // the key that chose the line
    if (capture_ == Capture::Keyboard) {
        if (ImGui::IsKeyPressed(VK_ESCAPE, false)) { capture_ = Capture::None; return; }
        for (const auto& k : Keys()) {
            if (!(k.vk ? ImGui::IsKeyPressed(k.vk, false) : k.mouse >= 0 && ImGui::IsMouseClicked(k.mouse))) continue;
            run([this, name = k.name] { if (capture_ == Capture::Keyboard) { capture_ = Capture::None; OnBindKey(name); } }); // not before: the lesson would react to the key
            break;
        }
    }
}
