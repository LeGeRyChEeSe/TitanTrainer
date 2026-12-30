// Everything here runs on BakkesMod's render thread: never call the game directly, queue an action instead.
#include <windows.h>

#include "GameMenu.h"
#include "TitanTrainer.h"
#include "KeyIcons.h"
#include "Preview.h"
#include "UiTheme.h"
#include "imgui_internal.h" // GetItemID


#include <cstdio>

using namespace Ui;
using DashCoach::Dir;
using Lang::Str;
using Lang::Tr;
using Icon = HudState::Icon;

namespace {

constexpr float kMenuW = 1080, kMenuH = 800; // 1080p pixels

std::string SpeedText(float v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%.2fx", v);
    return b;
}

float Dashes(const Painter& p, ImVec2 at, const std::vector<HudState::Tile>& tiles, float tile, size_t first, size_t count) {
    const float t = tile * p.s, gap = 8 * p.s;
    for (size_t i = first; i < first + count; ++i, at.x += t + gap) {
        ImU32 bg = kSurface, fg = kMuted;
        switch (tiles[i].state) {
        case HudState::TileState::Current: bg = kAccent; fg = kInk; break;
        case HudState::TileState::Good: bg = kGo; fg = kInk; break;
        case HudState::TileState::Partial: bg = kWait; fg = kInk; break;
        case HudState::TileState::Bad: bg = kBad; fg = kInk; break;
        default: break;
        }
        p.box(at, ImVec2(at.x + t, at.y + t), bg, 10);
        p.icon(ImVec2(at.x + t / 2, at.y + t / 2), t * 0.27f, tiles[i].icon, tiles[i].dir, fg);
    }
    return count ? count * (t + gap) - gap : 0.0f;
}

// Number badge that turns into a tick once the lesson is clean at full speed.
void Badge(const Painter& p, ImVec2 c, float r, int number, float best, bool active) {
    const bool mastered = best >= 0.99f;
    p.dl->AddCircleFilled(c, r * p.s, mastered ? kGo : active ? kAccent : kSurfaceHi, 28);
    if (mastered) p.check(c, r * p.s, kInk);
    else p.textMid(c, std::to_string(number), 16, active ? kInk : kText);
    if (!mastered && best > 0.0f) { // progress ring
        p.dl->PathArcTo(c, (r + 3) * p.s, -1.5708f, -1.5708f + 6.2832f * best, 32);
        p.dl->PathStroke(kGo, false, 2.5f * p.s);
    }
}

// Keyboard / controller focus. Widgets declare themselves with Focusable() while they are drawn; a direction moves
// to the closest one on that side, using the positions of the previous frame.
struct Focus {
    struct Item { ImGuiID id; ImVec2 a, b; int row; bool slider; int column; }; // row: lesson index, or -1
    std::vector<Item> items, last;
    ImGuiID id = 0, accept = 0;
    int column = 0;          // of the widgets being drawn, 0 when the page has only one
    int slide = 0;           // steps for the slider that has the focus
    bool visible = false;
    bool moved = false;      // by a key this frame
    bool covered = false;    // by a list: no frame around the widget
    bool chooseNext = false; // nothing has the focus yet: the next widget takes it

    void begin() {
        last.swap(items);
        items.clear();
        accept = 0;
        slide = column = 0;
        moved = covered = false;
        const ImVec2 m = ImGui::GetIO().MouseDelta;
        if (m.x != 0.0f || m.y != 0.0f || ImGui::IsMouseClicked(0)) visible = false;
    }
    const Item* find(ImGuiID i) const {
        for (const auto& it : last) if (it.id == i) return &it;
        return nullptr;
    }
    const Item* findRow(int row) const {
        for (const auto& it : last) if (it.row == row) return &it;
        return nullptr;
    }
    // Straight to the first widget of a column.
    void enter(int to) {
        const Item* on = find(id);
        if (on && visible && on->column == to) return;
        for (const auto& it : last) if (it.column == to) { id = it.id; visible = moved = true; return; }
    }
    // dx, dy: one of them is -1 or 1. Lessons are selected as the focus passes over them.
    void move(int dx, int dy, int& row) {
        const Item* cur = find(id);
        if (!cur) cur = findRow(row);
        if (!cur) return;
        if (!visible) { visible = true; id = cur->id; } // the first press also shows where you are
        auto gapTo = [&](const Item& it) { return dx > 0 ? it.a.x - cur->b.x : dx < 0 ? cur->a.x - it.b.x : dy > 0 ? it.a.y - cur->b.y : cur->a.y - it.b.y; };
        // Up and down never skip a line, even when it has nothing right above or below.
        // They stay in their column until its end.
        bool inColumn = false;
        if (dy && cur->column) for (const auto& it : last) inColumn |= it.id != cur->id && it.column == cur->column && gapTo(it) >= -4.0f;
        const Item* next = nullptr;
        if (dy) for (const auto& it : last) if (it.id != cur->id && (!inColumn || it.column == cur->column) && gapTo(it) >= -4.0f && (!next || gapTo(it) < gapTo(*next))) next = &it;
        const Item* best = nullptr;
        float bestScore = FLT_MAX;
        for (const auto& it : last) {
            const float gap = gapTo(it);
            if (it.id == cur->id || gap < -4.0f || (inColumn && it.column != cur->column) || (next && (it.a.y >= next->b.y || it.b.y <= next->a.y))) continue;
            const float lo = dx ? std::max(it.a.y, cur->a.y) - std::min(it.b.y, cur->b.y) : std::max(it.a.x, cur->a.x) - std::min(it.b.x, cur->b.x);
            const float mid = dx ? std::fabs(it.a.y + it.b.y - cur->a.y - cur->b.y) / 2 : std::fabs(it.a.x + it.b.x - cur->a.x - cur->b.x) / 2;
            const float score = std::max(gap, 0.0f) + 3.0f * std::max(lo, 0.0f) + 0.1f * mid;
            if (score < bestScore) { bestScore = score; best = &it; }
        }
        if (!best) return;
        if (best->row >= 0 && cur->row < 0) if (const Item* r = findRow(row)) best = r; // back to the selected lesson
        id = best->id;
        moved = true;
        if (best->row >= 0) row = best->row;
    }
};
Focus focus;

// Call right after an InvisibleButton. True when it was clicked, or validated with the keyboard or the controller.
bool Focusable(bool clicked, float s, int row = -1, bool slider = false) {
    const ImGuiID id = ImGui::GetItemID();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    focus.items.push_back({ id, a, b, row, slider, focus.column });
    if (clicked || (focus.chooseNext && !focus.id)) focus.id = id;
    focus.chooseNext = false;
    if (focus.visible && focus.moved && focus.id == id && !ImGui::IsItemVisible()) ImGui::SetScrollHereY(0.5f);
    if (focus.visible && !focus.covered && focus.id == id)
        ImGui::GetForegroundDrawList()->AddRect(ImVec2(a.x - 3 * s, a.y - 3 * s), ImVec2(b.x + 3 * s, b.y + 3 * s), kText, 13 * s, ImDrawCornerFlags_All, 3 * s);
    return clicked || focus.accept == id;
}

// Whether to highlight the last widget. Only one at a time: the mouse may rest on another one than the keyboard's.
bool Chosen(bool hovered) { return focus.visible ? focus.id == ImGui::GetItemID() : hovered; }

// The round close button. True when clicked.
bool CloseButton(const Painter& p, ImVec2 c) {
    const float s = p.s;
    ImGui::SetCursorScreenPos(ImVec2(c.x - 18 * s, c.y - 18 * s));
    const bool hit = ImGui::InvisibleButton("close", ImVec2(36 * s, 36 * s));
    p.dl->AddCircleFilled(c, 18 * s, ImGui::IsItemHovered() ? kBad : kSurfaceHi, 28);
    p.dl->AddLine(ImVec2(c.x - 6 * s, c.y - 6 * s), ImVec2(c.x + 6 * s, c.y + 6 * s), kText, 2.5f * s);
    p.dl->AddLine(ImVec2(c.x + 6 * s, c.y - 6 * s), ImVec2(c.x - 6 * s, c.y + 6 * s), kText, 2.5f * s);
    return hit;
}

// The lean in degrees, now and on landing, with the right range in green.
void LeanGauge(const Painter& p, float x, float y, float w, const HudState& h, ImU32 fg, ImU32 sub) {
    const float s = p.s, full = 45.0f, by = y + 30 * s, now = h.roll * h.leanSide, end = h.leanEnd * h.leanSide;
    auto at = [&](float deg) { return x + w * std::clamp(deg / full, 0.0f, 1.0f); };
    auto degrees = [](float v) { return std::to_string(static_cast<int>(std::lround(v))) + "\xC2\xB0"; };
    p.text(ImVec2(x, y), degrees(now), 20, fg);
    const std::string landing = Tr(Str::LeanLanding, degrees(end), degrees(h.leanMin) + " - " + degrees(h.leanMax));
    p.text(ImVec2(x + w - p.measure(landing, 16).x, y + 3 * s), landing, 16, sub);
    p.box(ImVec2(x, by), ImVec2(x + w, by + 14 * s), kInk, 4);
    p.box(ImVec2(at(h.leanMin), by), ImVec2(at(h.leanMax), by + 14 * s), kGo, 0);
    p.box(ImVec2(at(now) - 2 * s, by - 3 * s), ImVec2(at(now) + 2 * s, by + 17 * s), kText, 1);
    p.dl->AddCircleFilled(ImVec2(at(end), by + 7 * s), 7 * s, kInk, 20);
    p.dl->AddCircle(ImVec2(at(end), by + 7 * s), 7 * s, kText, 20, 3 * s);
}

// 30 x 20, same order as Lang::kCodes. Portuguese is written the Brazilian way.
void Flag(const Painter& p, ImVec2 a, int language) {
    const float s = p.s, w = 30 * s, h = 20 * s;
    const ImVec2 b(a.x + w, a.y + h), c((a.x + b.x) / 2, (a.y + b.y) / 2);
    constexpr ImU32 white = Rgba(255, 255, 255);
    auto part = [&](float x0, float y0, float x1, float y1, ImU32 col) { p.dl->AddRectFilled(ImVec2(a.x + x0 * w, a.y + y0 * h), ImVec2(a.x + x1 * w, a.y + y1 * h), col); };
    auto bars = [&](ImU32 l, ImU32 m, ImU32 r) { part(0, 0, 1 / 3.0f, 1, l); part(1 / 3.0f, 0, 2 / 3.0f, 1, m); part(2 / 3.0f, 0, 1, 1, r); };
    p.dl->PushClipRect(a, b, true);
    switch (language) {
    case 0:
        part(0, 0, 1, 1, Rgba(1, 33, 105));
        for (ImU32 col : { white, Rgba(200, 16, 46) }) {
            const float t = (col == white ? 4.0f : 1.6f) * s;
            p.dl->AddLine(a, b, col, t);
            p.dl->AddLine(ImVec2(a.x, b.y), ImVec2(b.x, a.y), col, t);
        }
        part(0, 0.32f, 1, 0.68f, white);
        part(0.38f, 0, 0.62f, 1, white);
        part(0, 0.40f, 1, 0.60f, Rgba(200, 16, 46));
        part(0.43f, 0, 0.57f, 1, Rgba(200, 16, 46));
        break;
    case 1: bars(Rgba(0, 35, 149), white, Rgba(237, 41, 57)); break;
    case 2: part(0, 0, 1, 1, Rgba(198, 11, 30)); part(0, 0.25f, 1, 0.75f, Rgba(255, 196, 0)); break;
    case 3: part(0, 0, 1, 1 / 3.0f, Rgba(0, 0, 0)); part(0, 1 / 3.0f, 1, 2 / 3.0f, Rgba(221, 0, 0)); part(0, 2 / 3.0f, 1, 1, Rgba(255, 206, 0)); break;
    case 4: bars(Rgba(0, 146, 70), white, Rgba(206, 43, 55)); break;
    default:
        part(0, 0, 1, 1, Rgba(0, 156, 59));
        p.dl->AddQuadFilled(ImVec2(c.x, a.y + 2 * s), ImVec2(b.x - 3 * s, c.y), ImVec2(c.x, b.y - 2 * s), ImVec2(a.x + 3 * s, c.y), Rgba(255, 223, 0));
        p.dl->AddCircleFilled(c, 4.6f * s, Rgba(0, 39, 118), 20);
        p.dl->AddLine(ImVec2(c.x - 4.4f * s, c.y - 0.8f * s), ImVec2(c.x + 4.4f * s, c.y + 1.2f * s), white, 1.2f * s);
    }
    p.dl->PopClipRect();
    p.dl->AddRect(a, b, Rgba(255, 255, 255, 90), 0, 0, std::max(1.0f, s));
}

// The menu's keys on what the player is holding, empty for none.
struct NavKeys { std::string up, down, left, right, accept, back; bool pad, playStation; };

// "Navigate / select / close"
void NavHints(const Painter& p, float x, float cy, const NavKeys& k, const std::string& select) {
    const float s = p.s;
    auto label = [&](const std::string& t) { x += 3 * s; p.text(ImVec2(x, cy - p.measure(t, 16).y / 2), t, 16, kMuted); x += p.measure(t, 16).x + 24 * s; };
    auto cap = [&](const std::string& key) { x += KeyCap(p, x, cy, key, k.playStation) + 5 * s; };
    if (k.up == "XboxTypeS_DPad_Up" && k.down == "XboxTypeS_DPad_Down" && k.left == "XboxTypeS_DPad_Left" && k.right == "XboxTypeS_DPad_Right") {
        Arrow(p, ImVec2(x + 12 * s, cy), Dir::None, true);
        x += 29 * s;
        label(Tr(Str::KeyNavigate));
    } else if (!k.up.empty() || !k.down.empty()) {
        for (const auto* key : { &k.up, &k.down }) if (!key->empty()) cap(*key);
        label(Tr(Str::KeyNavigate));
    }
    if (!k.accept.empty()) { cap(k.accept); label(select); }
    if (!k.back.empty()) cap(k.back);
    else if (!k.pad) cap("Escape"); // always closes
    else return;
    label(Tr(Str::KeyClose));
}

std::string BestText(float best) {
    return best >= 0.99f ? Tr(Str::Mastered) : best > 0.0f ? Tr(Str::CleanAt, SpeedText(best)) : "";
}

} // namespace

namespace {

std::string BuiltInText(const TitanTrainerData::Drill& d) {
    static const std::pair<const char*, Str> ids[] = {
        { "01_lean_dash", Str::L1 }, { "02_free_dash", Str::L2 }, { "03_zigzag", Str::L3 }, { "04_keep_rocking", Str::L4 },
        { "05_supersonic", Str::L5 }, { "06_endless", Str::L6 }, { "07_turn", Str::L7 }, { "titan_1_acceleration", Str::T1 }, { "titan_2_supersonic", Str::T2 },
        { "titan_3_turn", Str::T3 }, { "titan_4_longest", Str::T4 },
    };
    for (const auto& [id, str] : ids) if (d.id == id) return Tr(str);
    return d.name + "|" + d.summary;
}

} // namespace

std::string LessonName(const TitanTrainerData::Drill& d) {
    const std::string t = BuiltInText(d);
    return t.substr(0, t.find('|'));
}

std::string LessonSummary(const TitanTrainerData::Drill& d) {
    const std::string t = BuiltInText(d);
    return t.substr(t.find('|') + 1);
}

