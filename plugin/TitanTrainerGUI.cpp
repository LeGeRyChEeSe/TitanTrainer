// Everything here runs on BakkesMod's render thread: never call the game directly, queue an action instead.
#include <windows.h>

#include "GameMenu.h"
#include "TitanTrainer.h"
#include "UiTheme.h"
#include "imgui_internal.h" // GetItemID

#include <cstdio>

using namespace Ui;
using DashCoach::Dir;
using Lang::Str;
using Lang::Tr;
using Icon = HudState::Icon;

namespace {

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
    struct Item { ImGuiID id; ImVec2 a, b; int row; }; // row: lesson index, or -1
    std::vector<Item> items, last;
    ImGuiID id = 0, accept = 0;
    bool visible = false;

    void begin() {
        last.swap(items);
        items.clear();
        accept = 0;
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
    // dx, dy: one of them is -1 or 1. Lessons are selected as the focus passes over them.
    void move(int dx, int dy, int& row) {
        const Item* cur = find(id);
        if (!cur) cur = findRow(row);
        if (!cur) return;
        if (!visible) { visible = true; id = cur->id; } // the first press also shows where you are
        const Item* best = nullptr;
        float bestScore = FLT_MAX;
        for (const auto& it : last) {
            if (it.id == cur->id) continue;
            const float gap = dx > 0 ? it.a.x - cur->b.x : dx < 0 ? cur->a.x - it.b.x : dy > 0 ? it.a.y - cur->b.y : cur->a.y - it.b.y;
            if (gap < -4.0f) continue;
            const float lo = dx ? std::max(it.a.y, cur->a.y) - std::min(it.b.y, cur->b.y) : std::max(it.a.x, cur->a.x) - std::min(it.b.x, cur->b.x);
            const float mid = dx ? std::fabs(it.a.y + it.b.y - cur->a.y - cur->b.y) / 2 : std::fabs(it.a.x + it.b.x - cur->a.x - cur->b.x) / 2;
            const float score = std::max(gap, 0.0f) + 3.0f * std::max(lo, 0.0f) + 0.1f * mid;
            if (score < bestScore) { bestScore = score; best = &it; }
        }
        if (!best) return;
        if (best->row >= 0 && cur->row < 0) if (const Item* r = findRow(row)) best = r; // back to the selected lesson
        id = best->id;
        if (best->row >= 0) row = best->row;
    }
};
Focus focus;

// Call right after an InvisibleButton. True when it was clicked, or validated with the keyboard or the controller.
bool Focusable(bool clicked, float s, int row = -1) {
    const ImGuiID id = ImGui::GetItemID();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    focus.items.push_back({ id, a, b, row });
    if (clicked) focus.id = id;
    if (focus.visible && focus.id == id)
        ImGui::GetForegroundDrawList()->AddRect(ImVec2(a.x - 3 * s, a.y - 3 * s), ImVec2(b.x + 3 * s, b.y + 3 * s), kText, 13 * s, ImDrawCornerFlags_All, 3 * s);
    return clicked || focus.accept == id;
}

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

// One direction: an arrow key, or a D-pad with that side lit (Dir::None: the whole D-pad).
void Arrow(const Painter& p, ImVec2 c, Dir d, bool pad) {
    const float s = p.s, r = 12 * s, w = 4.2f * s;
    if (!pad) {
        p.box(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), kSurfaceHi, 6);
        p.arrow(c, 6.5f * s, d, kText);
        return;
    }
    for (Dir side : { Dir::F, Dir::B, Dir::L, Dir::R }) {
        const float dx = side == Dir::L ? -1.0f : side == Dir::R ? 1.0f : 0.0f, dy = side == Dir::F ? -1.0f : side == Dir::B ? 1.0f : 0.0f;
        const ImVec2 a(c.x + dx * w, c.y + dy * w), b(c.x + dx * r, c.y + dy * r);
        const float ox = dx ? 0.0f : w, oy = dy ? 0.0f : w;
        p.box(ImVec2(std::min(a.x, b.x) - ox, std::min(a.y, b.y) - oy), ImVec2(std::max(a.x, b.x) + ox, std::max(a.y, b.y) + oy), side == d || d == Dir::None ? kText : kDim, 2);
    }
    p.box(ImVec2(c.x - w, c.y - w), ImVec2(c.x + w, c.y + w), d == Dir::None ? kText : kDim, 0);
}

