// Menu navigation with a controller, and the shortcut that opens the menu.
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

// Windows key code (what ImGui reports) -> Unreal key name (what binds use)
std::string KeyName(int vk) {
    static const char* const digits[] = { "Zero", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine" };
    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk));
    if (vk >= '0' && vk <= '9') return digits[vk - '0'];
    if (vk >= 0x60 && vk <= 0x69) return std::string("NumPad") + digits[vk - 0x60];
    if (vk >= 0x70 && vk <= 0x7B) return "F" + std::to_string(vk - 0x6F);
    switch (vk) {
    case 0x09: return "Tab";
    case 0x14: return "CapsLock";
    case 0x20: return "SpaceBar";
    case 0x21: return "PageUp";
    case 0x22: return "PageDown";
    case 0x23: return "End";
    case 0x24: return "Home";
    case 0x2D: return "Insert";
    case 0x2E: return "Delete";
    case 0x6A: return "Multiply";
    case 0x6B: return "Add";
    case 0x6D: return "Subtract";
    case 0x6F: return "Divide";
    default: return "";
    }
}

const std::vector<std::string>& BindableKeys() {
    static const std::vector<std::string> keys = [] {
        std::vector<std::string> k;
        for (int vk = 0; vk < 256; ++vk) if (std::string n = KeyName(vk); !n.empty()) k.push_back(n);
        for (const char* n : { "MiddleMouseButton", "ThumbMouseButton", "ThumbMouseButton2", "XboxTypeS_A", "XboxTypeS_B", "XboxTypeS_X", "XboxTypeS_Y",
                               "XboxTypeS_LeftShoulder", "XboxTypeS_RightShoulder", "XboxTypeS_LeftTrigger", "XboxTypeS_RightTrigger", "XboxTypeS_Back",
                               "XboxTypeS_Start", "XboxTypeS_LeftThumbStick", "XboxTypeS_RightThumbStick", "XboxTypeS_DPad_Up", "XboxTypeS_DPad_Down",
                               "XboxTypeS_DPad_Left", "XboxTypeS_DPad_Right" }) k.push_back(n);
        return k;
    }();
    return keys;
}

} // namespace

// The button's name on the player's own controller.
std::string TitanTrainer::KeyLabel(const std::string& key) const {
    struct Name { const char* key; const char* ps; const char* xbox; };
    static const Name names[] = {
        { "XboxTypeS_LeftShoulder", "L1", "LB" }, { "XboxTypeS_RightShoulder", "R1", "RB" }, { "XboxTypeS_LeftTrigger", "L2", "LT" }, { "XboxTypeS_RightTrigger", "R2", "RT" },
        { "XboxTypeS_Back", "Share", "View" }, { "XboxTypeS_Start", "Options", "Menu" }, { "XboxTypeS_LeftThumbStick", "L3", "LS" }, { "XboxTypeS_RightThumbStick", "R3", "RS" },
        { "XboxTypeS_DPad_Up", "D-pad ^", "D-pad ^" }, { "XboxTypeS_DPad_Down", "D-pad v", "D-pad v" }, { "XboxTypeS_DPad_Left", "D-pad <", "D-pad <" }, { "XboxTypeS_DPad_Right", "D-pad >", "D-pad >" },
    };
    const std::pair<const char*, Str> faces[] = { { "XboxTypeS_A", Str::BtnCross }, { "XboxTypeS_B", Str::BtnCircle }, { "XboxTypeS_X", Str::BtnSquare }, { "XboxTypeS_Y", Str::BtnTriangle } };
    for (const auto& [k, ps] : faces) if (key == k) return playStation_ ? Lang::Raw(ps) : key.substr(key.size() - 1);
    for (const auto& n : names) if (key == n.key) return playStation_ ? n.ps : n.xbox;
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
    static const char* const pad[6] = { "XboxTypeS_DPad_Up", "XboxTypeS_DPad_Down", "XboxTypeS_DPad_Left", "XboxTypeS_DPad_Right", "XboxTypeS_A", "XboxTypeS_B" };
    if (k->gamepad) { if (k->type == 1) padDown_.erase(k->key); else padDown_.insert(k->key); }
    if (k->type == 1) {
        for (int i = 0; i < 4; ++i) if (key == pad[i]) padHeld_[i] = false;
        return;
    }
    if (k->type == 0) usingPad_ = k->gamepad != 0;
    if (capture_ == Capture::Pad && k->type == 0) {
        if (IsPadKey(key)) {
            capture_ = Capture::None;
            OnBindKey(key);
        }
        return;
    }
    if (home_ && !UiOpen() && k->type == 0) {
        if (key == kHomeKey || (key == "LeftMouseButton" && MouseOnHomeButton())) { home_ = false; OpenFreeplay(); return; }
    }
    if (!UiOpen() || gameWrapper->IsInOnlineGame()) return;
    if (key == "XboxTypeS_Start" && k->type == 0) menuVisible_ = listOpen_ = false; // the pause menu is opening: leave it the screen
    for (int i = 0; i < 6; ++i) {
        if (key != pad[i]) continue;
        if (i < 4) padHeld_[i] = true;
        else if (k->type == 0) PushNav(static_cast<Nav>(i));
    }
}