// ---------------------------------------------------------------------------
// BakkesMod window plumbing
// ---------------------------------------------------------------------------

std::string TitanTrainer::GetMenuName() { return "titantrainer"; }
std::string TitanTrainer::GetMenuTitle() { return "TitanTrainer"; }
std::string TitanTrainer::GetPluginName() { return "TitanTrainer"; }
void TitanTrainer::SetImGuiContext(uintptr_t ctx) { ImGui::SetCurrentContext(reinterpret_cast<ImGuiContext*>(ctx)); }
// Keeps the keyboard and the mouse from the game while the menu is open, wherever the mouse is, and until the key
// that closed it is up.
bool TitanTrainer::ShouldBlockInput() {
    static std::atomic<bool> held{ false };
    if (UiOpen()) held = true;
    else if (held) {
        bool down = false;
        for (int vk : { VK_ESCAPE, VK_RETURN, VK_SPACE, VK_LBUTTON }) down |= (GetAsyncKeyState(vk) & 0x8000) != 0;
        down |= UiCloseKeyDown();
        if (!down) held = false;
    }
    return held;
}
bool TitanTrainer::IsActiveOverlay() { return UiOpen(); } // measured in game: true shows a mouse cursor, which the HUD must not

// When somebody else toggles the window ("togglemenu titantrainer", Escape), they mean the menu, not the HUD.
void TitanTrainer::OnOpen() {
    windowOpen_ = true;
    if (toggleExpected_.exchange(false)) return;
    if (!menuVisible_) menuSelected_ = selected_;
    menuVisible_ = true;
}

void TitanTrainer::OnClose() {
    windowOpen_ = false;
    if (toggleExpected_.exchange(false)) return;
    if (capture_.exchange(Capture::None) != Capture::None || Now() - captureSeen_ < 0.3) { keepPage_ = menuVisible_.load(); return; } // Escape while choosing a key only forgets that
    if (menuVisible_ && newsOpen_) { newsOpen_ = false; keepPage_ = true; return; }
    if (menuVisible_ && langOpen_) { langOpen_ = false; keepPage_ = true; return; } // Escape goes back one step
    if (menuVisible_ && page_ == Page::Layout) {
        if (layoutPanel_) layoutPanel_ = false;
        else page_ = Page::Look;
        keepPage_ = true;
        return;
    }
    if (listOpen_) listOpen_ = false;
    else {
        menuVisible_ = !menuVisible_ && (running_ || home_ || inFreeplay_);
        if (menuVisible_) menuSelected_ = selected_;
    }
}

void TitanTrainer::Render() {
    UseFonts();
    // Run by the renderer before it draws the first window: only then is the game's picture attached to the graphics card.
    if (photo_ == Photo::WithCar || photo_ == Photo::WithoutCar)
        ImGui::GetBackgroundDrawList()->AddCallback([](const ImDrawList*, const ImDrawCmd* cmd) { static_cast<TitanTrainer*>(cmd->UserCallbackData)->TakePhoto(); }, this);
    Actions todo;
    HudState hud;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        if (unloading_) return;
        hud = hud_;
        const ImVec2 scr = ImGui::GetIO().DisplaySize;
        uiScale_ = std::clamp(scr.y / 1080.0f, 0.7f, 2.2f);
        menuScale_ = std::min({ uiScale_ * look_.at(Element::Menu).size, (scr.x - 8) / kMenuW, (scr.y - 8) / kMenuH });
        UsePalette(look_);
        if (capture_ != Capture::None) menuKeyArmed_ = false; // the next key is the one being chosen
        else if (UiOpen()) { // the keyboard comes through ImGui; Escape is handled by BakkesMod, which closes the window
            for (Nav n : { Nav::Up, Nav::Down, Nav::Left, Nav::Right, Nav::Accept, Nav::Back, Nav::PrevTab, Nav::NextTab }) {
                const auto a = static_cast<Action>(static_cast<int>(Action::NavUp) + static_cast<int>(n));
                if (UiKeyPressed(a, n < Nav::Accept)) { usingPad_ = false; PushNav(n); }
            }
            if (menuVisible_) ReadQuickKeys();
            const ImVec2 m = ImGui::GetIO().MouseDelta;
            if (m.x != 0.0f || m.y != 0.0f) usingPad_ = false;
            if (MenuKeyReleased()) menuVisible_ = listOpen_ = false;
        }
        // One thing at a time: the HUD makes room for the menu or the lesson list.
        if (menuVisible_ && page_ == Page::Layout && !keepPage_ && ImGui::GetFrameCount() != menuFrame_ + 1) page_ = Page::Packs; // closed from there, and open again
        if (menuVisible_ && page_ == Page::Layout) DrawLayout(todo);
        else if (menuVisible_) DrawMenu(todo);
        else if (hud.visible && listOpen_) DrawLessonPicker(todo);
        else if (hud.visible) DrawHud(hud);
        else if (hud.menuHint) DrawMenuHint();
        else if (home_) DrawHomeButton();
        if (lookChanged_ && !ImGui::IsMouseDown(0)) SaveLook(todo);
        else if (lookSavedAt_ != 0.0 && Now() - lookSavedAt_ > 1.0) { lookSavedAt_ = 0.0; todo.push_back([this] { cvarManager->executeCommand("writeconfig", false); }); }
    }
    for (auto& fn : todo) gameWrapper->Execute([fn](GameWrapper*) { fn(); });
}

void TitanTrainer::RenderSettings() {
    ImGui::TextWrapped("%s", Lang::Raw(Str::Subtitle));
    ImGui::Spacing();
    if (ImGui::Button(Lang::Raw(Str::OpenMenu), ImVec2(260, 44))) gameWrapper->Execute([this](GameWrapper*) { if (!menuVisible_) ToggleMenu(); });
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    DrawBindSettings();
    ImGui::Spacing();
    bool home = homeWanted_;
    if (ImGui::Checkbox(Lang::Raw(Str::HomeButton), &home)) gameWrapper->Execute([this, home](GameWrapper*) { cvarManager->getCvar("tt_menubutton").setValue(home); });
}

// ---------------------------------------------------------------------------
// Main menu button
// ---------------------------------------------------------------------------

namespace {
// Next row of the game's list, below Quit. 1080p pixels from the left edge.
constexpr float kHomeX = 34, kHomeY = 843, kHomeW = 340, kHomeH = 43, kHomeSlant = 9;
}

// Game thread.
bool TitanTrainer::MouseOnHomeButton() const {
    float x, y;
    if (!GameMenu::Mouse(*gameWrapper, x, y)) return false;
    const float s = gameWrapper->GetScreenSize().Y / 1080.0f;
    return x >= kHomeX * s && x <= (kHomeX + kHomeW) * s && y >= kHomeY * s && y <= (kHomeY + kHomeH) * s;
}

void TitanTrainer::DrawHomeButton() {
    const float s = ImGui::GetIO().DisplaySize.y / 1080.0f;
    const Painter p{ ImGui::GetBackgroundDrawList(), s };
    const bool pad = usingPad_, hot = !pad && homeHovered_;
    const float x0 = kHomeX * s, x1 = (kHomeX + kHomeW) * s, y0 = kHomeY * s, y1 = (kHomeY + kHomeH) * s, k = kHomeSlant * s, cy = (y0 + y1) / 2;
    const ImVec2 row[4] = { ImVec2(x0 + k, y0), ImVec2(x1, y0), ImVec2(x1 - k, y1), ImVec2(x0, y1) };
    p.dl->AddConvexPolyFilled(row, 4, hot ? kAccent : Rgba(20, 24, 34, 240));
    const ImVec2 edge[4] = { ImVec2(x0 + k, y0), ImVec2(x0 + k + 7 * s, y0), ImVec2(x0 + 7 * s, y1), ImVec2(x0, y1) };
    p.dl->AddConvexPolyFilled(edge, 4, kAccent);
    const std::string name = "TITAN TRAINER";
    p.text(ImVec2(x0 + 24 * s, cy - p.measure(name, 23).y / 2), name, 23, hot ? kInk : kText);
    if (const std::string key = KeyOf(Action::Home, pad); !key.empty()) KeyCap(p, x1 - 18 * s - KeyCap(p, 0, 0, key, playStation_, false), cy, key, playStation_);
}

// ---------------------------------------------------------------------------
// HUD
// ---------------------------------------------------------------------------

// Top left corner of something on the screen: its usual place (the point of it at ax, ay: 0 left or top, 1 right or
// bottom), moved as the player wants, but never off the screen.
ImVec2 TitanTrainer::Place(Element e, ImVec2 size, ImVec2 usual, float ax, float ay) {
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    const Spot& spot = look_.at(e);
    const ImVec2 raw(usual.x + spot.x * uiScale_ - ax * size.x, usual.y + spot.y * uiScale_ - ay * size.y);
    const ImVec2 a(std::floor(std::clamp(raw.x, 0.0f, std::max(0.0f, scr.x - size.x))), std::floor(std::clamp(raw.y, 0.0f, std::max(0.0f, scr.y - size.y))));
    placed_[static_cast<int>(e)] = { a, ImVec2(a.x + size.x, a.y + size.y), raw, true };
    return a;
}

// Always there in Free Play, so small and see-through.
void TitanTrainer::DrawMenuHint() {
    std::string key = usingPad_ ? bindPad_ : bindKeyboard_;
    if (placing_ && key.empty()) key = usingPad_ ? "XboxTypeS_RightThumbStick" : "F7"; // something to move
    if (key.empty() || !Shown(Element::Hint)) return;
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    const Painter p{ ImGui::GetBackgroundDrawList(), uiScale_ * 0.85f * look_.at(Element::Hint).size };
    const float s = p.s, cap = KeyCap(p, 0, 0, key, playStation_, false);
    const std::string text = Tr(Str::KeyMenu) + (newsUnseen_ ? "  \xC2\xB7  " + Tr(Str::NewsTitle) : "");
    const ImVec2 m = p.measure(text, 15);
    const float w = cap + m.x + 28 * s;
    const ImVec2 at = Place(Element::Hint, ImVec2(w, 32 * s), ImVec2(scr.x / 2, scr.y - 8.5f * uiScale_), 0.5f, 1.0f);
    const float x = at.x, cy = at.y + 16 * s;
    p.box(ImVec2(x, cy - 16 * s), ImVec2(x + w, cy + 16 * s), Rgba(10, 14, 24, 110), 16);
    KeyCap(p, x + 10 * s, cy, key, playStation_);
    p.text(ImVec2(x + cap + 18 * s, cy - m.y / 2), text, 15, Rgba(235, 240, 250, 190));
}