// A key or button as it looks on the player's keyboard or controller. Returns its width; only measures without draw.
float KeyCap(const Painter& p, float x, float cy, const std::string& key, bool playStation, bool draw = true) {
    static const std::pair<const char*, Dir> arrows[] = { { "Up", Dir::F }, { "Down", Dir::B }, { "Left", Dir::L }, { "Right", Dir::R } };
    const float s = p.s, r = 12 * s;
    const ImVec2 c(x + r, cy);
    for (const auto& [name, d] : arrows) {
        const bool pad = key == std::string("XboxTypeS_DPad_") + name;
        if (!pad && key != name) continue;
        if (draw) Arrow(p, c, d, pad);
        return 2 * r;
    }
    if (const bool cross = key == "XboxTypeS_A"; cross || key == "XboxTypeS_B") {
        if (!draw) return 2 * r;
        p.dl->AddCircleFilled(c, r, kSurfaceHi, 24);
        if (!playStation) p.textMid(c, cross ? "A" : "B", 16, cross ? kGo : kBad);
        else if (cross) for (float d : { -1.0f, 1.0f }) p.dl->AddLine(ImVec2(c.x - 5 * s, c.y - 5 * s * d), ImVec2(c.x + 5 * s, c.y + 5 * s * d), kAccent, 2.4f * s);
        else p.dl->AddCircle(c, 5.5f * s, kBad, 20, 2.4f * s);
        return 2 * r;
    }
    const std::string t = KeyLabel(key, playStation);
    const float w = std::max(2 * r, p.measure(t, 15).x + 14 * s);
    if (draw) {
        p.box(ImVec2(x, cy - r), ImVec2(x + w, cy + r), kSurfaceHi, 6);
        p.textMid(ImVec2(x + w / 2, cy), t, 15, kText);
    }
    return w;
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
    else if (!k.pad) { // Escape always closes
        const std::string t = Tr(Str::KeyEsc);
        const float w = p.measure(t, 15).x + 14 * s;
        p.box(ImVec2(x, cy - 12 * s), ImVec2(x + w, cy + 12 * s), kSurfaceHi, 6);
        p.textMid(ImVec2(x + w / 2, cy), t, 15, kText);
        x += w + 5 * s;
    } else return;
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
        { "05_supersonic", Str::L5 }, { "06_endless", Str::L6 }, { "titan_1_acceleration", Str::T1 }, { "titan_2_supersonic", Str::T2 },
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
    if (!toggleExpected_.exchange(false)) menuVisible_ = true;
}

void TitanTrainer::OnClose() {
    windowOpen_ = false;
    if (toggleExpected_.exchange(false)) return;
    if (listOpen_) listOpen_ = false;
    else menuVisible_ = !menuVisible_ && (running_ || home_);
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
        hud = hud_;
        uiScale_ = std::clamp(ImGui::GetIO().DisplaySize.y / 1080.0f, 0.7f, 2.2f);
        if (UiOpen()) { // the keyboard comes through ImGui; Escape is handled by BakkesMod, which closes the window
            for (Nav n : { Nav::Up, Nav::Down, Nav::Left, Nav::Right, Nav::Accept, Nav::Back }) {
                const auto a = static_cast<Action>(static_cast<int>(Action::NavUp) + static_cast<int>(n));
                if (UiKeyPressed(a, n < Nav::Accept)) { usingPad_ = false; PushNav(n); }
            }
            const ImVec2 m = ImGui::GetIO().MouseDelta;
            if (m.x != 0.0f || m.y != 0.0f) usingPad_ = false;
            if (MenuKeyReleased()) menuVisible_ = listOpen_ = false;
        }
        // One thing at a time: the HUD makes room for the menu or the lesson list.
        if (menuVisible_) DrawMenu(todo);
        else if (hud.visible && listOpen_) DrawLessonPicker(todo);
        else if (hud.visible) DrawHud(hud);
        else if (home_) DrawHomeButton();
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
    if (const std::string key = KeyOf(Action::Home, pad); !key.empty()) p.chip(x1 - 18 * s, cy, KeyLabel(key, playStation_), kSurfaceHi, kText, true);
}