// Render thread, while the menu or the list is open. BakkesMod then keeps the whole keyboard and mouse from the
// game, so the shortcut has to be read here to close the menu again. On release: the game must not see the rest
// of the press once the menu is gone, or it would open it again.
bool TitanTrainer::MenuKeyReleased() {
    static const char* const mouse[] = { "", "", "MiddleMouseButton", "ThumbMouseButton", "ThumbMouseButton2" };
    const std::string& bound = bindKeyboard_; // Render() already holds uiMutex_
    if (bound.empty()) return false;
    bool down = false, released = false;
    for (int vk = 0; vk < 256; ++vk) if (KeyName(vk) == bound) { down = ImGui::IsKeyDown(vk); released = ImGui::IsKeyReleased(vk); }
    for (int b = 2; b < 5; ++b) if (bound == mouse[b]) { down = ImGui::IsMouseDown(b); released = ImGui::IsMouseReleased(b); }
    const bool close = released && menuKeyArmed_; // not the end of the press that opened the menu
    if (!down) menuKeyArmed_ = true;
    return close;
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
        for (const auto& k : BindableKeys())
            if (IsPadKey(k) && gameWrapper->IsKeyPressed(gameWrapper->GetFNameIndexByString(k))) { capture_ = Capture::None; OnBindKey(k); break; }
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
// Shortcut
// ---------------------------------------------------------------------------

void TitanTrainer::RefreshBinds() {
    std::string keyboard, pad;
    for (const auto& k : BindableKeys())
        if (cvarManager->getBindStringForKey(k).find("tt_menu") != std::string::npos) (IsPadKey(k) ? pad : keyboard) = k;
    std::lock_guard<std::mutex> lock(uiMutex_);
    bindKeyboard_ = keyboard;
    bindPad_ = pad;
}

void TitanTrainer::OnBindKey(const std::string& key) {
    const std::string used = cvarManager->getBindStringForKey(key);
    if (used.empty() || used.find("tt_menu") != std::string::npos) { ApplyBind(key); return; }
    std::lock_guard<std::mutex> lock(uiMutex_);
    bindPending_ = key;
    bindUsedBy_ = used;
}

void TitanTrainer::ApplyBind(const std::string& key) {
    RemoveBinds(IsPadKey(key));
    cvarManager->setBind(key, "tt_menu");
    cvarManager->executeCommand("writeconfig", false);
    { std::lock_guard<std::mutex> lock(uiMutex_); bindPending_.clear(); }
    RefreshBinds();
}

void TitanTrainer::RemoveBinds(bool pad) {
    for (const auto& k : BindableKeys())
        if (IsPadKey(k) == pad && cvarManager->getBindStringForKey(k).find("tt_menu") != std::string::npos) cvarManager->removeBind(k);
    cvarManager->executeCommand("writeconfig", false);
    RefreshBinds();
}

// In the BakkesMod settings (F2 > Plugins > TitanTrainer), so it uses BakkesMod's own widgets.
void TitanTrainer::DrawBindSettings() {
    auto run = [this](std::function<void()> fn) { gameWrapper->Execute([fn = std::move(fn)](GameWrapper*) { fn(); }); };
    captureSeen_ = Now();
    if (!bindsKnown_.exchange(true)) run([this] { RefreshBinds(); });
    std::string keyboard, pad, pending, usedBy;
    { std::lock_guard<std::mutex> lock(uiMutex_); keyboard = bindKeyboard_; pad = bindPad_; pending = bindPending_; usedBy = bindUsedBy_; }

    ImGui::Text("%s", Lang::Raw(Str::BindTitle));
    ImGui::Spacing();
    auto row = [&](Str label, const std::string& key, Capture kind, Str prompt) {
        const bool isPad = kind == Capture::Pad;
        ImGui::PushID(static_cast<int>(kind));
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s", Lang::Raw(label));
        ImGui::SameLine(190);
        if (capture_ == kind) {
            ImGui::TextColored(ImVec4(1.0f, 0.77f, 0.18f, 1.0f), "%s", Lang::Raw(prompt));
            ImGui::SameLine();
            if (ImGui::Button(Lang::Raw(Str::BindCancel))) capture_ = Capture::None;
        } else {
            ImGui::Text("%s", key.empty() ? Lang::Raw(Str::BindNone) : KeyLabel(key).c_str());
            ImGui::SameLine(330);
            if (ImGui::Button(Lang::Raw(Str::BindChange), ImVec2(110, 0))) {
                capture_ = kind;
                std::lock_guard<std::mutex> lock(uiMutex_);
                bindPending_.clear();
            }
            if (!key.empty()) {
                ImGui::SameLine();
                if (ImGui::Button(Lang::Raw(Str::BindRemove))) run([this, isPad] { RemoveBinds(isPad); });
            }
        }
        ImGui::PopID();
    };
    row(Str::BindKeyboard, keyboard, Capture::Keyboard, Str::BindPressKey);
    row(Str::BindPad, pad, Capture::Pad, Str::BindPressPad);

    if (capture_ == Capture::Keyboard) {
        std::string hit;
        if (ImGui::IsKeyPressed(0x1B, false)) capture_ = Capture::None;
        for (int vk = 0; vk < 256; ++vk) if (ImGui::IsKeyPressed(vk, false) && !KeyName(vk).empty()) hit = KeyName(vk);
        if (ImGui::IsMouseClicked(2)) hit = "MiddleMouseButton";
        if (ImGui::IsMouseClicked(3)) hit = "ThumbMouseButton";
        if (ImGui::IsMouseClicked(4)) hit = "ThumbMouseButton2";
        if (!hit.empty()) { capture_ = Capture::None; run([this, hit] { OnBindKey(hit); }); }
    }
    if (!pending.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.77f, 0.18f, 1.0f), "%s", Tr(Str::BindUsed, KeyLabel(pending), usedBy).c_str());
        if (ImGui::Button(Lang::Raw(Str::BindReplace))) run([this, pending] { ApplyBind(pending); });
        ImGui::SameLine();
        if (ImGui::Button(Lang::Raw(Str::BindCancel))) { std::lock_guard<std::mutex> lock(uiMutex_); bindPending_.clear(); }
    }
}