void TitanTrainer::DrawHud(const HudState& h) {
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    const float u = uiScale_, mid = scr.x / 2;
    auto painter = [&](Element e) { return Painter{ ImGui::GetBackgroundDrawList(), u * look_.at(e).size }; };
    const bool demo = h.phase == Phase::Demo;
    using Tone = HudState::Tone;

    // --- Label above the demo car
    if (h.ghostVisible) {
        const Painter p{ ImGui::GetBackgroundDrawList(), u };
        const float s = u;
        const ImVec2 c(h.ghostX, h.ghostY), m = p.measure(Tr(Str::DemoCar), 15);
        p.box(ImVec2(c.x - m.x / 2 - 12 * s, c.y - 14 * s), ImVec2(c.x + m.x / 2 + 12 * s, c.y + 14 * s), kWait, 14);
        p.textMid(c, Tr(Str::DemoCar), 15, kInk);
    }

    // --- Lesson card: name, mode, the whole combo, car speed
    if (Shown(Element::Card)) {
        const Painter p = painter(Element::Card);
        const float s = p.s;
        size_t first = 0, count = std::min<size_t>(h.tiles.size(), 11);
        if (h.tiles.size() > count) { // long Titan chains scroll
            size_t cur = 0;
            for (size_t i = 0; i < h.tiles.size(); ++i) if (h.tiles[i].state == HudState::TileState::Current) cur = i;
            first = std::min(cur > 5 ? cur - 5 : 0, h.tiles.size() - count);
        }
        const std::string mode = !h.lesson ? Tr(Str::ChipTitan, SpeedText(h.gameSpeed)) : h.yourMove ? Tr(Str::ChipYourTurn) : demo ? Tr(Str::ChipDemo) : Tr(Str::ChipPractice, SpeedText(h.gameSpeed));
        const float tile = 48, tilesW = count * (tile + 8) * s - 8 * s;
        const float cw = std::max({ tilesW + 40 * s, p.measure(h.name, 20).x + p.measure(mode, 15).x + 190 * s, 520 * s });
        const float ch = 146 * s;
        const ImVec2 at = Place(Element::Card, ImVec2(cw, ch), ImVec2(mid, 20 * u), 0.5f, 0.0f);
        const float x = at.x, y = at.y;
        p.card(ImVec2(x, y), ImVec2(x + cw, y + ch));
        Badge(p, ImVec2(x + 34 * s, y + 28 * s), 13, h.number, 0.0f, true);
        p.text(ImVec2(x + 58 * s, y + 17 * s), h.name, 20, kText);
        float right = x + cw - 18 * s;
        right -= p.chip(right, y + 28 * s, mode, h.yourMove ? kWait : demo ? kAccent : kGo, kInk, true) + 14 * s;
        if (!demo) for (int i = 2; i >= 0; --i, right -= 16 * s) // clean chains in a row: 3 raise the speed
            p.dl->AddCircleFilled(ImVec2(right - 5 * s, y + 28 * s), 5 * s, i < h.streak ? kGo : kSurfaceHi, 16);
        Dashes(p, ImVec2(x + (cw - tilesW) / 2, y + 54 * s), h.tiles, tile, first, count);

        const float bx = x + 20 * s, bw = cw - 40 * s - 112 * s, by = y + 124 * s;
        const float fill = std::clamp(h.carSpeed / 2300.0f, 0.0f, 1.0f);
        const bool supersonic = h.carSpeed >= 2200.0f;
        p.box(ImVec2(bx, by - 3 * s), ImVec2(bx + bw, by + 3 * s), kSurfaceHi, 3);
        if (fill > 0.01f) p.box(ImVec2(bx, by - 3 * s), ImVec2(bx + bw * fill, by + 3 * s), supersonic ? kGo : kAccent, 3);
        p.box(ImVec2(bx + bw * 2200 / 2300 - 1 * s, by - 7 * s), ImVec2(bx + bw * 2200 / 2300 + 1 * s, by + 7 * s), kText, 0);
        const std::string sp = supersonic ? Tr(Str::Supersonic) : std::to_string(static_cast<int>(h.carSpeed)) + " uu/s";
        p.text(ImVec2(x + cw - 20 * s - p.measure(sp, 14).x, by - 9 * s), sp, 14, supersonic ? kGo : kMuted);
    }

    // --- What to do now. The whole card changes colour so it can be read without looking away from the car.
    if (!h.title.empty() && Shown(Element::Coach)) {
        const Painter p = painter(Element::Coach);
        const float s = p.s;
        ImU32 bg = kBg, fg = kText, sub = kMuted, edge = kLine;
        if (h.tone == Tone::Go || h.tone == Tone::Good) { bg = edge = kGo; fg = sub = kInk; }
        else if (h.tone == Tone::Wait) { bg = edge = kWait; fg = sub = kInk; }
        else if (h.tone == Tone::Bad) { bg = Rgba(74, 18, 28, 240); edge = kBad; sub = kText; }
        else if (h.tone == Tone::Info) edge = kAccent;
        const bool icon = h.icon != Icon::None;
        const float pad = 26 * s, iconW = icon ? 66 * s : 0, wrap = 760 * s;
        const ImVec2 t = p.measure(h.title, 34), dt = Rich(p, t, h.detail, 20, 0, playStation_, wrap, false), nt = p.measure(h.note, 18);
        const float gauge = h.leanGauge ? 58 * s : 0.0f;
        const float w = std::max({ t.x, h.detail.empty() ? 0.0f : dt.x, h.note.empty() ? 0.0f : nt.x, (h.phase == Phase::Attempt || h.leanGauge ? 520 : 240) * s }) + pad * 2 + iconW;
        const float hh = 14 * s + t.y + (h.detail.empty() ? 0 : dt.y + 6 * s) + (h.note.empty() ? 0 : nt.y + 8 * s) + gauge + 14 * s;
        const ImVec2 at = Place(Element::Coach, ImVec2(w, hh), ImVec2(mid, 178 * u), 0.5f, 0.0f);
        const float px = at.x, py = at.y, tx = px + pad + iconW;
        p.box(ImVec2(px, py), ImVec2(px + w, py + hh), bg, 14);
        p.dl->AddRect(ImVec2(px, py), ImVec2(px + w, py + hh), edge, 14 * s, ImDrawCornerFlags_All, 2 * s);
        if (icon) p.icon(ImVec2(px + pad + 18 * s, py + hh / 2), 19 * s, h.icon, h.dir, h.tone == Tone::Go || h.tone == Tone::Wait ? kInk : kAccent);
        const float textW = w - pad * 2 - iconW;
        float ty = py + 14 * s;
        p.text(ImVec2(tx + (icon ? 0 : (textW - t.x) / 2), ty), h.title, 34, fg);
        ty += t.y + 6 * s;
        if (!h.detail.empty()) { Rich(p, ImVec2(tx + (icon ? 0 : (textW - dt.x) / 2), ty), h.detail, 20, sub, playStation_, wrap); ty += dt.y + 8 * s; }
        if (h.leanGauge) {
            LeanGauge(p, tx, ty + 6 * s, w - pad * 2 - iconW, h, fg, sub);
            ty += gauge;
        }
        if (!h.note.empty()) p.text(ImVec2(tx + (icon ? 0 : (textW - nt.x) / 2), ty), h.note, 18, h.tone == Tone::Bad ? kWait : h.tone == Tone::Neutral || h.tone == Tone::Info ? kMuted : kInk);
    }

    // --- Car lean
    if (Shown(Element::Lean)) {
        const Painter p = painter(Element::Lean);
        const float s = p.s, ah = 164 * s, aw = 190 * s;
        const ImVec2 at = Place(Element::Lean, ImVec2(aw, ah), ImVec2(24 * u, scr.y - 24 * u), 0.0f, 1.0f);
        const float ax = at.x, ay = at.y;
        p.card(at, ImVec2(ax + aw, ay + ah));
        const ImVec2 c(ax + 95 * s, ay + 80 * s);
        p.text(ImVec2(ax + 18 * s, ay + 12 * s), Tr(Str::Lean), 14, kMuted);
        const std::string deg = std::to_string(std::abs(static_cast<int>(std::lround(h.roll)))) + "\xC2\xB0";
        const bool aim = h.leanSide != 0.0f, inRange = h.roll * h.leanSide >= h.leanMin - 0.5f && h.roll * h.leanSide <= h.leanMax + 0.5f;
        p.text(ImVec2(ax + 172 * s - p.measure(deg, 20).x, ay + 8 * s), deg, 20, aim ? (inRange ? kGo : kWait) : kText);
        auto rot = [&](float px, float py, float a) {
            a /= 57.29578f;
            return ImVec2(c.x + (px * std::cos(a) - py * std::sin(a)) * s, c.y + (px * std::sin(a) + py * std::cos(a)) * s);
        };
        if (aim) { // the middle of the right range; the gauge of the instructions shows all of it
            const float a = (h.leanMin + h.leanMax) / 2 * h.leanSide;
            p.dl->AddLine(rot(-50, 43, a), rot(50, 43, a), inRange ? kGo : kWait, 3 * s);
        }
        const ImU32 body = h.contacts == 1 || h.contacts == 2 ? kGo : kText;
        p.car(c, 0.95f * s, h.roll, body == kGo ? kGo : 0); // green halo: a dash is possible with these wheels down
        if (h.contacts >= 0) p.textMid(ImVec2(c.x, ay + 150 * s), h.contacts == 1 ? Tr(Str::OneWheel) : Tr(Str::ManyWheels, std::to_string(h.contacts)), 14, body);
    }
    // --- Stick and buttons
    if (h.showInputs || placing_) {
        const Painter p = painter(Element::Controls);
        const float s = p.s, ah = 164 * s, aw = 400 * s;
        const ImVec2 at = Place(Element::Controls, ImVec2(aw, ah), ImVec2(224 * u, scr.y - 24 * u), 0.0f, 1.0f);
        const float ax = at.x - 190 * s, ay = at.y;
        p.card(at, ImVec2(at.x + aw, ay + ah));
        // Outline = what the demo does, filled = what you do.
        const ImVec2 c(ax + 252 * s, ay + 88 * s);
        const float r = 44 * s;
        p.text(ImVec2(ax + 208 * s, ay + 12 * s), Tr(Str::Stick), 14, kMuted);
        p.dl->AddCircleFilled(c, r, kSurface, 40);
        p.dl->AddCircle(c, r, kLine, 40, 2 * s);
        auto dot = [&](const HudState::Pad& pad) {
            float px = std::clamp(pad.x, -1.0f, 1.0f), py = std::clamp(pad.y, -1.0f, 1.0f);
            const float n = std::max(1.0f, std::hypot(px, py));
            return ImVec2(c.x + px / n * r * 0.72f, c.y - py / n * r * 0.72f);
        };
        const HudState::Pad& main = h.hasYou ? h.you : h.target;
        p.dl->AddCircleFilled(dot(main), 11 * s, h.hasYou ? kText : kWait, 24);
        if (h.hasYou && h.hasTarget) p.dl->AddCircle(dot(h.target), 15 * s, kWait, 24, 3 * s);
        const int rows = h.keys.roll.empty() ? 3 : 4;
        auto key = [&](int i, const char* label, const std::string& bound, bool on, bool wanted) {
            const float step = rows == 4 ? 31.0f : 38.0f;
            const ImVec2 a(ax + 324 * s, ay + (36 + i * step) * s), b(a.x + 128 * s, a.y + (step - 6) * s);
            p.box(a, b, on ? (h.hasYou ? kText : kWait) : kSurface, 8);
            if (h.hasYou && wanted) p.dl->AddRect(a, b, kWait, 8 * s, ImDrawCornerFlags_All, 3 * s);
            p.textMid(ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), label, 15, on ? kInk : kMuted, 116 * s);
            // The player's own keys, smaller when there is no room
            Painter small = p;
            ImVec2 m = Rich(p, b, bound, 15, kText, playStation_, 0, false);
            if (m.x > 118 * s) { small.anySize = true; small.s = s * 118 * s / m.x; m = Rich(small, b, bound, 15, kText, playStation_, 0, false); }
            Rich(small, ImVec2(b.x + 66 * s - m.x / 2, (a.y + b.y - m.y) / 2), bound, 15, kText, playStation_);
        };
        const HudState::Pad want = h.hasTarget ? h.target : HudState::Pad{};
        key(0, Lang::Raw(Str::BtnJump), h.keys.jump, main.jump, want.jump);
        key(1, Lang::Raw(Str::BtnSlide), h.keys.slide, main.slide, want.slide);
        key(2, Lang::Raw(Str::BtnGas), h.keys.gas, main.gas, want.gas);
        if (rows == 4) key(3, Lang::Raw(Str::BtnRoll), h.keys.roll, main.roll, want.roll);
        if (h.hasYou) {
            float lx = ax + 324 * s;
            p.dl->AddCircle(ImVec2(lx + 6 * s, ay + 20 * s), 6 * s, kWait, 16, 2.5f * s);
            p.text(ImVec2(lx + 17 * s, ay + 12 * s), Tr(Str::LegendDemo), 14, kMuted);
            lx += p.measure(Tr(Str::LegendDemo), 14).x + 30 * s;
            p.dl->AddCircleFilled(ImVec2(lx + 6 * s, ay + 20 * s), 6 * s, kText, 16);
            p.text(ImVec2(lx + 17 * s, ay + 12 * s), Tr(Str::LegendYou), 14, kMuted);
        }
    }

    // --- Keys of the lesson; an action without a key is left out
    struct Hint { std::string key, t; bool shared; };
    std::vector<Hint> hints;
    auto hint = [&](Action a, Str t) { if (const std::string key = KeyOf(a, usingPad_); !key.empty()) hints.push_back({ key, Tr(t), h.shared[static_cast<int>(a)] }); };
    hint(Action::Lessons, Str::KeyLessons);
    hint(Action::Switch, !h.lesson ? Str::KeyRestart : demo ? Str::Practice : Str::KeyDemo);
    hint(Action::Left, demo && h.lesson ? Str::KeyRestart : Str::KeySlower);
    hint(Action::Right, demo && h.lesson ? Str::KeySkip : Str::KeyFaster);
    const Painter p = painter(Element::Keys);
    const float s = p.s;
    auto widthOf = [&](const Painter& q) {
        float w = hints.empty() ? 0.0f : 10 * q.s;
        for (const auto& k : hints) w += KeyCap(q, 0, 0, k.key, playStation_, false) + q.measure(k.t, 16).x + 28 * q.s;
        return w;
    };
    const float bottom = scr.y - 15 * u;
    // The menu shortcut, apart from the controls of the lesson
    if (const std::string& key = usingPad_ ? bindPad_ : bindKeyboard_; !key.empty() && Shown(Element::MenuButton)) {
        const Painter q = painter(Element::MenuButton);
        const float z = q.s;
        const std::string text = Tr(Str::KeyMenu);
        const float cap = KeyCap(q, 0, 0, key, playStation_, false), w = cap + q.measure(text, 16).x + 38 * z;
        const bool alone = hints.empty() || !Shown(Element::Keys);
        const ImVec2 usual(alone ? mid : mid + widthOf(Painter{ q.dl, u }) / 2 + 14 * u, bottom);
        const ImVec2 a = Place(Element::MenuButton, ImVec2(w, 38 * z), usual, alone ? 0.5f : 0.0f, 1.0f), b(a.x + w, a.y + 38 * z);
        const float cy = a.y + 19 * z;
        q.box(a, b, kBg, 19);
        q.dl->AddRect(a, b, kAccent, 19 * z, ImDrawCornerFlags_All, 2 * z);
        KeyCap(q, a.x + 14 * z, cy, key, playStation_);
        q.text(ImVec2(a.x + cap + 22 * z, cy - q.measure(text, 16).y / 2), text, 16, kText);
    }
    if (hints.empty() || !Shown(Element::Keys)) return;
    const float total = widthOf(p);
    const ImVec2 at = Place(Element::Keys, ImVec2(total, 38 * s), ImVec2(mid, bottom), 0.5f, 1.0f);
    const float ky = at.y + 19 * s, middle = at.x + total / 2;
    float kx = at.x;
    p.box(ImVec2(kx, ky - 19 * s), ImVec2(kx + total, ky + 19 * s), kBg, 19);
    kx += 14 * s;
    if (!h.conflict.empty()) { // above, or below at the top of the screen
        const ImVec2 m = Rich(p, scr, h.conflict, 16, 0, playStation_, 0, false);
        const float w = m.x + 32 * s, hh = m.y + 8 * s, x = std::clamp(middle - w / 2, 0.0f, std::max(0.0f, scr.x - w));
        const float y0 = ky - 26 * s - hh < 0.0f ? ky + 26 * s : ky - 26 * s - hh;
        p.box(ImVec2(x, y0), ImVec2(x + w, y0 + hh), kWait, 10);
        Rich(p, ImVec2(x + 16 * s, y0 + 4 * s), h.conflict, 16, kInk, playStation_);
    }
    for (const auto& k : hints) {
        if (k.shared) p.box(ImVec2(kx - 4 * s, ky - 16 * s), ImVec2(kx + KeyCap(p, 0, 0, k.key, playStation_, false) + 4 * s, ky + 16 * s), kWait, 8);
        kx += KeyCap(p, kx, ky, k.key, playStation_) + 8 * s;
        const ImVec2 m = p.measure(k.t, 16);
        p.text(ImVec2(kx, ky - m.y / 2), k.t, 16, kText);
        kx += m.x + 20 * s;
    }
}

// Quick lesson list, opened during a lesson (Action::Lessons). Works with the controller, the keyboard and the mouse.
void TitanTrainer::DrawLessonPicker(Actions& todo) {
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    const float s = menuScale_, row = 50 * s, w = 640 * s;
    const int n = static_cast<int>(library_.size());
    const std::vector<Pack> packs = Packs();
    const float hh = 74 * s + n * row + packs.size() * 34 * s + 62 * s;
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), scr, Rgba(5, 8, 15, 170));

    auto start = [this, &todo](int i) { listOpen_ = false; todo.push_back([this, i] { Start(i); }); };
    int cursor = std::clamp<int>(listCursor_, 0, std::max(0, n - 1));
    for (Nav v : TakeNav()) {
        if (v == Nav::Up) cursor = (cursor + n - 1) % n;
        else if (v == Nav::Down) cursor = (cursor + 1) % n;
        else if (v == Nav::Accept) { start(cursor); break; }
        else if (v == Nav::Back) { listOpen_ = false; break; }
    }

    const float x = (scr.x - w) / 2, y = std::max(10 * s, (scr.y - hh) / 2);
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, hh), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    if (ImGui::Begin("TitanTrainer##list", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav)) {
        const Painter p{ ImGui::GetWindowDrawList(), s };
        const ImVec2 md = ImGui::GetIO().MouseDelta;
        p.box(ImVec2(x, y), ImVec2(x + w, y + hh), kBgMenu, 18);
        p.dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + hh), kLine, 18 * s, ImDrawCornerFlags_All, std::max(1.0f, s));
        p.text(ImVec2(x + 26 * s, y + 18 * s), Tr(Str::ChooseLesson), 28, kText);
        if (CloseButton(p, ImVec2(x + w - 36 * s, y + 36 * s))) listOpen_ = false;
        float ry = y + 66 * s;
        for (int i = 0; i < n; ++i, ry += row) {
            const auto& d = library_[i];
            if (i == 0 || library_[i - 1].pack != d.pack) {
                for (const Pack& pack : packs) if (pack.id == d.pack) p.text(ImVec2(x + 28 * s, ry + 10 * s), pack.name, 14, kMuted);
                ry += 34 * s;
            }
            ImGui::SetCursorScreenPos(ImVec2(x + 14 * s, ry));
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("row", ImVec2(w - 28 * s, row))) start(i);
            ImGui::PopID();
            if (ImGui::IsItemHovered() && (md.x != 0.0f || md.y != 0.0f)) cursor = i;
            const bool cur = i == cursor;
            if (cur) p.box(ImVec2(x + 14 * s, ry), ImVec2(x + w - 14 * s, ry + row - 4 * s), kSurfaceHi, 12);
            const float cy = ry + (row - 4 * s) / 2, best = BestSpeed(d.id);
            Badge(p, ImVec2(x + 42 * s, cy), 14, i + 1, best, cur);
            const std::string name = LessonName(d);
            p.text(ImVec2(x + 72 * s, cy - p.measure(name, 20).y / 2), name, 20, cur ? kText : kMuted);
            const std::string b = BestText(best);
            const ImVec2 m = p.measure(b, 15);
            p.text(ImVec2(x + w - 30 * s - m.x, cy - m.y / 2), b, 15, kGo);
        }
        NavHints(p, x + 28 * s, y + hh - 32 * s, { KeyOf(Action::NavUp, usingPad_), KeyOf(Action::NavDown, usingPad_), KeyOf(Action::NavLeft, usingPad_), KeyOf(Action::NavRight, usingPad_),
                      KeyOf(Action::Accept, usingPad_), KeyOf(Action::Back, usingPad_), usingPad_, playStation_ }, Tr(Str::KeyStart));
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    listCursor_ = cursor;
}