// ---------------------------------------------------------------------------
// HUD
// ---------------------------------------------------------------------------

void TitanTrainer::DrawHud(const HudState& h) {
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    const float s = uiScale_, mid = scr.x / 2;
    const Painter p{ ImGui::GetBackgroundDrawList(), s };
    const bool demo = h.phase == Phase::Demo;
    using Tone = HudState::Tone;

    // --- Label above the demo car
    if (h.ghostVisible) {
        const ImVec2 c(h.ghostX, h.ghostY), m = p.measure(Tr(Str::DemoCar), 15);
        p.box(ImVec2(c.x - m.x / 2 - 12 * s, c.y - 14 * s), ImVec2(c.x + m.x / 2 + 12 * s, c.y + 14 * s), kWait, 14);
        p.textMid(c, Tr(Str::DemoCar), 15, kInk);
    }

    // --- Lesson card: name, mode, the whole combo, car speed
    size_t first = 0, count = std::min<size_t>(h.tiles.size(), 11);
    if (h.tiles.size() > count) { // long Titan chains scroll
        size_t cur = 0;
        for (size_t i = 0; i < h.tiles.size(); ++i) if (h.tiles[i].state == HudState::TileState::Current) cur = i;
        first = std::min(cur > 5 ? cur - 5 : 0, h.tiles.size() - count);
    }
    const std::string mode = !h.lesson ? Tr(Str::ChipTitan, SpeedText(h.gameSpeed)) : h.yourMove ? Tr(Str::ChipYourTurn) : demo ? Tr(Str::ChipDemo) : Tr(Str::ChipPractice, SpeedText(h.gameSpeed));
    const float tile = 48, tilesW = count * (tile + 8) * s - 8 * s;
    const float cw = std::max({ tilesW + 40 * s, p.measure(h.name, 20).x + p.measure(mode, 15).x + 190 * s, 520 * s });
    const float x = mid - cw / 2, y = 20 * s, ch = 146 * s;
    p.card(ImVec2(x, y), ImVec2(x + cw, y + ch));
    Badge(p, ImVec2(x + 34 * s, y + 28 * s), 13, h.number, 0.0f, true);
    p.text(ImVec2(x + 58 * s, y + 17 * s), h.name, 20, kText);
    float right = x + cw - 18 * s;
    right -= p.chip(right, y + 28 * s, mode, h.yourMove ? kWait : demo ? kAccent : kGo, kInk, true) + 14 * s;
    if (!demo) for (int i = 2; i >= 0; --i, right -= 16 * s) // clean chains in a row: 3 raise the speed
        p.dl->AddCircleFilled(ImVec2(right - 5 * s, y + 28 * s), 5 * s, i < h.streak ? kGo : kSurfaceHi, 16);
    Dashes(p, ImVec2(mid - tilesW / 2, y + 54 * s), h.tiles, tile, first, count);

    const float bx = x + 20 * s, bw = cw - 40 * s - 112 * s, by = y + 124 * s;
    const float fill = std::clamp(h.carSpeed / 2300.0f, 0.0f, 1.0f);
    const bool supersonic = h.carSpeed >= 2200.0f;
    p.box(ImVec2(bx, by - 3 * s), ImVec2(bx + bw, by + 3 * s), kSurfaceHi, 3);
    if (fill > 0.01f) p.box(ImVec2(bx, by - 3 * s), ImVec2(bx + bw * fill, by + 3 * s), supersonic ? kGo : kAccent, 3);
    p.box(ImVec2(bx + bw * 2200 / 2300 - 1 * s, by - 7 * s), ImVec2(bx + bw * 2200 / 2300 + 1 * s, by + 7 * s), kText, 0);
    const std::string sp = supersonic ? Tr(Str::Supersonic) : std::to_string(static_cast<int>(h.carSpeed)) + " uu/s";
    p.text(ImVec2(x + cw - 20 * s - p.measure(sp, 14).x, by - 9 * s), sp, 14, supersonic ? kGo : kMuted);

    // --- What to do now. The whole card changes colour so it can be read without looking away from the car.
    if (!h.title.empty()) {
        ImU32 bg = kBg, fg = kText, sub = kMuted, edge = kLine;
        if (h.tone == Tone::Go || h.tone == Tone::Good) { bg = edge = kGo; fg = sub = kInk; }
        else if (h.tone == Tone::Wait) { bg = edge = kWait; fg = sub = kInk; }
        else if (h.tone == Tone::Bad) { bg = Rgba(74, 18, 28, 240); edge = kBad; sub = kText; }
        else if (h.tone == Tone::Info) edge = kAccent;
        const bool icon = h.icon != Icon::None;
        const float pad = 26 * s, iconW = icon ? 66 * s : 0, wrap = 760 * s;
        const ImVec2 t = p.measure(h.title, 34), dt = p.measure(h.detail, 20, wrap), nt = p.measure(h.note, 18);
        const float w = std::max({ t.x, h.detail.empty() ? 0.0f : dt.x, h.note.empty() ? 0.0f : nt.x, (h.phase == Phase::Attempt ? 520 : 240) * s }) + pad * 2 + iconW;
        const float hh = 14 * s + t.y + (h.detail.empty() ? 0 : dt.y + 6 * s) + (h.note.empty() ? 0 : nt.y + 8 * s) + 14 * s;
        const float px = mid - w / 2, py = y + ch + 12 * s, tx = px + pad + iconW;
        p.box(ImVec2(px, py), ImVec2(px + w, py + hh), bg, 14);
        p.dl->AddRect(ImVec2(px, py), ImVec2(px + w, py + hh), edge, 14 * s, ImDrawCornerFlags_All, 2 * s);
        if (icon) p.icon(ImVec2(px + pad + 18 * s, py + hh / 2), 19 * s, h.icon, h.dir, h.tone == Tone::Go || h.tone == Tone::Wait ? kInk : kAccent);
        const float textW = w - pad * 2 - iconW;
        float ty = py + 14 * s;
        p.text(ImVec2(tx + (icon ? 0 : (textW - t.x) / 2), ty), h.title, 34, fg);
        ty += t.y + 6 * s;
        if (!h.detail.empty()) { p.text(ImVec2(tx + (icon ? 0 : (textW - dt.x) / 2), ty), h.detail, 20, sub, wrap); ty += dt.y + 8 * s; }
        if (!h.note.empty()) p.text(ImVec2(tx + (icon ? 0 : (textW - nt.x) / 2), ty), h.note, 18, h.tone == Tone::Bad ? kWait : kInk);
    }

    // --- Assist card: car lean, then stick and buttons
    const float ah = 164 * s, aw = (h.showInputs ? 470 : 190) * s, ax = 24 * s, ay = scr.y - ah - 24 * s;
    p.card(ImVec2(ax, ay), ImVec2(ax + aw, ay + ah));
    {
        const ImVec2 c(ax + 95 * s, ay + 80 * s);
        p.text(ImVec2(ax + 18 * s, ay + 12 * s), Tr(Str::Lean), 14, kMuted);
        const std::string deg = std::to_string(std::abs(static_cast<int>(std::lround(h.roll)))) + "\xC2\xB0";
        p.text(ImVec2(ax + 172 * s - p.measure(deg, 14).x, ay + 12 * s), deg, 14, kText);
        auto rot = [&](float px, float py, float a) {
            a /= 57.29578f;
            return ImVec2(c.x + (px * std::cos(a) - py * std::sin(a)) * s, c.y + (px * std::sin(a) + py * std::cos(a)) * s);
        };
        if (h.targetRoll != 0.0f) p.dl->AddLine(rot(-50, 43, h.targetRoll), rot(50, 43, h.targetRoll), kWait, 3 * s);
        const ImU32 body = h.contacts == 1 || h.contacts == 2 ? kGo : kText;
        p.car(c, 0.95f * s, h.roll, body == kGo ? kGo : 0); // green halo: a dash is possible with these wheels down
        if (h.contacts >= 0) p.textMid(ImVec2(c.x, ay + 150 * s), h.contacts == 1 ? Tr(Str::OneWheel) : Tr(Str::ManyWheels, std::to_string(h.contacts)), 14, body);
    }
    if (h.showInputs) {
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
        auto key = [&](int i, const char* label, bool on, bool wanted) {
            const ImVec2 a(ax + 324 * s, ay + (36 + i * 38) * s), b(a.x + 128 * s, a.y + 30 * s);
            p.box(a, b, on ? (h.hasYou ? kText : kWait) : kSurface, 8);
            if (h.hasYou && wanted) p.dl->AddRect(a, b, kWait, 8 * s, ImDrawCornerFlags_All, 3 * s);
            p.textMid(ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), label, 15, on ? kInk : kMuted, 116 * s);
        };
        const HudState::Pad want = h.hasTarget ? h.target : HudState::Pad{};
        key(0, Lang::Raw(Str::BtnJump), main.jump, want.jump);
        key(1, Lang::Raw(Str::BtnSlide), main.slide, want.slide);
        key(2, Lang::Raw(Str::BtnGas), main.gas, want.gas);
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
    struct Hint { std::string key, t; };
    std::vector<Hint> hints;
    auto hint = [&](Action a, Str t) { if (const std::string key = KeyOf(a, usingPad_); !key.empty()) hints.push_back({ key, Tr(t) }); };
    hint(Action::Lessons, Str::KeyLessons);
    if (h.lesson) hint(Action::Switch, demo ? Str::Practice : Str::KeyDemo);
    hint(Action::Left, demo || !h.lesson ? Str::KeyRestart : Str::KeySlower);
    if (h.lesson) hint(Action::Right, demo ? Str::KeySkip : Str::KeyFaster);
    if (hints.empty()) return;
    float total = 10 * s;
    for (const auto& k : hints) total += KeyCap(p, 0, 0, k.key, playStation_, false) + p.measure(k.t, 16).x + 28 * s;
    float kx = mid - total / 2;
    const float ky = scr.y - 34 * s;
    p.box(ImVec2(kx, ky - 19 * s), ImVec2(kx + total, ky + 19 * s), kBg, 19);
    kx += 14 * s;
    for (const auto& k : hints) {
        kx += KeyCap(p, kx, ky, k.key, playStation_) + 8 * s;
        const ImVec2 m = p.measure(k.t, 16);
        p.text(ImVec2(kx, ky - m.y / 2), k.t, 16, kText);
        kx += m.x + 20 * s;
    }
}