// ---------------------------------------------------------------------------
// Menu
// ---------------------------------------------------------------------------

namespace {

bool BigButton(const Painter& p, const char* label, ImVec2 size, bool primary, bool enabled = true, const char* id = nullptr) {
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    const bool clicked = ImGui::InvisibleButton(id ? id : label, size), hot = ImGui::IsItemHovered() && enabled;
    const bool hit = Focusable(clicked, p.s) && enabled;
    ImU32 bg = primary ? (hot ? kAccentHi : kAccent) : (hot ? kLine : kSurfaceHi);
    ImU32 fg = primary ? kInk : kText;
    if (!enabled) { bg = kSurface; fg = Fade(kMuted, 0.6f); }
    p.box(a, b, bg, 10);
    p.textMid(ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), label, 18, fg, size.x - 12 * p.s);
    return hit;
}

// A small - or + button.
bool StepButton(const Painter& p, const char* id, ImVec2 a, bool plus) {
    const float s = p.s;
    const ImVec2 c(a.x + 22 * s, a.y + 13 * s);
    ImGui::SetCursorScreenPos(a);
    const bool hit = Focusable(ImGui::InvisibleButton(id, ImVec2(44 * s, 26 * s)), s);
    p.box(a, ImVec2(a.x + 44 * s, a.y + 26 * s), ImGui::IsItemHovered() ? kLine : kSurfaceHi, 8);
    p.dl->AddLine(ImVec2(c.x - 6 * s, c.y), ImVec2(c.x + 6 * s, c.y), kText, 2 * s);
    if (plus) p.dl->AddLine(ImVec2(c.x, c.y - 6 * s), ImVec2(c.x, c.y + 6 * s), kText, 2 * s);
    return hit;
}

// A labelled switch, clickable over its whole row. Returns true when flipped.
bool Switch(const Painter& p, const char* label, bool on, float width) {
    const float s = p.s;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const bool hit = Focusable(ImGui::InvisibleButton(label, ImVec2(width, 32 * s)), s);
    const float cy = a.y + 16 * s, x1 = a.x + width;
    p.text(ImVec2(a.x, cy - p.measure(label, 17).y / 2), label, 17, ImGui::IsItemHovered() ? kText : kMuted);
    p.box(ImVec2(x1 - 44 * s, cy - 12 * s), ImVec2(x1, cy + 12 * s), on ? kAccent : kSurfaceHi, 12);
    p.dl->AddCircleFilled(ImVec2(on ? x1 - 12 * s : x1 - 32 * s, cy), 9 * s, on ? kInk : kMuted, 24);
    return hit;
}

// Row of exclusive choices. Returns the clicked index or -1.
int Segments(const Painter& p, const char* id, const std::vector<std::string>& items, int current, float width) {
    const float s = p.s, w = width / items.size(), hgt = 36 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    p.box(a, ImVec2(a.x + width, a.y + hgt), kSurface, 10);
    int clicked = -1;
    ImGui::PushID(id);
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        ImGui::SetCursorScreenPos(ImVec2(a.x + i * w, a.y));
        ImGui::PushID(i);
        if (Focusable(ImGui::InvisibleButton("seg", ImVec2(w, hgt)), s)) clicked = i;
        ImGui::PopID();
        const bool on = i == current;
        if (on) p.box(ImVec2(a.x + i * w + 3 * s, a.y + 3 * s), ImVec2(a.x + (i + 1) * w - 3 * s, a.y + hgt - 3 * s), kAccent, 8);
        p.textMid(ImVec2(a.x + (i + 0.5f) * w, a.y + hgt / 2), items[i], 16, on ? kInk : ImGui::IsItemHovered() ? kText : kMuted, w - 8 * s);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + hgt));
    ImGui::Dummy(ImVec2(width, 0));
    return clicked;
}

void Label(const Painter& p, const char* t, float px, ImU32 col, float wrap) {
    const ImVec2 a = ImGui::GetCursorScreenPos(), m = p.measure(t, px, wrap);
    p.text(a, t, px, col, wrap);
    ImGui::Dummy(ImVec2(std::max(1.0f, m.x), m.y));
}

} // namespace

std::vector<TitanTrainer::Pack> TitanTrainer::Packs() const {
    std::vector<Pack> out;
    for (int i = 0; i < static_cast<int>(library_.size()); ++i) {
        const auto& d = library_[i];
        auto it = std::find_if(out.begin(), out.end(), [&](const Pack& p) { return p.id == d.pack; });
        if (it == out.end()) {
            // A new pack only needs its text here; without one its id is shown.
            const std::string text = d.pack == "titan_dash" ? Tr(Str::PackTitan) : d.pack == "titan_replays" ? Tr(Str::PackReplays) : d.pack + "|";
            const size_t cut = text.find('|');
            out.push_back({ d.pack, text.substr(0, cut), text.substr(cut + 1), {} });
            it = out.end() - 1;
        }
        it->drills.push_back(i);
    }
    return out;
}

namespace {

// The moving picture of a lesson with rounded corners, or its first moves until it is there.
// Mirrored: a lesson leaning left is the same one seen in a mirror.
void DrawPreview(const Painter& p, ImVec2 a, ImVec2 b, const TitanTrainerData::Drill& d, bool moving, bool mirrored, float round, ImDrawCornerFlags corners = ImDrawCornerFlags_All) {
    const ImTextureID pic = Preview::Get(d.preview, moving);
    if (!pic) {
        p.dl->AddRectFilled(a, b, kSurfaceHi, round * p.s, corners);
        p.car(ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), (b.x - a.x) / 260, 26);
        return;
    }
    // Same shape as the box: cut the top of the picture rather than stretch it.
    const float cut = std::clamp(1.0f - (b.y - a.y) / (b.x - a.x) * 16.0f / 9.0f, 0.0f, 0.8f);
    const bool flip = mirrored && d.isLesson();
    p.dl->AddImageRounded(pic, a, b, ImVec2(flip ? 1.0f : 0.0f, cut), ImVec2(flip ? 0.0f : 1.0f, 1), 0xFFFFFFFF, round * p.s, corners);
}

std::vector<HudState::Tile> TilesOf(const TitanTrainerData::Drill& d, bool mirror) {
    std::vector<HudState::Tile> tiles;
    for (const auto& k : d.steps) {
        const Icon icon = k.action == "dash" ? Icon::Dash : k.action == "lean" ? Icon::Lean : k.action == "steer" ? Icon::Steer : Icon::Jump;
        Dir dir = icon == Icon::Lean ? Dir::R : DashCoach::DirFromCode(k.dir);
        if (mirror && d.isLesson() && dir != Dir::None) { float f, sd; DashCoach::DirVector(dir, f, sd); dir = DashCoach::DirFromStick(f, -sd); }
        tiles.push_back({ icon, dir, HudState::TileState::Idle });
    }
    return tiles;
}

} // namespace

void TitanTrainer::OpenLanguages(bool open) {
    langOpen_ = focus.covered = open;
    langCursor_ = Lang::current;
}

void TitanTrainer::ChooseLanguage(Actions& todo) {
    todo.push_back([this, l = langCursor_] { cvarManager->getCvar("tt_language").setValue(std::string(Lang::kCodes[l])); });
}

void TitanTrainer::DrawLanguages(Actions& todo, ImVec2 a, bool onButton) {
    static const char* const names[Lang::kCount] = { "English", "Fran\xC3\xA7" "ais", "Espa\xC3\xB1ol", "Deutsch", "Italiano", "Portugu\xC3\xAAs" };
    const float s = menuScale_, row = 42 * s, w = 216 * s;
    const ImVec2 size(w, Lang::kCount * row + 12 * s), md = ImGui::GetIO().MouseDelta;
    if (ImGui::IsMouseClicked(0) && !onButton && !ImGui::IsMouseHoveringRect(a, ImVec2(a.x + size.x, a.y + size.y), false)) langOpen_ = false;
    ImGui::SetNextWindowPos(a, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    if (ImGui::Begin("TitanTrainer##languages", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        const Painter p{ ImGui::GetWindowDrawList(), s };
        p.box(a, ImVec2(a.x + size.x, a.y + size.y), kSurface | 0xFF000000u, 12);
        p.dl->AddRect(ImVec2(a.x + s, a.y + s), ImVec2(a.x + size.x - s, a.y + size.y - s), kDim, 12 * s, ImDrawCornerFlags_All, 1.5f * s);
        for (int i = 0; i < Lang::kCount; ++i) {
            const ImVec2 r(a.x + 6 * s, a.y + 6 * s + i * row), e(a.x + w - 6 * s, r.y + row);
            const float cy = (r.y + e.y) / 2;
            ImGui::SetCursorScreenPos(r);
            ImGui::PushID(i);
            const bool hit = ImGui::InvisibleButton("language", ImVec2(e.x - r.x, row));
            ImGui::PopID();
            if (ImGui::IsItemHovered() && (md.x != 0.0f || md.y != 0.0f)) langCursor_ = i;
            if (i == langCursor_) p.box(r, e, kLine, 8);
            Flag(p, ImVec2(r.x + 12 * s, cy - 10 * s), i);
            p.text(ImVec2(r.x + 54 * s, cy - p.measure(names[i], 17).y / 2), names[i], 17, kText);
            if (i == Lang::current) p.check(ImVec2(e.x - 20 * s, cy), 10 * s, kGo);
            if (hit) { langCursor_ = i; ChooseLanguage(todo); langOpen_ = false; }
        }
    }
    ImGui::End();
}

void TitanTrainer::OpenPage(Page page) {
    langOpen_ = false;
    if (page >= Page::Keys && page_ < Page::Keys) pageBefore_ = page_;
    page_ = page;
    focus.id = 0;
    if (capture_ != Capture::None) capture_ = Capture::None;
}

void TitanTrainer::DrawMenu(Actions& todo) {
    const float s = menuScale_, side = 28 * s;
    const ImVec2 size(kMenuW * s, kMenuH * s), scr = ImGui::GetIO().DisplaySize;
    static bool wasOpen = false; // the window keeps its focus only while it stays open
    if (ImGui::GetFrameCount() != menuFrame_ + 1) wasOpen = false;
    const bool wasDrawn = wasOpen;
    menuFrame_ = ImGui::GetFrameCount();
    menuSelected_ = std::clamp(menuSelected_, 0, std::max(0, static_cast<int>(library_.size()) - 1));
    if (!wasOpen) { // during a lesson, straight to it
        if (!keepPage_.exchange(false)) {
            OpenPage(running_ ? Page::Lesson : Page::Packs);
            newsOpen_ = false;
            if (newsUnseen_.exchange(false)) { // once after an update
                newsOpen_ = true;
                newsTab_ = 0;
                todo.push_back([this] { cvarManager->getCvar("tt_news_seen").setValue(TITAN_TRAINER_NEWS); cvarManager->executeCommand("writeconfig", false); });
            }
        }
        focus.visible = usingPad_;
        wasOpen = true;
    }
    if (newsOpen_) { DrawNews(); return; }
    focus.begin();
    focus.covered = langOpen_;
    auto back = [this] {
        if (capture_ != Capture::None) capture_ = Capture::None;
        else if (page_ >= Page::Keys) OpenPage(pageBefore_);
        else if (page_ == Page::Lesson) OpenPage(library_[menuSelected_].isLesson() ? Page::Lessons : Page::Clips);
        else if (page_ == Page::Lessons) OpenPage(Page::Packs);
        else menuVisible_ = false;
    };
    if (focus.id && !focus.find(focus.id)) focus.id = 0;
    if (!focus.id && (page_ == Page::Lessons || page_ == Page::Clips)) if (const auto* r = focus.findRow(menuSelected_)) focus.id = r->id;
    const Page from = page_; // one button can be the shortcut of two pages
    for (Nav v : TakeNav()) {
        if (langOpen_) { // the list has the keys
            if (v == Nav::Up || v == Nav::Down) langCursor_ = (langCursor_ + (v == Nav::Up ? Lang::kCount - 1 : 1)) % Lang::kCount;
            else if (v == Nav::Accept) ChooseLanguage(todo);
            if (v == Nav::Accept || v == Nav::Back || v == Nav::MenuLang) OpenLanguages(false);
            continue;
        }
        switch (v) {
        case Nav::Up: focus.move(0, -1, menuSelected_); break;
        case Nav::Down: focus.move(0, 1, menuSelected_); break;
        case Nav::Left: case Nav::Right: {
            const int dx = v == Nav::Right ? 1 : -1;
            const Focus::Item* on = focus.visible ? focus.find(focus.id) : nullptr;
            if (on && on->slider) focus.slide += dx;
            else focus.move(dx, 0, menuSelected_);
            break;
        }
        case Nav::Accept:
            if (focus.visible) focus.accept = focus.id;
            focus.visible = true;
            break;
        case Nav::Back: back(); break;
        case Nav::PrevTab: case Nav::NextTab:
            if (page_ == Page::Packs || page_ == Page::Clips) OpenTab(v == Nav::NextTab);
            else if (page_ == Page::Lesson) StepLesson(v == Nav::NextTab ? 1 : -1);
            else if (page_ == Page::Look) focus.enter(v == Nav::NextTab ? 2 : 1);
            break;
        case Nav::Hide: // the shortcut of its main button
            if (from == Page::Look) { OpenPage(Page::Layout); layoutPanel_ = false; }
            break;
        case Nav::MenuLook: if (from != Page::Look) OpenPage(Page::Look); break;
        case Nav::MenuKeys: if (from != Page::Keys) OpenPage(Page::Keys); break;
        case Nav::MenuLang: OpenLanguages(true); break;
        case Nav::MenuNews: newsOpen_ = true; newsTab_ = 0; break;
        case Nav::Warnings:
            if (from == Page::Keys) todo.push_back([this, on = !conflictsShown_] { cvarManager->getCvar("tt_conflicts").setValue(on); cvarManager->executeCommand("writeconfig", false); });
            break;
        default: break;
        }
    }
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    // It can be dragged, and stays where it was left.
    const bool dragging = wasDrawn && ImGui::IsMouseDown(0);
    if (!dragging) ImGui::SetNextWindowPos(Place(Element::Menu, size, ImVec2(scr.x / 2, scr.y / 2), 0.5f, 0.5f), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 18 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 6 * s));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kBgMenu);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Rgba(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, kLine);
    if (ImGui::Begin("TitanTrainer##menu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav)) {
        const Painter p{ ImGui::GetWindowDrawList(), s };
        const ImVec2 o = ImGui::GetWindowPos();
        if (dragging && (o.x != menuPos_.x || o.y != menuPos_.y)) {
            Spot& spot = look_.at(Element::Menu);
            // Where it will be once let go: always whole on the screen.
            spot.x = (std::clamp(o.x, 0.0f, std::max(0.0f, scr.x - size.x)) + size.x / 2 - scr.x / 2) / uiScale_;
            spot.y = (std::clamp(o.y, 0.0f, std::max(0.0f, scr.y - size.y)) + size.y / 2 - scr.y / 2) / uiScale_;
            lookChanged_ = true;
        }
        menuPos_ = o;
        const Page page = page_; // a click changes it for the next frame
        const std::vector<Pack> packs = Packs();
        const Pack* pack = nullptr;
        for (const Pack& k : packs) if (!library_.empty() && k.id == library_[menuSelected_].pack) pack = &k;

        // What the page is about, with an arrow to the one before
        std::string title = "TitanTrainer", sub = Tr(Str::Subtitle);
        const std::string replays = Tr(Str::PackReplays);
        if (page == Page::Clips) sub = replays.substr(replays.find('|') + 1);
        else if (page == Page::Keys) { title = Tr(Str::BindKeys); sub = Tr(Str::KeysHelp); }
        else if (page == Page::Look) { title = Tr(Str::LookButton); sub = Tr(Str::LookHelp); }
        else if (pack && page != Page::Packs) {
            title = page == Page::Lesson ? LessonName(library_[menuSelected_]) : pack->name;
            sub = page == Page::Lesson ? pack->name : pack->summary;
        }
        // The page first: it chooses where the focus starts
        ImGui::SetCursorScreenPos(ImVec2(o.x + side, o.y + 104 * s));
        const ImVec2 room(size.x - 2 * side, size.y - 160 * s);
        ImGui::BeginChild("page", ImVec2(room.x + side - 6 * s, room.y), false, ImGuiWindowFlags_NoNav);
        if (library_.empty()) Label({ ImGui::GetWindowDrawList(), s }, loadReport_.c_str(), 16, kBad, room.x);
        else if (page == Page::Packs || page == Page::Clips) { DrawTabs(room.x); page == Page::Packs ? DrawPacks(room.x) : DrawPackLessons(room.x); }
        else if (page == Page::Lessons) DrawPackLessons(room.x);
        else if (page == Page::Lesson) DrawLessonPage(todo, room);
        if (page == Page::Keys) DrawKeysPage(todo, room.x);
        else if (page == Page::Look) DrawLookPage(todo, room.x);
        ImGui::EndChild();

        float tx = o.x + side;
        if (page != Page::Packs && page != Page::Clips) {
            const ImVec2 c(tx + 20 * s, o.y + 46 * s);
            ImGui::SetCursorScreenPos(ImVec2(c.x - 20 * s, c.y - 20 * s));
            if (Focusable(ImGui::InvisibleButton("back", ImVec2(40 * s, 40 * s)), s)) back();
            p.dl->AddCircleFilled(c, 20 * s, ImGui::IsItemHovered() ? kLine : kSurfaceHi, 28);
            p.arrow(c, 9 * s, Dir::L, kText);
            tx += 56 * s;
        }
        const float titleW = size.x - (tx - o.x) - 560 * s;
        p.text(ImVec2(tx, o.y + 18 * s), title, p.fit(title, 30, titleW), kText);
        p.text(ImVec2(tx, o.y + 56 * s), sub, p.fit(sub, 16, titleW), kMuted);

        // Display, keys, language, close: each with its shortcut
        int conflicts = 0;
        if (conflictsShown_) for (int t = kMenuShortcut; t <= static_cast<int>(Action::Right); ++t) for (bool pad : { false, true }) conflicts += !Conflict(t, pad).empty();
        auto button = [&](const char* id, float right, float w, const std::string& text, Nav quick, bool on, bool flag) {
            const ImVec2 a(o.x + size.x - (right + w) * s, o.y + 28 * s), b(a.x + w * s, a.y + 36 * s);
            const float cy = (a.y + b.y) / 2;
            ImGui::SetCursorScreenPos(a);
            const bool hit = Focusable(ImGui::InvisibleButton(id, ImVec2(b.x - a.x, b.y - a.y)), s);
            p.box(a, b, on ? kAccent : ImGui::IsItemHovered() ? kLine : kSurfaceHi, 10);
            float x = a.x + 10 * s;
            if (const std::string key = QuickKey(quick, usingPad_); !key.empty() && !(quick == Nav::MenuLook && on)) x += KeyCap(p, x, cy, key, playStation_) + 6 * s;
            if (flag) { Flag(p, ImVec2(x, cy - 10 * s), Lang::current); x += 34 * s; }
            p.textMid(ImVec2((x + b.x - 8 * s) / 2, cy), text, 16, on ? kInk : kText, b.x - 8 * s - x);
            return hit;
        };
        if (button("look", 380, 164, Tr(Str::LookButton), Nav::MenuLook, page == Page::Look, false)) OpenPage(Page::Look);
        if (button("keys", 214, 156, Tr(Str::KeysButton), Nav::MenuKeys, page == Page::Keys, false)) OpenPage(Page::Keys);
        if (conflicts) {
            const ImVec2 c(o.x + size.x - 216 * s, o.y + 30 * s);
            p.dl->AddCircleFilled(c, 11 * s, kWait, 24);
            p.textMid(c, "!", 16, kInk);
        }
        std::string code = Lang::kCodes[Lang::current];
        for (char& ch : code) ch = static_cast<char>(std::toupper(ch));
        const bool wasLangOpen = langOpen_;
        if (button("lang", 68, 136, code, Nav::MenuLang, langOpen_, true)) OpenLanguages(!langOpen_);
        const bool onLang = ImGui::IsMouseHoveringRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), false);
        if (CloseButton(p, ImVec2(o.x + size.x - 36 * s, o.y + 46 * s))) menuVisible_ = false;
        p.dl->AddLine(ImVec2(o.x, o.y + 90 * s), ImVec2(o.x + size.x, o.y + 90 * s), kLine);
        p.dl->AddLine(ImVec2(o.x, o.y + size.y - 48 * s), ImVec2(o.x + size.x, o.y + size.y - 48 * s), kLine);
        if (wasLangOpen && langOpen_) DrawLanguages(todo, ImVec2(o.x + size.x - 262 * s, o.y + 70 * s), onLang);
        NavHints(p, o.x + side, o.y + size.y - 24 * s, { KeyOf(Action::NavUp, usingPad_), KeyOf(Action::NavDown, usingPad_), KeyOf(Action::NavLeft, usingPad_), KeyOf(Action::NavRight, usingPad_),
                      KeyOf(Action::Accept, usingPad_), KeyOf(Action::Back, usingPad_), usingPad_, playStation_ }, Tr(Str::KeySelect));
        // What is new, with its shortcut, and the version
        const std::string version = "v" TITAN_TRAINER_VERSION;
        const std::string news = Tr(Str::NewsTitle), newsKey = QuickKey(Nav::MenuNews, usingPad_);
        const float fy = o.y + size.y - 24 * s, keyW = newsKey.empty() ? 0.0f : KeyCap(p, 0, 0, newsKey, playStation_, false) + 6 * s, newsW = p.measure(news, 15).x + keyW + 24 * s;
        const ImVec2 na(o.x + size.x - 16 * s - newsW, fy - 17 * s), nb(na.x + newsW, fy + 17 * s);
        ImGui::SetCursorScreenPos(na);
        if (Focusable(ImGui::InvisibleButton("news", ImVec2(newsW, nb.y - na.y)), s)) { newsOpen_ = true; newsTab_ = 0; }
        p.box(na, nb, ImGui::IsItemHovered() ? kLine : kSurfaceHi, 10);
        if (!newsKey.empty()) KeyCap(p, na.x + 10 * s, fy, newsKey, playStation_);
        p.textMid(ImVec2((na.x + 10 * s + keyW + nb.x - 14 * s) / 2, fy), news, 15, kText);
        const ImVec2 vm = p.measure(version, 14);
        p.text(ImVec2(na.x - 12 * s - vm.x, fy - vm.y / 2), version, 14, kMuted);
    }
    ImGui::End();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(5);
}

void TitanTrainer::DrawPacks(float width) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, pic = 420 * s, hgt = 236 * s;

    // Keys that would do two things at once: say it before anything else
    std::string clash;
    if (conflictsShown_) for (bool pad : { false, true })
        for (int t = kMenuShortcut; t <= static_cast<int>(Action::Right); ++t)
            if (const std::string game = Conflict(t, pad); !game.empty())
                clash += (clash.empty() ? "" : ", ") + KeyToken(t == kMenuShortcut ? (pad ? bindPad_ : bindKeyboard_) : KeyOf(static_cast<Action>(t), pad)) + " (" + game + ")";
    if (!clash.empty()) {
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const std::string text = Tr(Str::ConflictMenu, clash);
        const float textW = width - 200 * s;
        const ImVec2 m = Rich(p, a, text, 17, 0, playStation_, textW, false);
        const float h = std::max(m.y + 16 * s, 52 * s);
        p.box(a, ImVec2(a.x + width, a.y + h), Rgba(66, 50, 14), 12);
        p.dl->AddRect(a, ImVec2(a.x + width, a.y + h), kWait, 12 * s, ImDrawCornerFlags_All, 1.5f * s);
        Rich(p, ImVec2(a.x + 18 * s, a.y + (h - m.y) / 2), text, 17, kText, playStation_, textW);
        ImGui::SetCursorScreenPos(ImVec2(a.x + width - 160 * s, a.y + (h - 36 * s) / 2));
        if (BigButton(p, Lang::Raw(Str::ConflictChange), ImVec2(144 * s, 36 * s), true)) OpenPage(Page::Keys);
        ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h + 14 * s));
    }
    const ImVec2 o = ImGui::GetCursorScreenPos();
    float y = o.y;
    for (const Pack& pack : Packs()) {
        int lessons = 0, mastered = 0;
        for (int k : pack.drills) { lessons += library_[k].isLesson(); mastered += library_[k].isLesson() && BestSpeed(library_[k].id) >= 0.99f; }
        if (!lessons) continue; // clips have their own tab
        const ImVec2 a(o.x, y), b(o.x + width, y + hgt);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(pack.id.c_str());
        const bool clicked = ImGui::InvisibleButton("pack", ImVec2(width, hgt)), hovered = ImGui::IsItemHovered();
        if (y == o.y) focus.chooseNext = true;
        const bool open = Focusable(clicked, s);
        const bool active = Chosen(hovered);
        ImGui::PopID();
        if (open) {
            if (library_[menuSelected_].pack != pack.id) menuSelected_ = pack.drills.front();
            OpenPage(Page::Lessons);
        }
        p.box(a, b, active ? kSurfaceHi : kSurface, 14);
        DrawPreview(p, a, ImVec2(a.x + pic, b.y), library_[pack.drills.back()], active, mirror_, 14, ImDrawCornerFlags_Left);
        const float x0 = a.x + pic + 26 * s, x1 = b.x - 26 * s;
        p.text(ImVec2(x0, a.y + 24 * s), pack.name, 28, kText);
        p.text(ImVec2(x0, a.y + 66 * s), pack.summary, 18, kMuted, x1 - x0);
        // How far the player is
        const std::string count = Tr(Str::PackLessons, std::to_string(mastered), std::to_string(lessons));
        p.text(ImVec2(x0, b.y - 62 * s), count, 16, mastered == lessons ? kGo : kText);
        const float gap = 6 * s, part = (x1 - x0 - gap * (lessons - 1)) / lessons, by = b.y - 32 * s;
        for (int k = 0; k < lessons; ++k) { // one part per lesson, filled with its best speed
            const float px = x0 + k * (part + gap), best = BestSpeed(library_[pack.drills[k]].id);
            p.box(ImVec2(px, by), ImVec2(px + part, by + 8 * s), kDim, 4);
            if (best > 0.0f) p.box(ImVec2(px, by), ImVec2(px + part * best, by + 8 * s), kGo, 4);
        }
        y += hgt + 18 * s;
    }
    ImGui::SetCursorScreenPos(ImVec2(o.x, y));
    ImGui::Dummy(ImVec2(1, 1));
}

// Lessons to practise, and clips that only show what the bot does.
void TitanTrainer::DrawTabs(float width) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float cy = a.y + 18 * p.s, w = std::min(width, 460 * p.s);
    float x = a.x;
    if (const std::string key = KeyOf(Action::PrevTab, usingPad_); !key.empty()) x += KeyCap(p, x, cy, key, playStation_) + 10 * p.s;
    ImGui::SetCursorScreenPos(ImVec2(x, a.y));
    const int tab = Segments(p, "tabs", { Tr(Str::Learn), Tr(Str::WatchTitan) }, page_ == Page::Clips, w);
    if (const std::string key = KeyOf(Action::NextTab, usingPad_); !key.empty()) KeyCap(p, x + w + 10 * p.s, cy, key, playStation_);
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + 52 * p.s));
    if (tab >= 0) OpenTab(tab == 1);
}

void TitanTrainer::StepLesson(int by) {
    for (int i = menuSelected_ + by; i >= 0 && i < static_cast<int>(library_.size()); i += by)
        if (library_[i].pack == library_[menuSelected_].pack) { menuSelected_ = i; return; }
}
void TitanTrainer::OpenTab(bool clips) {
    const bool lesson = page_ == Page::Lesson && !library_.empty() && library_[menuSelected_].isLesson();
    if (library_.empty() || clips == (page_ == Page::Clips || (page_ == Page::Lesson && !lesson))) return; // already in it
    for (int i = 0; i < static_cast<int>(library_.size()); ++i) if (library_[i].isLesson() != clips) { menuSelected_ = i; break; }
    OpenPage(clips ? Page::Clips : Page::Packs);
}

void TitanTrainer::DrawPackLessons(float width) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    constexpr int kAcross = 3;
    const float s = p.s, gap = 16 * s, w = (width - gap * (kAcross - 1)) / kAcross, pic = w * 0.44f, hgt = pic + 52 * s;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    int n = 0;
    for (int i = 0; i < static_cast<int>(library_.size()); ++i) {
        const auto& d = library_[i];
        if (d.pack != library_[menuSelected_].pack) continue;
        const ImVec2 a(o.x + (n % kAcross) * (w + gap), o.y + 4 * s + (n / kAcross) * (hgt + gap)), b(a.x + w, a.y + hgt);
        ++n;
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        const bool clicked = ImGui::InvisibleButton("lesson", ImVec2(w, hgt)), hovered = ImGui::IsItemHovered();
        const bool open = Focusable(clicked, s, i);
        const bool active = Chosen(hovered);
        ImGui::PopID();
        if (open) { menuSelected_ = i; OpenPage(Page::Lesson); }
        p.box(a, b, active ? kSurfaceHi : kSurface, 12);
        DrawPreview(p, a, ImVec2(b.x, a.y + pic), d, active, mirror_, 12, ImDrawCornerFlags_Top);
        const float best = BestSpeed(d.id), cy = a.y + pic + 26 * s;
        Badge(p, ImVec2(a.x + 28 * s, cy), 13, n, best, active);
        const std::string name = LessonName(d);
        const float px = p.fit(name, 17, w - 64 * s);
        p.text(ImVec2(a.x + 52 * s, cy - p.measure(name, px).y / 2), name, px, kText);
    }
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + (n + kAcross - 1) / kAcross * (hgt + gap)));
    ImGui::Dummy(ImVec2(1, 1));
}