// Quick lesson list, opened during a lesson (Action::Lessons). Works with the controller, the keyboard and the mouse.
void TitanTrainer::DrawLessonPicker(Actions& todo) {
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    const float s = uiScale_, row = 50 * s, w = 640 * s;
    const int n = static_cast<int>(library_.size());
    int titan = 0;
    for (const auto& d : library_) titan += !d.isLesson();
    const float hh = 74 * s + n * row + (titan ? 34 * s : 0) + 62 * s;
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
        p.card(ImVec2(x, y), ImVec2(x + w, y + hh), 18);
        p.text(ImVec2(x + 26 * s, y + 18 * s), Tr(Str::ChooseLesson), 28, kText);
        if (CloseButton(p, ImVec2(x + w - 36 * s, y + 36 * s))) listOpen_ = false;
        float ry = y + 66 * s;
        for (int i = 0; i < n; ++i, ry += row) {
            const auto& d = library_[i];
            if (!d.isLesson() && (i == 0 || library_[i - 1].isLesson())) {
                p.text(ImVec2(x + 28 * s, ry + 10 * s), Tr(Str::WatchTitan), 14, kMuted);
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

bool BigButton(const Painter& p, const char* label, ImVec2 size, bool primary, bool enabled = true) {
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    const bool clicked = ImGui::InvisibleButton(label, size), hot = ImGui::IsItemHovered() && enabled;
    const bool hit = Focusable(clicked, p.s) && enabled;
    ImU32 bg = primary ? (hot ? Rgba(110, 212, 255) : kAccent) : (hot ? kLine : kSurfaceHi);
    ImU32 fg = primary ? kInk : kText;
    if (!enabled) { bg = kSurface; fg = Fade(kMuted, 0.6f); }
    p.box(a, b, bg, 10);
    p.textMid(ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), label, 18, fg, size.x - 12 * p.s);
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

void TitanTrainer::DrawMenu(Actions& todo) {
    const float s = uiScale_;
    const ImVec2 size(980 * s, 740 * s), scr = ImGui::GetIO().DisplaySize;
    static bool wasOpen = false; // the window keeps its focus only while it stays open
    if (ImGui::GetFrameCount() != menuFrame_ + 1) wasOpen = false;
    menuFrame_ = ImGui::GetFrameCount();
    focus.begin();
    if (!wasOpen) { focus.id = 0; focus.visible = usingPad_; wasOpen = true; }
    if (!focus.find(focus.id)) if (const auto* r = focus.findRow(menuSelected_)) focus.id = r->id;
    for (Nav v : TakeNav()) {
        switch (v) {
        case Nav::Up: focus.move(0, -1, menuSelected_); break;
        case Nav::Down: focus.move(0, 1, menuSelected_); break;
        case Nav::Left: focus.move(-1, 0, menuSelected_); break;
        case Nav::Right: focus.move(1, 0, menuSelected_); break;
        case Nav::Accept:
            if (focus.visible) focus.accept = focus.id;
            focus.visible = true;
            break;
        case Nav::Back: menuVisible_ = false; break;
        }
    }
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2((scr.x - size.x) / 2, (scr.y - size.y) / 2), ImGuiCond_Appearing);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 18 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 6 * s));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, Rgba(13, 17, 28, 250));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Rgba(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, kLine);
    const bool open = ImGui::Begin("TitanTrainer##menu", nullptr,
                                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
    if (open) {
        const Painter p{ ImGui::GetWindowDrawList(), s };
        const ImVec2 o = ImGui::GetWindowPos();
        const float listW = 400 * s;
        menuSelected_ = std::clamp(menuSelected_, 0, std::max(0, static_cast<int>(library_.size()) - 1));

        // Header
        p.text(ImVec2(o.x + 28 * s, o.y + 20 * s), "TitanTrainer", 30, kText);
        p.text(ImVec2(o.x + 28 * s, o.y + 56 * s), Tr(Str::Subtitle), 16, kMuted);
        ImGui::SetCursorScreenPos(ImVec2(o.x + size.x - 372 * s, o.y + 18 * s));
        std::vector<std::string> codes;
        for (std::string c : Lang::kCodes) { for (char& ch : c) ch = static_cast<char>(std::toupper(ch)); codes.push_back(c); }
        if (const int l = Segments(p, "lang", codes, Lang::current, 300 * s); l >= 0)
            todo.push_back([this, l] { cvarManager->getCvar("tt_language").setValue(std::string(Lang::kCodes[l])); });
        const ImVec2 xc(o.x + size.x - 36 * s, o.y + 36 * s);
        if (CloseButton(p, xc)) menuVisible_ = false;
        p.dl->AddLine(ImVec2(o.x, o.y + 90 * s), ImVec2(o.x + size.x, o.y + 90 * s), kLine);
        p.dl->AddLine(ImVec2(o.x + listW, o.y + 90 * s), ImVec2(o.x + listW, o.y + size.y - 48 * s), kLine);
        p.dl->AddLine(ImVec2(o.x, o.y + size.y - 48 * s), ImVec2(o.x + size.x, o.y + size.y - 48 * s), kLine);
        NavHints(p, o.x + 28 * s, o.y + size.y - 24 * s, { KeyOf(Action::NavUp, usingPad_), KeyOf(Action::NavDown, usingPad_), KeyOf(Action::NavLeft, usingPad_), KeyOf(Action::NavRight, usingPad_),
                      KeyOf(Action::Accept, usingPad_), KeyOf(Action::Back, usingPad_), usingPad_, playStation_ }, Tr(Str::KeySelect));

        // Lessons
        ImGui::SetCursorScreenPos(ImVec2(o.x + 14 * s, o.y + 102 * s));
        ImGui::BeginChild("lessons", ImVec2(listW - 22 * s, size.y - 158 * s), false, ImGuiWindowFlags_NoNav);
        const float rowW = ImGui::GetContentRegionAvail().x;
        for (int i = 0; i < static_cast<int>(library_.size()); ++i) {
            const bool lesson = library_[i].isLesson();
            if (i == 0 || lesson != library_[i - 1].isLesson()) {
                const Painter c{ ImGui::GetWindowDrawList(), s };
                const ImVec2 a = ImGui::GetCursorScreenPos();
                c.text(ImVec2(a.x + 12 * s, a.y + 6 * s), Tr(lesson ? Str::Learn : Str::WatchTitan), 14, kMuted);
                ImGui::Dummy(ImVec2(rowW, 24 * s));
            }
            DrawLessonRow(todo, i, rowW);
        }
        if (library_.empty()) Label({ ImGui::GetWindowDrawList(), s }, loadReport_.c_str(), 16, kBad, rowW);
        ImGui::EndChild();

        // Details
        ImGui::SetCursorScreenPos(ImVec2(o.x + listW + 28 * s, o.y + 112 * s));
        const float detW = size.x - listW - 56 * s;
        ImGui::BeginChild("details", ImVec2(detW, size.y - 164 * s), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav);
        if (!library_.empty()) DrawLessonDetails(todo, detW);
        ImGui::EndChild();
    }
    ImGui::End();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(5);
}