// The lesson: what it looks like on the left, what to do with it on the right.
void TitanTrainer::DrawLessonPage(Actions& todo, ImVec2 size) {
    const auto& d = library_[menuSelected_];
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, w = 540 * s, pic = w * 9 / 16;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    DrawPreview(p, a, ImVec2(a.x + w, a.y + pic), d, true, mirror_, 14);
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + pic + 18 * s));
    ImGui::BeginGroup();
    const std::vector<HudState::Tile> tiles = TilesOf(d, mirror_);
    const size_t shown = std::min<size_t>(tiles.size(), 10);
    const ImVec2 ta = ImGui::GetCursorScreenPos();
    const float used = Dashes(p, ta, tiles, 42, 0, shown);
    if (tiles.size() > shown) p.text(ImVec2(ta.x + used + 8 * s, ta.y + 12 * s), "+" + std::to_string(tiles.size() - shown), 16, kMuted);
    ImGui::Dummy(ImVec2(w, 52 * s));
    Label(p, LessonSummary(d).c_str(), 18, kText, w);
    ImGui::Dummy(ImVec2(1, 4 * s));
    const std::string best = d.isLesson() ? BestText(BestSpeed(d.id)) : "";
    const size_t n = d.dashes().size();
    std::string facts = (n == 1 ? Tr(Str::OneDash) : Tr(Str::ManyDashes, std::to_string(n))) + "   |   " + Tr(Str::TopSpeed, std::to_string(static_cast<int>(d.goalSpeed)));
    if (d.isLesson()) facts += "   |   " + (best.empty() ? Tr(Str::NotCleared) : best);
    Label(p, facts.c_str(), 16, best.empty() ? kMuted : kGo, 0);
    ImGui::EndGroup();

    // The lesson before and the one after, at the bottom
    int at = 0, count = 0;
    for (int i = 0; i < static_cast<int>(library_.size()); ++i) if (library_[i].pack == d.pack) { ++count; if (i <= menuSelected_) ++at; }
    if (count > 1) {
        const std::string place = std::to_string(at) + " / " + std::to_string(count), keys[] = { KeyOf(Action::PrevTab, usingPad_), KeyOf(Action::NextTab, usingPad_) };
        const float cy = a.y + size.y - 24 * s;
        float x = a.x;
        int step = 0;
        for (int next = 0; next < 2; ++next) {
            if (!next && !keys[0].empty()) x += KeyCap(p, x, cy, keys[0], playStation_) + 10 * s;
            const bool can = next ? at < count : at > 1;
            const ImVec2 ba(x, cy - 18 * s), bb(x + 48 * s, cy + 18 * s);
            ImGui::SetCursorScreenPos(ba);
            if (Focusable(ImGui::InvisibleButton(next ? "nextlesson" : "prevlesson", ImVec2(bb.x - ba.x, bb.y - ba.y)), s)) step = next ? 1 : -1;
            p.box(ba, bb, can && ImGui::IsItemHovered() ? kLine : can ? kSurfaceHi : kSurface, 10);
            p.arrow(ImVec2((ba.x + bb.x) / 2, cy), 8 * s, next ? Dir::R : Dir::L, can ? kText : kLine);
            x = bb.x;
            if (!next) { p.textMid(ImVec2(x + 36 * s, cy), place, 17, kText); x += 72 * s; }
            else if (!keys[1].empty()) KeyCap(p, x + 10 * s, cy, keys[1], playStation_);
        }
        if (step) StepLesson(step);
    }

    ImGui::SetCursorScreenPos(ImVec2(a.x + w + 28 * s, a.y));
    const float right = size.x - w - 28 * s;
    ImGui::BeginChild("details", ImVec2(right, size.y - 4 * s), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav);
    DrawLessonDetails(todo, right);
    ImGui::EndChild();
}

// Every key and button of the plugin, with those that also do something in the game.
void TitanTrainer::DrawKeysPage(Actions& todo, float width) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, cellW = 170 * s, row = 36 * s, xs[2] = { width - 2 * (cellW + 150 * s), width - (cellW + 150 * s) };
    const ImVec2 o = ImGui::GetCursorScreenPos();
    if (capture_ != Capture::None) captureSeen_ = Now();
    float y = o.y;

    // One line for what is happening: a key to press, or one that is already taken
    const bool capturing = capture_ != Capture::None, pending = !capturing && !bindPending_.empty();
    if (capturing || pending) {
        p.box(ImVec2(o.x, y), ImVec2(o.x + width, y + 48 * s), Rgba(66, 50, 14), 10);
        const std::string text = capturing ? ActionLabel(captureFor_) + ": " + Lang::Raw(capture_ == Capture::Pad ? Str::BindPressPad : Str::BindPressKey) : Tr(Str::BindUsed, KeyToken(bindPending_), bindUsedBy_);
        const ImVec2 m = Rich(p, o, text, 17, 0, playStation_, 0, false);
        Rich(p, ImVec2(o.x + 16 * s, y + 24 * s - m.y / 2), text, 17, kText, playStation_);
        float bx = o.x + width - 146 * s;
        ImGui::SetCursorScreenPos(ImVec2(bx, y + 7 * s));
        if (BigButton(p, Lang::Raw(Str::BindCancel), ImVec2(136 * s, 34 * s), false)) { capture_ = Capture::None; bindPending_.clear(); }
        if (pending) {
            bx -= 146 * s;
            ImGui::SetCursorScreenPos(ImVec2(bx, y + 7 * s));
            if (BigButton(p, Lang::Raw(Str::BindReplace), ImVec2(136 * s, 34 * s), true)) todo.push_back([this, target = bindPendingFor_, key = bindPending_] { ApplyBind(target, key); });
        }
    } else {
        p.text(ImVec2(o.x + xs[0], y + 14 * s), Tr(Str::BindKeyboard), 16, kMuted);
        p.text(ImVec2(o.x + xs[1], y + 14 * s), Tr(Str::BindPad), 16, kMuted);
        ImGui::SetCursorScreenPos(ImVec2(o.x, y + 6 * s));
        if (BigButton(p, Lang::Raw(Str::BindReset), ImVec2(300 * s, 34 * s), false)) todo.push_back([this] { ResetKeys(); });
    }
    y += 54 * s;

    // The warnings in game and in the menu can be turned off; the lines below still show what clashes
    ImGui::SetCursorScreenPos(ImVec2(o.x + 4 * s, y));
    const float keyW = QuickKey(Nav::Warnings, usingPad_).empty() ? 0.0f : KeyCap(p, o.x + 4 * s, y + 18 * s, QuickKey(Nav::Warnings, usingPad_), playStation_) + 10 * s;
    ImGui::SetCursorScreenPos(ImVec2(o.x + 4 * s + keyW, y));
    if (Switch(p, Lang::Raw(Str::ConflictToggle), conflictsShown_, xs[1] - 40 * s - keyW)) todo.push_back([this, on = !conflictsShown_] { cvarManager->getCvar("tt_conflicts").setValue(on); cvarManager->executeCommand("writeconfig", false); });
    y += 48 * s;

    auto line = [&](int target) {
        const std::string label = ActionLabel(target);
        p.text(ImVec2(o.x + 4 * s, y + row / 2 - p.measure(label, 17).y / 2), label, p.fit(label, 17, xs[0] - 12 * s), kText);
        for (int pad = 0; pad < 2; ++pad) {
            std::string key = target == kMenuShortcut ? (pad ? bindPad_ : bindKeyboard_) : KeyOf(static_cast<Action>(target), pad == 1);
            if (key.empty() && target == static_cast<int>(Action::Back) && !pad) key = "Escape";
            const bool waiting = capturing && captureFor_ == target && (capture_ == Capture::Pad) == (pad == 1);
            const std::string clash = Conflict(target, pad == 1);
            const ImVec2 a(o.x + xs[pad], y + 3 * s), b(a.x + cellW, a.y + row - 6 * s);
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(target * 2 + pad + 10);
            if (target == kMenuShortcut && pad == usingPad_) focus.chooseNext = true;
            if (Focusable(ImGui::InvisibleButton("key", ImVec2(cellW, b.y - a.y)), s)) StartCapture(target, pad == 1);
            p.box(a, b, waiting ? kAccent : ImGui::IsItemHovered() ? kLine : kSurface, 8);
            if (!clash.empty()) p.dl->AddRect(a, b, kWait, 8 * s, ImDrawCornerFlags_All, 2 * s);
            const ImVec2 c((a.x + b.x) / 2, (a.y + b.y) / 2);
            if (waiting) p.textMid(c, "...", 18, kInk);
            else if (key.empty()) p.textMid(c, Tr(Str::BindNone), 15, kMuted, cellW - 10 * s);
            else KeyCap(p, c.x - KeyCap(p, 0, 0, key, playStation_, false) / 2, c.y, key, playStation_);
            if (!clash.empty()) { // what else it does, and a way out in one press
                const std::string text = Tr(Str::ConflictRow, clash);
                p.text(ImVec2(b.x + 8 * s, a.y - 2 * s), text, p.fit(text, 14, 136 * s), kWait);
                ImGui::SetCursorScreenPos(ImVec2(b.x + 8 * s, a.y + 15 * s));
                const ImVec2 f = ImGui::GetCursorScreenPos();
                if (Focusable(ImGui::InvisibleButton("fix", ImVec2(134 * s, 21 * s)), s)) todo.push_back([this, target, pad] { FixConflict(target, pad == 1); });
                p.box(f, ImVec2(f.x + 134 * s, f.y + 21 * s), ImGui::IsItemHovered() ? Rgba(255, 214, 110) : kWait, 6);
                p.textMid(ImVec2(f.x + 67 * s, f.y + 10.5f * s), Lang::Raw(Str::ConflictFix), 14, kInk, 126 * s);
            }
            ImGui::PopID();
        }
        y += row;
    };
    auto heading = [&](Str t) { p.text(ImVec2(o.x + 4 * s, y + 10 * s), Tr(t), 14, kMuted); y += 32 * s; };
    line(kMenuShortcut);
    line(static_cast<int>(Action::Home));
    heading(Str::BindLesson);
    for (int a = static_cast<int>(Action::Lessons); a <= static_cast<int>(Action::Right); ++a) line(a);
    heading(Str::BindMenu);
    for (int a = static_cast<int>(Action::NavUp); a <= static_cast<int>(Action::Warnings); ++a) line(a);
    heading(Str::LookButton);
    for (int a = static_cast<int>(Action::Hide); a <= static_cast<int>(Action::Bigger); ++a) line(a);
    ImGui::SetCursorScreenPos(ImVec2(o.x, y));
    ImGui::Dummy(ImVec2(1, 1));
    ReadCapturedKey();
}

void TitanTrainer::DrawLessonDetails(Actions& todo, float width) {
    const auto& d = library_[menuSelected_];
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, gap = 10 * s;
    const int index = menuSelected_;
    const bool freeplay = inFreeplay_, lesson = d.isLesson();
    focus.chooseNext = true;
    auto space = [s](float px) { ImGui::Dummy(ImVec2(1, px * s)); };
    auto setCvar = [this, &todo](const char* name, float v) { todo.push_back([this, name, v] { cvarManager->getCvar(name).setValue(v); }); };

    // Main actions close the menu so the player can drive straight away.
    const float btn = 50 * s;
    if (!freeplay) {
        Label(p, Lang::Raw(Str::NeedFreeplay), 17, kWait, width);
        if (BigButton(p, Lang::Raw(Str::OpenFreeplay), ImVec2(width, btn), true))
            todo.push_back([this] { OpenFreeplay(); });
    } else {
        const bool stop = running_;
        const int buttons = 1 + lesson + stop;
        const ImVec2 b((width - gap * (buttons - 1)) / buttons, btn);
        if (lesson) {
            if (BigButton(p, Lang::Raw(Str::Practice), b, true)) { menuVisible_ = false; todo.push_back([this, index] { Start(index); if (running_) StartPractice(); }); }
            ImGui::SameLine(0, gap);
        }
        if (BigButton(p, Lang::Raw(lesson ? Str::GuidedDemo : Str::Watch), b, !lesson)) { menuVisible_ = false; todo.push_back([this, index] { Start(index); }); }
        if (stop) {
            ImGui::SameLine(0, gap);
            if (BigButton(p, Lang::Raw(Str::Stop), b, false)) todo.push_back([this] { Stop("Stopped."); });
        }
    }
    space(8);
    const ImVec2 l = ImGui::GetCursorScreenPos();
    p.dl->AddLine(l, ImVec2(l.x + width, l.y), kLine);
    space(6);

    // Settings
    static const float speeds[] = { 0.15f, 0.25f, 0.35f, 0.5f, 0.75f, 1.0f };
    const float speed = lesson ? practiceSpeed_ : replaySpeed_;
    int cur = -1;
    for (int i = 0; i < 6; ++i) if (std::fabs(speeds[i] - speed) < 0.01f) cur = i;
    Label(p, Tr(lesson ? Str::PracticeSpeed : Str::ReplaySpeed, SpeedText(speed)).c_str(), 17, kText, 0);
    const ImVec2 under = ImGui::GetCursorScreenPos(); // the speeds in between, at the end of that line
    for (int up = 0; up < 2; ++up) {
        if (StepButton(p, up ? "faster" : "slower", ImVec2(l.x + width - (up ? 44 : 94) * s, under.y - 31 * s), up == 1))
            setCvar(lesson ? "tt_speed" : "tt_replay_speed", std::clamp(std::round((speed + (up ? 0.05f : -0.05f)) * 20.0f) / 20.0f, speeds[0], speeds[5]));
    }
    ImGui::SetCursorScreenPos(under);
    const int sp = Segments(p, "speed", { "0.15x", "0.25x", "0.35x", "0.50x", "0.75x", Tr(Str::RealSpeed) }, cur, width);
    if (sp >= 0) setCvar(lesson ? "tt_speed" : "tt_replay_speed", speeds[sp]);
    space(2);
    if (!lesson) { // the rest is about practising
        if (Switch(p, Lang::Raw(Str::InputsToggle), showInputs_, width)) setCvar("tt_inputs", !showInputs_);
        return;
    }
    Label(p, Lang::Raw(Str::FirstLean), 17, kText, 0);
    const int side = Segments(p, "side", { Tr(Str::LeftSide), Tr(Str::RightSide) }, mirror_ ? 0 : 1, width);
    if (side >= 0 && (side == 0) != mirror_) todo.push_back([this] { ToggleMirror(); });
    space(2);
    Label(p, Lang::Raw(Str::AfterMiss), 17, kText, 0);
    const int miss = Segments(p, "miss", { Tr(Str::MissRestart), Tr(Str::MissMessage), Tr(Str::MissKey) }, static_cast<int>(miss_), width);
    if (miss >= 0) setCvar("tt_miss", static_cast<float>(miss));
    space(2);
    if (Switch(p, Lang::Raw(Str::AutoSpeed), autoSpeed_, width)) setCvar("tt_autospeed", !autoSpeed_);
    if (Switch(p, Lang::Raw(Str::GhostToggle), showGhost_, width)) setCvar("tt_ghost", !showGhost_);
    if (Switch(p, Lang::Raw(Str::InputsToggle), showInputs_, width)) setCvar("tt_inputs", !showInputs_);
}

// ---------------------------------------------------------------------------
// Display page (Look.h)
// ---------------------------------------------------------------------------

namespace {

// Texts kept together in one string, "a|b|c".
std::vector<std::string> Parts(Str t) {
    std::vector<std::string> out(1);
    for (const char* c = Lang::Raw(t); *c; ++c) if (*c == '|') out.emplace_back(); else out.back() += *c;
    return out;
}

std::string Percent(float v) { return std::to_string(static_cast<int>(std::lround(v * 100.0f))) + " %"; }

float ChangeSize(float size, int steps, bool menu) {
    return std::clamp(std::round(size * 20.0f + steps) / 20.0f, menu ? kMinMenu : kMinSize, menu ? kMaxMenu : kMaxSize);
}

// A bar to drag, or to move with left and right once it has the focus. The colours go from one end to the other.
bool Slider(const Painter& p, int id, const std::string& label, float& v, float lo, float hi, float step, float width, const std::vector<ImU32>& colors) {
    const float s = p.s, x0 = 124 * s, w = width - x0 - 10 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float cy = a.y + 14 * s, bx = a.x + x0;
    ImGui::PushID(id); // not the label: it can show the value
    ImGui::InvisibleButton("slider", ImVec2(width, 28 * s));
    ImGui::PopID();
    const bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    Focusable(false, s, -1, true);
    const float before = v;
    if (active) { focus.id = ImGui::GetItemID(); v = lo + (hi - lo) * std::clamp((ImGui::GetIO().MousePos.x - bx) / w, 0.0f, 1.0f); }
    else if (focus.visible && focus.slide && focus.id == ImGui::GetItemID()) v = std::clamp(v + focus.slide * step, lo, hi);
    p.text(ImVec2(a.x, cy - p.measure(label, 16).y / 2), label, p.fit(label, 16, x0 - 8 * s), active || hovered ? kText : kMuted);
    const float part = w / (colors.size() - 1);
    for (size_t i = 0; i + 1 < colors.size(); ++i)
        p.dl->AddRectFilledMultiColor(ImVec2(bx + i * part, cy - 6 * s), ImVec2(bx + (i + 1) * part, cy + 6 * s), colors[i], colors[i + 1], colors[i + 1], colors[i]);
    p.dl->AddRect(ImVec2(bx - s, cy - 7 * s), ImVec2(bx + w + s, cy + 7 * s), kDim, 3 * s, ImDrawCornerFlags_All, 1.5f * s);
    const ImVec2 knob(bx + w * std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f), cy);
    p.dl->AddCircleFilled(knob, 10 * s, kText, 24);
    p.dl->AddCircle(knob, 10 * s, kInk, 24, 2 * s);
    return v != before;
}

} // namespace

// What is new and what may come, in a window no bigger than its text.
void TitanTrainer::DrawNews() {
    const float s = menuScale_, side = 28 * s, gap = 12 * s, dot = 24 * s;
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    float scroll = 0.0f;
    bool close = false;
    const int before = newsTab_;
    for (Nav v : TakeNav()) {
        if (v == Nav::PrevTab || v == Nav::Left) newsTab_ = 0;
        else if (v == Nav::NextTab || v == Nav::Right) newsTab_ = 1;
        else if (v == Nav::Up || v == Nav::Down) scroll += (v == Nav::Up ? -48 : 48) * s;
        else if (v == Nav::Accept || v == Nav::Back || v == Nav::MenuNews) close = true;
    }
    focus.begin();
    focus.id = 0;
    focus.visible = false; // every key has its own use here

    const Painter m{ ImGui::GetForegroundDrawList(), s }; // only to measure
    std::vector<std::string> lines = Parts(newsTab_ ? Str::Ideas : Str::News);
    std::string intro;
    if (newsTab_) { intro = lines.front(); lines.erase(lines.begin()); }
    float textW = 470 * s;
    for (const std::string& t : lines) textW = std::max(textW, m.measure(t, 17).x);
    textW = std::min({ textW, 640 * s, scr.x - 2 * side - dot - 40 * s });
    const float room = textW + dot;
    float textH = intro.empty() ? 0.0f : m.measure(intro, 16, room).y + gap;
    for (const std::string& t : lines) textH += m.measure(t, 17, textW).y + gap;
    textH -= gap;
    const float top = 124 * s, bottom = 74 * s, shownH = std::min({ textH + 2 * s, 420 * s, scr.y - top - bottom - 40 * s });
    const bool scrolls = shownH < textH;
    const ImVec2 size(room + 2 * side + (scrolls ? 16 * s : 0), top + shownH + bottom);

    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2(std::floor((scr.x - size.x) / 2), std::floor((scr.y - size.y) / 2)), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 18 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kBgMenu);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Rgba(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, kLine);
    if (ImGui::Begin("TitanTrainer##news", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove)) {
        const Painter p{ ImGui::GetWindowDrawList(), s };
        const ImVec2 o = ImGui::GetWindowPos();
        p.text(ImVec2(o.x + side, o.y + 16 * s), "TitanTrainer " TITAN_TRAINER_VERSION, 22, kText);
        close |= CloseButton(p, ImVec2(o.x + size.x - 34 * s, o.y + 32 * s));

        const float cy = o.y + 82 * s;
        float x0 = o.x + side, x1 = o.x + size.x - side;
        if (const std::string key = KeyOf(Action::PrevTab, usingPad_); !key.empty()) x0 += KeyCap(p, x0, cy, key, playStation_) + 10 * s;
        if (const std::string key = KeyOf(Action::NextTab, usingPad_); !key.empty()) { x1 -= KeyCap(p, 0, 0, key, playStation_, false); KeyCap(p, x1, cy, key, playStation_); x1 -= 10 * s; }
        ImGui::SetCursorScreenPos(ImVec2(x0, cy - 18 * s));
        if (const int tab = Segments(p, "newstabs", { Tr(Str::NewsTitle), Tr(Str::IdeasTitle) }, newsTab_, x1 - x0); tab >= 0) newsTab_ = tab;

        ImGui::SetCursorScreenPos(ImVec2(o.x + side, o.y + top));
        ImGui::BeginChild("text", ImVec2(size.x - side - 6 * s, shownH), false, ImGuiWindowFlags_NoNav);
        if (newsTab_ != before) ImGui::SetScrollY(0.0f);
        else if (scroll != 0.0f) ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + scroll, 0.0f, ImGui::GetScrollMaxY()));
        const Painter q{ ImGui::GetWindowDrawList(), s };
        const ImVec2 c = ImGui::GetCursorScreenPos();
        float y = c.y;
        if (!intro.empty()) { q.text(ImVec2(c.x, y), intro, 16, kMuted, room); y += q.measure(intro, 16, room).y + gap; }
        for (const std::string& t : lines) {
            q.dl->AddCircleFilled(ImVec2(c.x + 7 * s, y + q.measure("A", 17).y / 2), 4 * s, kAccent, 16);
            q.text(ImVec2(c.x + dot, y), t, 17, kText, textW);
            y += q.measure(t, 17, textW).y + gap;
        }
        ImGui::Dummy(ImVec2(1, y - gap - c.y));
        ImGui::EndChild();

        const float by = o.y + size.y - 56 * s, bw = 170 * s, bx = o.x + (size.x - bw) / 2;
        ImGui::SetCursorScreenPos(ImVec2(bx, by));
        close |= BigButton(p, Lang::Raw(Str::NewsOk), ImVec2(bw, 38 * s), true);
        if (const std::string key = KeyOf(Action::Accept, usingPad_); !key.empty()) KeyCap(p, bx + bw + 10 * s, by + 19 * s, key, playStation_);
    }
    ImGui::End();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(3);
    if (close) { newsOpen_ = false; focus.visible = usingPad_; }
}

void TitanTrainer::DrawLookPage(Actions& todo, float width) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, col = (width - 40 * s) / 2;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    auto showInputs = [this, &todo](bool on) { todo.push_back([this, on] { cvarManager->getCvar("tt_inputs").setValue(on); }); };

    // Left: where things are, which ones, how big
    focus.chooseNext = true;
    focus.column = 1;
    if (BigButton(p, Lang::Raw(Str::LookPlace), ImVec2(col, 50 * s), true)) { OpenPage(Page::Layout); layoutPanel_ = false; }
    auto cap = [&](float right, float cy, const std::string& key) { if (!key.empty()) KeyCap(p, right - KeyCap(p, 0, 0, key, playStation_, false), cy, key, playStation_); };
    if (const std::string key = QuickKey(Nav::Hide, usingPad_); !key.empty()) KeyCap(p, o.x + 16 * s, o.y + 25 * s, key, playStation_);
    float y = o.y + 66 * s;
    cap(o.x + col, y + 8 * s, KeyOf(Action::PrevTab, usingPad_)); // from one column to the other
    p.text(ImVec2(o.x, y), Tr(Str::LookSizes), 14, kMuted);
    y += 26 * s;
    const std::vector<std::string> names = Parts(Str::LookNames);
    for (int i = 0; i < kElements; ++i, y += 42 * s) {
        const Element e = static_cast<Element>(i);
        const bool menu = e == Element::Menu, controls = e == Element::Controls;
        Spot& spot = look_.spots[i];
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(ImVec2(o.x, y));
        if (menu) p.text(ImVec2(o.x, y + 16 * s - p.measure(names[i], 17).y / 2), names[i], 17, kMuted);
        else if (Switch(p, names[i].c_str(), controls ? showInputs_ : spot.shown, 300 * s)) {
            if (controls) showInputs(!showInputs_);
            else { spot.shown = !spot.shown; lookChanged_ = true; }
        }
        for (int up = 0; up < 2; ++up)
            if (StepButton(p, up ? "bigger" : "smaller", ImVec2(o.x + col - (up ? 44 : 158) * s, y + 3 * s), up == 1)) { spot.size = ChangeSize(spot.size, up ? 1 : -1, menu); lookChanged_ = true; }
        p.textMid(ImVec2(o.x + col - 79 * s, y + 16 * s), Percent(spot.size), 16, kText);
        ImGui::PopID();
    }
    static double sureUntil = 0.0; // a second press is needed: it cannot be undone
    const bool sure = Now() < sureUntil;
    ImGui::SetCursorScreenPos(ImVec2(o.x, y + 14 * s));
    if (BigButton(p, Lang::Raw(sure ? Str::LookSure : Str::LookReset), ImVec2(col, 42 * s), false, true, "reset")) {
        if (sure) { look_ = Look(); lookChanged_ = true; showInputs(true); }
        sureUntil = sure ? 0.0 : Now() + 4.0;
    }

    // Right: colours and font
    focus.column = 2;
    const float x = o.x + col + 40 * s, gap = 8 * s;
    y = o.y;
    auto heading = [&](Str t) { p.text(ImVec2(x, y), Tr(t), 17, kText); y += 28 * s; };
    cap(x + col, y + 10 * s, KeyOf(Action::NextTab, usingPad_));
    heading(Str::LookTheme);
    const std::vector<std::string> themes = Parts(Str::LookThemes);
    const float tw = (col - 2 * gap) / 3, th = 42 * s;
    for (int i = 0; i < static_cast<int>(std::size(kThemes)); ++i) {
        const ImVec2 a(x + i % 3 * (tw + gap), y + i / 3 * (th + gap)), b(a.x + tw, a.y + th);
        bool on = true;
        for (int r = 0; r < kRoles; ++r) on = on && ToHex(look_.colors[r]) == kThemes[i].colors[r];
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        const bool hit = Focusable(ImGui::InvisibleButton("theme", ImVec2(tw, th)), s), hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        p.box(a, b, Rgba(Hex(kThemes[i].colors[static_cast<int>(Role::Back)])), 10);
        p.dl->AddRect(a, b, on ? kText : hovered ? kMuted : kLine, 10 * s, ImDrawCornerFlags_All, (on ? 2.5f : 1.5f) * s);
        p.dl->AddCircleFilled(ImVec2(a.x + 20 * s, a.y + th / 2), 9 * s, Rgba(Hex(kThemes[i].colors[static_cast<int>(Role::Accent)])), 24);
        p.text(ImVec2(a.x + 38 * s, a.y + th / 2 - p.measure(themes[i], 16).y / 2), themes[i], p.fit(themes[i], 16, tw - 44 * s), kText);
        if (hit) { look_.theme(i); lookChanged_ = true; }
    }
    y += 2 * (th + gap) + 12 * s;

    heading(Str::LookColors);
    static int role = 0;
    const std::vector<std::string> roles = Parts(Str::LookRoles);
    const ImU32 shown[kRoles] = { kAccent, kBgMenu, kGo, kWait, kBad };
    const float rw = (col - (kRoles - 1) * gap) / kRoles, rh = 40 * s;
    for (int i = 0; i < kRoles; ++i) {
        const ImVec2 a(x + i * (rw + gap), y), b(a.x + rw, a.y + rh);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        if (Focusable(ImGui::InvisibleButton("role", ImVec2(rw, rh)), s)) role = i;
        ImGui::PopID();
        p.box(a, b, shown[i], 10);
        p.dl->AddRect(a, b, i == role ? kText : kLine, 10 * s, ImDrawCornerFlags_All, (i == role ? 2.5f : 1.5f) * s);
        p.textMid(ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), roles[i], 15, i == static_cast<int>(Role::Back) ? kText : kInk, rw - 8 * s);
    }
    y += rh + 10 * s;
    // Kept apart from the colour: a grey has no hue and black no saturation, the sliders would jump.
    static Hsv mix;
    if (ToHex(FromHsv(mix)) != ToHex(look_.colors[role])) mix = ToHsv(look_.colors[role]);
    const std::vector<std::string> hsv = Parts(Str::LookHsv);
    std::vector<ImU32> rainbow;
    for (int i = 0; i <= 6; ++i) rainbow.push_back(Rgba(FromHsv({ i / 6.0f, 1.0f, 1.0f })));
    bool changed = false;
    int sliders = 0;
    auto slider = [&](const std::string& label, float& v, float lo, float hi, float step, const std::vector<ImU32>& colors) {
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        y += 32 * s;
        return Slider(p, sliders++, label, v, lo, hi, step, col, colors);
    };
    changed |= slider(hsv[0], mix.h, 0.0f, 0.999f, 0.01f, rainbow);
    changed |= slider(hsv[1], mix.s, 0.0f, 1.0f, 0.02f, { Rgba(FromHsv({ mix.h, 0.0f, mix.v })), Rgba(FromHsv({ mix.h, 1.0f, mix.v })) });
    changed |= slider(hsv[2], mix.v, 0.0f, 1.0f, 0.02f, { Rgba(0, 0, 0), Rgba(FromHsv({ mix.h, mix.s, 1.0f })) });
    if (changed) { look_.colors[role] = FromHsv(mix); lookChanged_ = true; }
    y += 8 * s;
    if (slider(Tr(Str::LookOpacity) + " " + Percent(look_.opacity), look_.opacity, 0.2f, 1.0f, 0.02f, { kSurface, kMuted })) lookChanged_ = true;
    y += 14 * s;

    heading(Str::LookFont);
    constexpr int kAcross = 4;
    for (int first = 0; first < static_cast<int>(std::size(kFonts)); first += kAcross, y += 40 * s) {
        std::vector<std::string> row;
        for (int i = first; i < first + kAcross; ++i) row.push_back(kFonts[i].name);
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        if (const int f = Segments(p, first ? "fonts2" : "fonts1", row, look_.font - first, col); f >= 0) { look_.font = first + f; lookChanged_ = true; }
    }
    focus.column = 0;
    ImGui::SetCursorScreenPos(ImVec2(o.x, y));
    ImGui::Dummy(ImVec2(1, 1));
}