void TitanTrainer::DrawLessonRow(Actions& todo, int i, float width) {
    const auto& d = library_[i];
    const Painter p{ ImGui::GetWindowDrawList(), uiScale_ };
    const float s = p.s, hgt = 44 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImGui::PushID(i);
    // A click shows the lesson on the right; the controller, which already sees it there, starts it.
    const bool clicked = ImGui::InvisibleButton("row", ImVec2(width, hgt));
    const bool hovered = ImGui::IsItemHovered();
    if (clicked) menuSelected_ = i;
    if (Focusable(clicked, s, i) && !clicked) {
        if (inFreeplay_) { menuVisible_ = false; todo.push_back([this, i] { Start(i); }); }
        else { menuVisible_ = false; todo.push_back([this, i] { OpenFreeplay(i); }); }
    }
    ImGui::PopID();
    const bool cur = i == menuSelected_;
    if (cur || hovered) p.box(a, ImVec2(a.x + width, a.y + hgt), cur ? kSurfaceHi : kSurface, 12);
    const float best = BestSpeed(d.id), cy = a.y + hgt / 2;
    Badge(p, ImVec2(a.x + 28 * s, cy), 13, i + 1, best, cur);
    const float room = width - 66 * s;
    const std::string name = LessonName(d);
    const float px = p.fit(name, 18, room);
    p.text(ImVec2(a.x + 56 * s, cy - p.measure(name, px).y / 2), name, px, cur ? kText : kMuted);
}

void TitanTrainer::DrawLessonDetails(Actions& todo, float width) {
    const auto& d = library_[menuSelected_];
    const Painter p{ ImGui::GetWindowDrawList(), uiScale_ };
    const float s = p.s, gap = 10 * s;
    const int index = menuSelected_;
    const bool freeplay = inFreeplay_, lesson = d.isLesson();
    auto space = [s](float px) { ImGui::Dummy(ImVec2(1, px * s)); };
    auto setCvar = [this, &todo](const char* name, float v) { todo.push_back([this, name, v] { cvarManager->getCvar(name).setValue(v); }); };

    const std::string name = LessonName(d);
    Label(p, name.c_str(), p.fit(name, 28, width), kText, 0);
    Label(p, LessonSummary(d).c_str(), 17, kMuted, width);
    space(4);

    // The combo
    std::vector<HudState::Tile> tiles;
    for (const auto& k : d.steps) {
        const Icon icon = k.action == "dash" ? Icon::Dash : k.action == "lean" ? Icon::Lean : Icon::Jump;
        Dir dir = icon == Icon::Lean ? Dir::R : DashCoach::DirFromCode(k.dir);
        if (mirror_ && lesson && dir != Dir::None) { float f, sd; DashCoach::DirVector(dir, f, sd); dir = DashCoach::DirFromStick(f, -sd); }
        tiles.push_back({ icon, dir, HudState::TileState::Idle });
    }
    const size_t shown = std::min<size_t>(tiles.size(), 9);
    const ImVec2 ta = ImGui::GetCursorScreenPos();
    const float used = Dashes(p, ta, tiles, 42, 0, shown);
    if (tiles.size() > shown) p.text(ImVec2(ta.x + used + 10 * s, ta.y + 12 * s), "+" + std::to_string(tiles.size() - shown), 18, kMuted);
    ImGui::Dummy(ImVec2(width, 50 * s));

    const std::string best = lesson ? BestText(BestSpeed(d.id)) : "";
    const size_t n = d.dashes().size();
    std::string facts = (n == 1 ? Tr(Str::OneDash) : Tr(Str::ManyDashes, std::to_string(n))) + "   |   " +
                        Tr(Str::TopSpeed, std::to_string(static_cast<int>(d.goalSpeed)));
    if (lesson) facts += "   |   " + (best.empty() ? Tr(Str::NotCleared) : best);
    Label(p, facts.c_str(), 16, best.empty() ? kMuted : kGo, 0);
    space(6);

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
    static const float speeds[] = { 0.25f, 0.35f, 0.5f, 0.75f, 1.0f };
    int cur = -1;
    for (int i = 0; i < 5; ++i) if (std::fabs(speeds[i] - practiceSpeed_) < 0.01f) cur = i;
    Label(p, Tr(Str::PracticeSpeed, SpeedText(practiceSpeed_)).c_str(), 17, kText, 0);
    const int sp = Segments(p, "speed", { "0.25x", "0.35x", "0.50x", "0.75x", Tr(Str::RealSpeed) }, cur, width);
    if (sp >= 0) setCvar("tt_speed", speeds[sp]);
    space(2);
    Label(p, Lang::Raw(Str::FirstLean), 17, kText, 0);
    const int side = Segments(p, "side", { Tr(Str::LeftSide), Tr(Str::RightSide) }, mirror_ ? 0 : 1, width);
    if (side >= 0 && (side == 0) != mirror_) todo.push_back([this] { ToggleMirror(); });
    space(2);
    if (Switch(p, Lang::Raw(Str::AutoSpeed), autoSpeed_, width)) setCvar("tt_autospeed", !autoSpeed_);
    if (Switch(p, Lang::Raw(Str::GhostToggle), showGhost_, width)) setCvar("tt_ghost", !showGhost_);
    if (Switch(p, Lang::Raw(Str::InputsToggle), showInputs_, width)) setCvar("tt_inputs", !showInputs_);
}