// Everything a lesson shows, with an example inside, to be moved and resized in place.
void TitanTrainer::DrawLayout(Actions& todo) {
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 scr = io.DisplaySize, mouse = io.MousePos;
    const float s = uiScale_, u = uiScale_; // not menuScale_: the panel must not move while it changes the size of the menu
    menuFrame_ = ImGui::GetFrameCount();
    keepPage_ = false;
    focus.begin();
    if (focus.id && !focus.find(focus.id)) focus.id = 0;
    if (!layoutPanel_) focus.visible = false;
    static ImVec2 bar;           // where the panel is
    static bool grabbed = false;
    static ImVec2 grab;          // the mouse, from the corner of what it holds
    static double lastMove = 0.0;
    static int run = 0;          // directions held go faster and faster
    const ImVec2 size(700 * s, 256 * s);
    const bool onBar = mouse.x >= bar.x && mouse.x <= bar.x + size.x && mouse.y >= bar.y && mouse.y <= bar.y + size.y;

    auto choose = [&](int step) { layoutPick_ = static_cast<Element>((static_cast<int>(layoutPick_) + step + kElements) % kElements); grabbed = false; };
    auto moveTo = [&](ImVec2 corner) { // from where it is drawn, so that the edges of the screen do not count
        const Placed& at = placed_[static_cast<int>(layoutPick_)];
        if (!at.on) return;
        Spot& spot = look_.at(layoutPick_);
        spot.x += (std::clamp(corner.x, 0.0f, std::max(0.0f, scr.x - (at.b.x - at.a.x))) - at.raw.x) / u;
        spot.y += (std::clamp(corner.y, 0.0f, std::max(0.0f, scr.y - (at.b.y - at.a.y))) - at.raw.y) / u;
        lookChanged_ = true;
    };
    auto resize = [&](int steps) { Spot& spot = look_.at(layoutPick_); spot.size = ChangeSize(spot.size, steps, layoutPick_ == Element::Menu); lookChanged_ = true; };
    auto isShown = [this](Element e) { return e == Element::Controls ? showInputs_ : look_.at(e).shown; };
    auto toggle = [&] {
        if (layoutPick_ == Element::Menu) return; // or there would be no way back
        if (layoutPick_ == Element::Controls) todo.push_back([this, on = !showInputs_] { cvarManager->getCvar("tt_inputs").setValue(on); });
        else { look_.at(layoutPick_).shown = !look_.at(layoutPick_).shown; lookChanged_ = true; }
    };
    auto usualPlace = [&] { Spot& spot = look_.at(layoutPick_); spot.x = spot.y = 0.0f; spot.size = 1.0f; lookChanged_ = true; };
    for (Nav v : TakeNav()) {
        if (v == Nav::PrevTab || v == Nav::NextTab) choose(v == Nav::NextTab ? 1 : -1);
        else if (v == Nav::Hide) toggle();
        else if (v == Nav::Usual) usualPlace();
        else if (v == Nav::Smaller || v == Nav::Bigger) resize(v == Nav::Bigger ? 1 : -1);
        else if (v == Nav::Back) {
            if (!layoutPanel_) { OpenPage(Page::Look); focus.visible = true; return; }
            layoutPanel_ = focus.visible = false;
        } else if (v == Nav::Accept) {
            if (!layoutPanel_) { layoutPanel_ = true; focus.id = 0; }
            else if (focus.visible) focus.accept = focus.id;
            focus.visible = true;
        } else if (layoutPanel_) {
            const int dx = v == Nav::Left ? -1 : v == Nav::Right ? 1 : 0, dy = v == Nav::Up ? -1 : v == Nav::Down ? 1 : 0;
            const Focus::Item* on = focus.visible ? focus.find(focus.id) : nullptr;
            int none = -1;
            if (dx && on && on->slider) focus.slide += dx;
            else focus.move(dx, dy, none);
        } else {
            run = Now() - lastMove < 0.25 ? run + 1 : 0;
            lastMove = Now();
            const float step = std::min(4.0f + 3.0f * run, 40.0f) * u;
            const Placed& at = placed_[static_cast<int>(layoutPick_)];
            const ImVec2 a(std::clamp(at.raw.x, 0.0f, std::max(0.0f, scr.x - (at.b.x - at.a.x))), std::clamp(at.raw.y, 0.0f, std::max(0.0f, scr.y - (at.b.y - at.a.y))));
            moveTo(ImVec2(a.x + (v == Nav::Left ? -step : v == Nav::Right ? step : 0.0f), a.y + (v == Nav::Up ? -step : v == Nav::Down ? step : 0.0f)));
        }
    }
    auto under = [&](int i) { const Placed& r = placed_[i]; return r.on && mouse.x >= r.a.x && mouse.x <= r.b.x && mouse.y >= r.a.y && mouse.y <= r.b.y; };
    int hovered = -1;
    if (!onBar) {
        for (int i = 0; i < kElements; ++i) if (under(i)) hovered = i;
        if (under(static_cast<int>(layoutPick_))) hovered = static_cast<int>(layoutPick_); // the chosen one first when they overlap
    }
    if (ImGui::IsMouseClicked(0) && hovered >= 0) {
        layoutPick_ = static_cast<Element>(hovered);
        grabbed = true;
        grab = ImVec2(mouse.x - placed_[hovered].a.x, mouse.y - placed_[hovered].a.y);
    }
    if (!ImGui::IsMouseDown(0)) {
        if (grabbed) { // dropped next to its usual place: that is what was meant
            Spot& spot = look_.at(layoutPick_);
            if (std::fabs(spot.x) < 8.0f) spot.x = 0.0f;
            if (std::fabs(spot.y) < 8.0f) spot.y = 0.0f;
        }
        grabbed = false;
    }
    if (grabbed && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) moveTo(ImVec2(mouse.x - grab.x, mouse.y - grab.y));
    if (io.MouseWheel != 0.0f && hovered >= 0) { layoutPick_ = static_cast<Element>(hovered); resize(io.MouseWheel > 0.0f ? 1 : -1); }

    // The example. The Free Play button and the menu are alone on the screen, like in the game.
    HudState h;
    h.visible = h.hasYou = h.hasTarget = h.leanGauge = h.showInputs = true;
    h.phase = Phase::Attempt;
    h.keys = hud_.keys;
    h.gameSpeed = practiceSpeed_;
    h.number = 1;
    if (!library_.empty()) {
        h.name = LessonName(library_[0]);
        h.detail = LessonSummary(library_[0]);
        h.tiles = TilesOf(library_[0], false);
    }
    if (!h.tiles.empty()) h.tiles.front().state = HudState::TileState::Good;
    if (h.tiles.size() > 1) h.tiles[1].state = HudState::TileState::Current;
    h.tone = HudState::Tone::Info;
    h.icon = Icon::Dash;
    h.dir = Dir::R;
    h.title = Tr(Str::DirR);
    h.carSpeed = 1500;
    h.streak = 1;
    h.roll = h.leanEnd = 26;
    h.leanSide = 1;
    h.leanMin = 25;
    h.leanMax = 28;
    h.contacts = 2;
    h.you = { 0.6f, 0.2f, true, false, true, false };
    h.target = { 1.0f, 0.0f, true, false, true, false };
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddRectFilled(ImVec2(0, 0), scr, Rgba(5, 8, 15, 120));
    for (Placed& r : placed_) r.on = false;
    placing_ = true;
    if (layoutPick_ == Element::Hint) DrawMenuHint();
    else if (layoutPick_ == Element::Menu) {
        const Painter q{ dl, menuScale_ };
        const ImVec2 full(kMenuW * q.s, kMenuH * q.s), a = Place(Element::Menu, full, ImVec2(scr.x / 2, scr.y / 2), 0.5f, 0.5f), b(a.x + full.x, a.y + full.y);
        q.box(a, b, kBg, 18);
        q.text(ImVec2(a.x + 28 * q.s, a.y + 18 * q.s), "TitanTrainer", 30, kText);
        q.text(ImVec2(a.x + 28 * q.s, a.y + 56 * q.s), Tr(Str::Subtitle), 16, kMuted);
        dl->AddLine(ImVec2(a.x, a.y + 90 * q.s), ImVec2(b.x, a.y + 90 * q.s), kLine);
    }
    else DrawHud(h);
    placing_ = false;

    const Painter bg{ dl, s };
    const std::vector<std::string> names = Parts(Str::LookNames);
    for (int i = 0; i < kElements; ++i) {
        const Placed& r = placed_[i];
        const bool on = i == static_cast<int>(layoutPick_);
        if (!r.on) continue;
        if (!isShown(static_cast<Element>(i))) dl->AddRectFilled(r.a, r.b, Rgba(5, 8, 15, 200), 14 * s);
        dl->AddRect(ImVec2(r.a.x - 4 * s, r.a.y - 4 * s), ImVec2(r.b.x + 4 * s, r.b.y + 4 * s), on ? kAccent : i == hovered ? kText : Fade(kText, 0.45f), 16 * s, ImDrawCornerFlags_All, (on ? 3.5f : 1.5f) * s);
    }

    // The panel, out of the way of what is chosen
    const Placed& at = placed_[static_cast<int>(layoutPick_)];
    if (!ImGui::IsMouseDown(0))
        for (float part : { 0.62f, 0.95f, 0.05f }) {
            bar = ImVec2((scr.x - size.x) / 2, (scr.y - size.y) * part);
            if (!at.on || bar.x > at.b.x || bar.x + size.x < at.a.x || bar.y > at.b.y + 8 * s || bar.y + size.y < at.a.y - 8 * s) break;
        }
    ImGui::SetNextWindowPos(bar, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    if (ImGui::Begin("TitanTrainer##layout", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav)) {
        const Painter p{ ImGui::GetWindowDrawList(), s };
        const ImVec2 b(bar.x + size.x, bar.y + size.y);
        p.box(bar, b, kBgMenu, 16);
        p.dl->AddRect(bar, b, layoutPanel_ ? kAccent : kLine, 16 * s, ImDrawCornerFlags_All, (layoutPanel_ ? 3.0f : 1.5f) * s);
        for (int next = 0; next < 2; ++next) {
            const ImVec2 c(next ? b.x - 38 * s : bar.x + 38 * s, bar.y + 34 * s);
            ImGui::SetCursorScreenPos(ImVec2(c.x - 18 * s, c.y - 18 * s));
            if (Focusable(ImGui::InvisibleButton(next ? "next" : "previous", ImVec2(36 * s, 36 * s)), s)) choose(next ? 1 : -1);
            p.dl->AddCircleFilled(c, 18 * s, ImGui::IsItemHovered() ? kLine : kSurfaceHi, 28);
            p.arrow(c, 8 * s, next ? Dir::R : Dir::L, kText);
            if (const std::string key = KeyOf(next ? Action::NextTab : Action::PrevTab, usingPad_); !key.empty())
                KeyCap(p, next ? c.x - 28 * s - KeyCap(p, 0, 0, key, playStation_, false) : c.x + 28 * s, c.y, key, playStation_);
        }
        const int pick = static_cast<int>(layoutPick_);
        Spot& spot = look_.spots[pick];
        p.textMid(ImVec2((bar.x + b.x) / 2, bar.y + 34 * s), names[pick], 23, kText, size.x - 330 * s);

        // The panel works with the mouse, and with the keyboard or the controller once they are in it.
        const float x = bar.x + 24 * s, w = size.x - 48 * s, half = (w - 12 * s) / 2;
        float y = bar.y + 66 * s;
        const bool menu = layoutPick_ == Element::Menu;
        std::string backKey = KeyOf(Action::Back, usingPad_);
        if (backKey.empty() && !usingPad_) backKey = "Escape";
        auto capWidth = [&](const std::string& key) { return key.empty() ? 0.0f : KeyCap(p, 0, 0, key, playStation_, false); };
        auto capAt = [&](float left, float mid, const std::string& key) { if (!key.empty()) KeyCap(p, left, mid, key, playStation_); };
        focus.chooseNext = true;
        if (!menu) { // which is always shown
            ImGui::SetCursorScreenPos(ImVec2(x, y));
            if (Switch(p, Lang::Raw(Str::LookShown), isShown(layoutPick_), w)) toggle();
            const std::string key = QuickKey(Nav::Hide, usingPad_);
            capAt(x + w - 56 * s - capWidth(key), y + 16 * s, key);
        }
        y += menu ? 22 * s : 40 * s;
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        const float before = spot.size;
        const std::string less = QuickKey(Nav::Smaller, usingPad_), more = QuickKey(Nav::Bigger, usingPad_);
        const float caps = less.empty() && more.empty() ? 0.0f : capWidth(less) + capWidth(more) + 18 * s;
        capAt(x + w - caps + 12 * s, y + 14 * s, less);
        capAt(x + w - capWidth(more), y + 14 * s, more);
        if (Slider(p, 0, Tr(Str::LookSize) + " " + Percent(spot.size), spot.size, menu ? kMinMenu : kMinSize, menu ? kMaxMenu : kMaxSize, 0.05f, w - caps, { kSurface, kMuted })) {
            spot.size = ChangeSize(spot.size, 0, menu);
            lookChanged_ |= spot.size != before;
        }
        y = bar.y + 148 * s;
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        if (BigButton(p, Lang::Raw(Str::LookResetOne), ImVec2(half, 42 * s), false)) usualPlace();
        capAt(x + 14 * s, y + 21 * s, QuickKey(Nav::Usual, usingPad_));
        ImGui::SetCursorScreenPos(ImVec2(x + half + 12 * s, y));
        if (BigButton(p, Lang::Raw(Str::LookDone), ImVec2(half, 42 * s), true)) { OpenPage(Page::Look); focus.visible = layoutPanel_; }
        if (!layoutPanel_) capAt(x + half + 26 * s, y + 21 * s, backKey);

        // How to move it, with the keys, or the mouse when that is what the player is using
        float hx = x;
        const float cy = b.y - 26 * s;
        auto label = [&](const std::string& t) { p.text(ImVec2(hx, cy - p.measure(t, 15).y / 2), t, 15, kMuted); hx += p.measure(t, 15).x + 22 * s; };
        auto cap = [&](const std::string& key) { if (!key.empty()) hx += KeyCap(p, hx, cy, key, playStation_) + 6 * s; };
        static double mouseAt = -10.0;
        if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f) mouseAt = Now();
        else if (usingPad_ || Now() - lastMove < 0.2) mouseAt = -10.0;
        if (Now() - mouseAt < 6.0) p.text(ImVec2(x, cy - p.measure("A", 15).y / 2), Tr(Str::LookMouse), p.fit(Tr(Str::LookMouse), 15, w), kMuted);
        else {
            if (usingPad_) { Arrow(p, ImVec2(hx + 12 * s, cy), Dir::None, true); hx += 30 * s; }
            else for (Action a : { Action::NavLeft, Action::NavRight, Action::NavUp, Action::NavDown }) cap(KeyOf(a, false));
            label(Tr(layoutPanel_ ? Str::KeyNavigate : Str::LookMove));
            cap(KeyOf(Action::Accept, usingPad_));
            label(Tr(layoutPanel_ ? Str::KeySelect : Str::LookOptions));
            if (layoutPanel_) { cap(backKey); label(Tr(Str::LookMove)); }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}
