// Everything here runs on BakkesMod's render thread: never call the game directly, queue an action instead.
#include <windows.h>

#include "GameMenu.h"
#include "News.h"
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
    struct Item { ImGuiID id; ImVec2 a, b; int row; bool slider; int column; const void* window; }; // row: lesson index, or -1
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
        // They stay in their column, or in the list that scrolls, until its end: what is hidden there lies beyond the footer.
        auto beside = [&](const Item& it) { return cur->column ? it.column == cur->column : it.window == cur->window; };
        bool inColumn = false;
        if (dy) for (const auto& it : last) inColumn |= it.id != cur->id && beside(it) && gapTo(it) >= -4.0f;
        const Item* next = nullptr;
        if (dy) for (const auto& it : last) if (it.id != cur->id && (!inColumn || beside(it)) && gapTo(it) >= -4.0f && (!next || gapTo(it) < gapTo(*next))) next = &it;
        const Item* best = nullptr;
        float bestScore = FLT_MAX;
        for (const auto& it : last) {
            const float gap = gapTo(it);
            if (it.id == cur->id || gap < -4.0f || (inColumn && !beside(it)) || (next && (it.a.y >= next->b.y || it.b.y <= next->a.y))) continue;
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
    focus.items.push_back({ id, a, b, row, slider, focus.column, ImGui::GetCurrentWindow() });
    const bool chosen = focus.chooseNext && !focus.id;
    if (clicked || chosen) focus.id = id;
    focus.chooseNext = false;
    // Whole on the screen, with its frame, which stays inside the part of the window that scrolls.
    const ImRect in = ImGui::GetCurrentWindow()->InnerClipRect;
    if (((focus.visible && focus.moved) || chosen) && focus.id == id) {
        const float up = a.y - 8 * s - in.Min.y, down = b.y + 8 * s - in.Max.y;
        if (up < 0 || down > 0) ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + (up < 0 ? up : down), 0.0f, std::max(ImGui::GetScrollMaxY(), ImGui::GetScrollY() + down)));
    }
    if (!focus.visible || focus.covered || focus.id != id) return clicked || focus.accept == id;
    ImDrawList* const over = ImGui::GetForegroundDrawList();
    over->PushClipRect(ImVec2(in.Min.x - 5 * s, in.Min.y - 5 * s), ImVec2(in.Max.x + 5 * s, in.Max.y + 5 * s));
    over->AddRect(ImVec2(a.x - 3 * s, a.y - 3 * s), ImVec2(b.x + 3 * s, b.y + 3 * s), kText, 13 * s, ImDrawCornerFlags_All, 3 * s);
    over->PopClipRect();
    return clicked || focus.accept == id;
}

// 0: sent clips, 1: one was accepted, 2: helped a lesson, 3: several lessons.
int Tier(int accepted, int lessons) { return lessons >= 3 ? 3 : lessons ? 2 : accepted ? 1 : 0; }

// A contributor's nickname: the more they helped, the livelier. The colours slide along the letters.
void FancyName(const Painter& p, ImVec2 at, const std::string& name, float px, int tier) {
    if (tier <= 0) { p.text(at, name, px, kText); return; }
    const double now = ImGui::GetTime();
    const float s = p.s, across = 220 * s, slide = static_cast<float>(std::fmod(now * (tier == 1 ? 0.12 : tier == 2 ? 0.25 : 0.35), 1.0));
    auto mix = [](ImVec4 a, ImVec4 b, float k) { return ImVec4(a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k, 1.0f); };
    auto color = [&](float x) {
        const float t = (x - at.x) / across - slide, k = 0.5f + 0.5f * std::sin(6.2832f * t);
        if (tier == 1) return mix(ImVec4(0.55f, 0.80f, 1.0f, 1), ImVec4(0.22f, 0.74f, 0.97f, 1), k); // blue
        if (tier == 2) return mix(ImVec4(1.0f, 0.62f, 0.10f, 1), ImVec4(1.0f, 0.93f, 0.55f, 1), k);  // gold
        ImVec4 c(0, 0, 0, 1);
        ImGui::ColorConvertHSVtoRGB(t - std::floor(t), 0.55f, 1.0f, c.x, c.y, c.z); // all of them
        return c;
    };
    auto paint = [&](int from, float alpha) {
        for (int i = from; i < p.dl->VtxBuffer.Size; ++i) { ImVec4 c = color(p.dl->VtxBuffer[i].pos.x); c.w = alpha; p.dl->VtxBuffer[i].col = ImGui::ColorConvertFloat4ToU32(c); }
    };
    if (tier >= 2) { // a halo that breathes
        const float glow = 0.10f + 0.06f * static_cast<float>(std::sin(now * 2.2));
        for (const ImVec2& d : { ImVec2(-1.5f, 0), ImVec2(1.5f, 0), ImVec2(0, -1.5f), ImVec2(0, 1.5f) }) {
            const int from = p.dl->VtxBuffer.Size;
            p.text(ImVec2(at.x + d.x * s, at.y + d.y * s), name, px, kText);
            paint(from, glow);
        }
    }
    const int from = p.dl->VtxBuffer.Size;
    p.text(at, name, px, kText);
    paint(from, 1.0f);
}

// For a player whose clip became a lesson. Only they see it: BakkesMod shows nothing to the others. Returns its width.
float Badge(const Painter& p, ImVec2 left, int lessons) {
    const float s = p.s;
    const std::string text = Tr(Str::BadgeName);
    const ImVec2 m = p.measure(text, 15);
    const float w = m.x + 46 * s, h = 28 * s;
    const ImVec2 a(left.x, left.y - h / 2), b(left.x + w, left.y + h / 2), c(a.x + 19 * s, left.y);
    p.box(a, b, Rgba(52, 40, 12), 14);
    p.dl->AddRect(a, b, kWait, 14 * s, ImDrawCornerFlags_All, 1.5f * s);
    ImVec2 star[10];
    const float turn = 0.12f * static_cast<float>(std::sin(ImGui::GetTime() * 1.6));
    for (int i = 0; i < 10; ++i) {
        const float r = (i % 2 ? 3.6f : 8.0f) * s, ang = turn - 1.5708f + i * 0.62832f;
        star[i] = ImVec2(c.x + r * std::cos(ang), c.y + r * std::sin(ang));
    }
    for (int i = 0; i < 10; ++i) p.dl->AddTriangleFilled(c, star[i], star[(i + 1) % 10], kWait);
    FancyName(p, ImVec2(a.x + 33 * s, left.y - m.y / 2), text, 15, std::max(2, Tier(0, lessons)));
    return w;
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
bool TitanTrainer::IsActiveOverlay() { return UiOpen() && !(playing_ && playerHidden_); } // measured in game: true shows a mouse cursor, which the HUD must not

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
    if (playing_ && (playerHidden_ || playerMoving_)) { playerHidden_ = playerMoving_ = false; return; }
    if (playing_) { gameWrapper->Execute([this](GameWrapper*) { StopPlaying(true); }); return; }
    if (menuVisible_ && osk_.open) { osk_.open = false; keepPage_ = true; return; }
    if (menuVisible_ && typing_) { typing_ = false; keepPage_ = true; return; }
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
    // Same moment for the video: nothing of the plugin is in the picture yet.
    if (export_ != Export::None || filming_) {
        ImDrawList* const back = ImGui::GetBackgroundDrawList();
        back->AddCallback([](const ImDrawList*, const ImDrawCmd*) { FilmPicture(); }, nullptr);
        back->AddRectFilled(ImVec2(-9, -9), ImVec2(-8, -8), 0xFF000000); // off the screen: ImGui skips a list that draws nothing
    }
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
        else if (UiOpen() && !typing_ && !osk_.open) { // the keyboard comes through ImGui; Escape is handled by BakkesMod, which closes the window
            for (Nav n : { Nav::Up, Nav::Down, Nav::Left, Nav::Right, Nav::Accept, Nav::Back, Nav::PrevTab, Nav::NextTab }) {
                const auto a = static_cast<Action>(static_cast<int>(Action::NavUp) + static_cast<int>(n));
                if (UiKeyPressed(a, n < Nav::Accept && !(playing_ && !playerMoving_ && n >= Nav::Left))) { usingPad_ = false; PushNav(n); }
            }
            if (menuVisible_ || playing_) ReadQuickKeys();
            keySeek_ = playing_ ? UiKeyDown(Action::NavRight) - UiKeyDown(Action::NavLeft) : 0;
            keyFine_ = playing_ && UiKeyDown(Action::SeekFine);
            keyFast_ = playing_ && UiKeyDown(Action::SeekFast);
            const ImVec2 m = ImGui::GetIO().MouseDelta;
            if (m.x != 0.0f || m.y != 0.0f) usingPad_ = false;
            if (MenuKeyReleased()) { if (playing_) PushNav(Nav::Back); else menuVisible_ = listOpen_ = false; }
        }
        // One thing at a time: the HUD makes room for the menu or the lesson list.
        if (menuVisible_ && page_ == Page::Layout && !keepPage_ && ImGui::GetFrameCount() != menuFrame_ + 1) page_ = Page::Packs; // closed from there, and open again
        if (menuVisible_ && page_ == Page::Layout) DrawLayout(todo);
        else if (menuVisible_) DrawMenu(todo);
        else if (hud.visible && listOpen_) DrawLessonPicker(todo);
        else if (hud.visible) DrawHud(hud);
        else if (hud.play.video) DrawExport(hud, todo);
        else if (hud.play.on && playerHidden_) DrawHiddenPlayer(hud, todo);
        else if (hud.play.on) DrawPlayer(hud, todo);
        else if (hud.menuHint) {
            if (!hud.rec.on) DrawMenuHint();
            DrawRecording(hud);
        }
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
    const std::string rec = placing_ ? "" : KeyOf(Action::Record, usingPad_), recText = rec.empty() ? "" : Tr(RecordHeld(usingPad_) ? Str::RecStartHold : Str::RecStart); // and the one that records
    const float recCap = rec.empty() ? 0.0f : KeyCap(p, 0, 0, rec, playStation_, false), more = rec.empty() ? 0.0f : recCap + p.measure(recText, 15).x + 26 * s;
    const float w = cap + m.x + 28 * s + more;
    const ImVec2 at = Place(Element::Hint, ImVec2(w, 32 * s), ImVec2(scr.x / 2, scr.y - 8.5f * uiScale_), 0.5f, 1.0f);
    const float x = at.x, cy = at.y + 16 * s;
    p.box(ImVec2(x, cy - 16 * s), ImVec2(x + w, cy + 16 * s), Rgba(10, 14, 24, 110), 16);
    KeyCap(p, x + 10 * s, cy, key, playStation_);
    p.text(ImVec2(x + cap + 18 * s, cy - m.y / 2), text, 15, Rgba(235, 240, 250, 190));
    if (rec.empty()) return;
    const float rx = x + cap + m.x + 36 * s;
    KeyCap(p, rx, cy, rec, playStation_);
    p.text(ImVec2(rx + recCap + 8 * s, cy - m.y / 2), recText, 15, Rgba(235, 240, 250, 190));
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
    if (page < Page::Keys && page != Page::Lesson) lessonShared_ = false; // the keys and the display come back to it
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
    if (!wasOpen) osk_.open = false;
    menuFrame_ = ImGui::GetFrameCount();
    menuSelected_ = std::clamp(menuSelected_, 0, std::max(0, static_cast<int>(library_.size()) - 1));
    if (!wasOpen) { // during a lesson, straight to it
        if (!keepPage_.exchange(false)) {
            const bool takes = openTakes_.exchange(false); // just recorded
            OpenPage(running_ ? Page::Lesson : takes ? Page::Takes : Page::Packs);
            newsOpen_ = false;
            if (newsUnseen_.exchange(false)) { // once after an update
                OpenNews(0);
                todo.push_back([this] { cvarManager->getCvar("tt_news_seen").setValue(std::string(kNews[0].version)); cvarManager->executeCommand("writeconfig", false); });
            }
        }
        focus.visible = usingPad_;
        wasOpen = true;
    }
    if (newsOpen_) { DrawNews(); return; }
    focus.begin();
    focus.covered = langOpen_ || osk_.open;
    static Page before = Page::Packs;
    if (page_ == Page::Takes && (before != Page::Takes || !wasDrawn)) todo.push_back([this] { LoadTakes(); RefreshGameKeys(); }); // files may have come or gone
    before = page_;
    auto back = [this] {
        if (capture_ != Capture::None) capture_ = Capture::None;
        else if (page_ >= Page::Keys) OpenPage(pageBefore_);
        else if (page_ == Page::Lesson && lessonShared_) OpenPage(Page::Shared);
        else if (page_ == Page::Lesson) OpenPage(library_[menuSelected_].isLesson() ? Page::Lessons : Page::Clips);
        else if (page_ == Page::Lessons) OpenPage(Page::Packs);
        else if (page_ == Page::Take || page_ == Page::Shared) OpenPage(Page::Takes);
        else if (page_ == Page::Share || page_ == Page::Video) OpenPage(Page::Take);
        else menuVisible_ = false;
    };
    if (focus.id && !focus.find(focus.id)) focus.id = 0;
    if (!focus.id && (page_ == Page::Lessons || page_ == Page::Clips)) if (const auto* r = focus.findRow(menuSelected_)) focus.id = r->id;
    const Page from = page_; // one button can be the shortcut of two pages
    for (Nav v : TakeNav()) {
        if (osk_.open) { OskKey(v, todo); continue; }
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
            if (page_ == Page::Packs || page_ == Page::Clips || page_ == Page::Takes) { OpenTab(std::clamp(Tab() + (v == Nav::NextTab ? 1 : -1), 0, 2)); focus.visible = true; }
            else if (page_ == Page::Lesson) StepLesson(v == Nav::NextTab ? 1 : -1);
            else if (page_ == Page::Look) focus.enter(v == Nav::NextTab ? 2 : 1);
            break;
        case Nav::Hide: // the shortcut of its main button
            if (from == Page::Look) { OpenPage(Page::Layout); layoutPanel_ = false; }
            break;
        case Nav::MenuLook: if (from != Page::Look) OpenPage(Page::Look); break;
        case Nav::MenuKeys: if (from != Page::Keys) OpenPage(Page::Keys); break;
        case Nav::MenuLang: OpenLanguages(true); break;
        case Nav::MenuNews: OpenNews(roadmapUnseen_ ? 1 : 0); break;
        case Nav::MenuPeople: if (from != Page::People) OpenPage(Page::People); break;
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
        else if (page == Page::Takes) sub = Tr(Str::RecHelp);
        else if (page == Page::Take) { title = takeSelected_ < static_cast<int>(takes_.size()) ? takes_[takeSelected_].info.name : ""; sub = Tr(Str::RecTab); }
        else if (page == Page::Video) { title = Tr(Str::VideoBtn); sub = takeSelected_ >= 0 && takeSelected_ < static_cast<int>(takes_.size()) ? takes_[takeSelected_].info.name : ""; }
        else if (page == Page::Share) { title = Tr(Str::ShareBtn); sub = Tr(Str::RecTab); }
        else if (page == Page::Shared) { title = Tr(Str::ShareMineTitle); sub = Tr(Str::RecTab); }
        else if (page == Page::People) { title = Tr(Str::PeopleTitle); sub = "TitanTrainer"; }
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
        static Page scrolled = Page::Packs;
        if (scrolled != page) { scrolled = page; ImGui::SetScrollY(0.0f); } // from its top, unless something further has the focus
        if (library_.empty()) Label({ ImGui::GetWindowDrawList(), s }, loadReport_.c_str(), 16, kBad, room.x);
        else if (page == Page::Packs || page == Page::Clips) { DrawTabs(room.x); page == Page::Packs ? DrawPacks(room.x) : DrawPackLessons(room.x); }
        else if (page == Page::Lessons) DrawPackLessons(room.x);
        else if (page == Page::Lesson) DrawLessonPage(todo, room);
        typing_ = false;
        if (page == Page::Takes) { DrawTabs(room.x); DrawTakes(todo, room.x); }
        else if (page == Page::Take) DrawTake(todo, room.x);
        else if (page == Page::Video) DrawVideo(todo, room.x);
        else if (page == Page::Share) DrawShare(todo, room.x);
        else if (page == Page::Shared) DrawShared(todo, room.x);
        else if (page == Page::People) DrawPeople(room.x);
        if (page == Page::Keys) DrawKeysPage(todo, room.x);
        else if (page == Page::Look) DrawLookPage(todo, room.x);
        ImGui::EndChild();

        float tx = o.x + side;
        if (page != Page::Packs && page != Page::Clips && page != Page::Takes) {
            const ImVec2 c(tx + 20 * s, o.y + 46 * s);
            ImGui::SetCursorScreenPos(ImVec2(c.x - 20 * s, c.y - 20 * s));
            if (Focusable(ImGui::InvisibleButton("back", ImVec2(40 * s, 40 * s)), s)) back();
            p.dl->AddCircleFilled(c, 20 * s, ImGui::IsItemHovered() ? kLine : kSurfaceHi, 28);
            p.arrow(c, 9 * s, Dir::L, kText);
            tx += 56 * s;
        }
        const float titleW = size.x - (tx - o.x) - 560 * s;
        p.text(ImVec2(tx, o.y + 18 * s), title, p.fit(title, 30, titleW), kText);
        if (page == Page::Packs || page == Page::Clips || page == Page::Takes) if (const int made = static_cast<int>(book_.lessons.size())) Badge(p, ImVec2(tx + p.measure(title, 30).x + 14 * s, o.y + 36 * s), made);
        p.text(ImVec2(tx, o.y + 56 * s), sub, p.fit(sub, 16, titleW), kMuted);

        // Display, keys, language, close: each with its shortcut
        int conflicts = 0;
        if (conflictsShown_) for (int t = kMenuShortcut; t < kActionCount; ++t) for (bool pad : { false, true }) conflicts += !Conflict(t, pad).empty();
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
        if (Focusable(ImGui::InvisibleButton("news", ImVec2(newsW, nb.y - na.y)), s)) OpenNews(roadmapUnseen_ ? 1 : 0);
        p.box(na, nb, ImGui::IsItemHovered() ? kLine : kSurfaceHi, 10);
        if (roadmapUnseen_) { // "What's next?" has changed: it breathes, slowly
            const float glow = 0.5f - 0.5f * static_cast<float>(std::cos(std::fmod(Now(), 2.6) * 6.2832 / 2.6));
            p.box(na, nb, Fade(kAccent, 0.10f + 0.16f * glow), 10);
            p.dl->AddRect(na, nb, Fade(kAccent, 0.25f + 0.55f * glow), 10 * s, ImDrawCornerFlags_All, 1.5f * s);
            p.dl->AddCircleFilled(ImVec2(nb.x - 4 * s, na.y + 4 * s), 5 * s, kAccent, 16);
        }
        if (!newsKey.empty()) KeyCap(p, na.x + 10 * s, fy, newsKey, playStation_);
        p.textMid(ImVec2((na.x + 10 * s + keyW + nb.x - 14 * s) / 2, fy), news, 15, kText);
        // The contributors, from any page
        const std::string people = Tr(Str::PeopleTitle), peopleKey = QuickKey(Nav::MenuPeople, usingPad_);
        const float pKeyW = peopleKey.empty() ? 0.0f : KeyCap(p, 0, 0, peopleKey, playStation_, false) + 6 * s, peopleW = p.measure(people, 15).x + pKeyW + 24 * s;
        const ImVec2 pa(na.x - 10 * s - peopleW, na.y), pb(pa.x + peopleW, nb.y);
        const bool onPeople = page == Page::People;
        ImGui::SetCursorScreenPos(pa);
        if (Focusable(ImGui::InvisibleButton("people", ImVec2(peopleW, pb.y - pa.y)), s) && !onPeople) OpenPage(Page::People);
        p.box(pa, pb, onPeople ? kAccent : ImGui::IsItemHovered() ? kLine : kSurfaceHi, 10);
        if (!peopleKey.empty()) KeyCap(p, pa.x + 10 * s, fy, peopleKey, playStation_);
        p.textMid(ImVec2((pa.x + 10 * s + pKeyW + pb.x - 14 * s) / 2, fy), people, 15, onPeople ? kInk : kText);
        const ImVec2 vm = p.measure(version, 14);
        p.text(ImVec2(pa.x - 12 * s - vm.x, fy - vm.y / 2), version, 14, kMuted);
    }
    ImGui::End();
    if (osk_.open) DrawOsk(todo, menuPos_, size);
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(5);
}

void TitanTrainer::DrawPacks(float width) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, pic = 420 * s, hgt = 236 * s;

    // Keys that would do two things at once: say it before anything else
    std::string clash;
    if (conflictsShown_) for (bool pad : { false, true })
        for (int t = kMenuShortcut; t < kActionCount; ++t)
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
    const float cy = a.y + 18 * p.s, w = std::min(width, 690 * p.s);
    float x = a.x;
    if (const std::string key = KeyOf(Action::PrevTab, usingPad_); !key.empty()) x += KeyCap(p, x, cy, key, playStation_) + 10 * p.s;
    ImGui::SetCursorScreenPos(ImVec2(x, a.y));
    const int tab = Segments(p, "tabs", { Tr(Str::Learn), Tr(Str::WatchTitan), Tr(Str::RecTab) }, Tab(), w);
    if (const std::string key = KeyOf(Action::NextTab, usingPad_); !key.empty()) KeyCap(p, x + w + 10 * p.s, cy, key, playStation_);
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + 52 * p.s));
    if (tab >= 0) OpenTab(tab);
}

void TitanTrainer::StepLesson(int by) {
    for (int i = menuSelected_ + by; i >= 0 && i < static_cast<int>(library_.size()); i += by)
        if (library_[i].pack == library_[menuSelected_].pack) { menuSelected_ = i; return; }
}

int TitanTrainer::Tab() const {
    if (page_ >= Page::Takes && page_ <= Page::Shared) return 2;
    return page_ == Page::Clips || (page_ == Page::Lesson && !library_.empty() && !library_[menuSelected_].isLesson());
}

void TitanTrainer::OpenTab(int tab) {
    if (tab == Tab()) return;
    if (tab == 2) { OpenPage(Page::Takes); return; }
    const bool clips = tab == 1;
    if (library_.empty()) return;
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
                const std::string text = Tr(target == static_cast<int>(Action::Record) ? Str::ConflictInstead : Str::ConflictRow, clash);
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
    line(static_cast<int>(Action::Record));
    // Pressed or held, for each device
    const std::string mode = Tr(Str::RecMode);
    p.text(ImVec2(o.x + 4 * s, y + row / 2 - p.measure(mode, 17).y / 2), mode, p.fit(mode, 17, xs[0] - 12 * s), kText);
    for (int pad = 0; pad < 2; ++pad) {
        const bool shared = RecordShared(pad == 1), held = RecordHeld(pad == 1);
        const ImVec2 a(o.x + xs[pad], y + 3 * s), b(a.x + cellW, a.y + row - 6 * s);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(pad);
        if (Focusable(ImGui::InvisibleButton("mode", ImVec2(cellW, b.y - a.y)), s)) todo.push_back([this, pad] { SwitchRecordMode(pad == 1); });
        ImGui::PopID();
        p.box(a, b, kSurface, 8);
        if (!shared) for (int hold = 0; hold < 2; ++hold) {
            const float x0 = a.x + hold * cellW / 2;
            const bool on = held == (hold == 1);
            if (on) p.box(ImVec2(x0, a.y), ImVec2(x0 + cellW / 2, b.y), kAccent, 8);
            p.textMid(ImVec2(x0 + cellW / 4, (a.y + b.y) / 2), Tr(hold ? Str::RecModeHold : Str::RecModePress), 15, on ? kInk : kMuted, cellW / 2 - 8 * s);
        } else { // the key of the menu: nothing to choose
            p.textMid(ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), Tr(Str::RecModeHold), 15, kText, cellW - 8 * s);
            const std::string why = Tr(Str::RecModeShared);
            p.text(ImVec2(b.x + 8 * s, a.y + 6 * s), why, p.fit(why, 14, 138 * s), kMuted);
        }
    }
    y += row;
    heading(Str::BindLesson);
    for (int a = static_cast<int>(Action::Lessons); a <= static_cast<int>(Action::Right); ++a) line(a);
    heading(Str::BindMenu);
    for (int a = static_cast<int>(Action::NavUp); a <= static_cast<int>(Action::Warnings); ++a) line(a);
    heading(Str::LookButton);
    for (int a = static_cast<int>(Action::Hide); a <= static_cast<int>(Action::Bigger); ++a) line(a);
    heading(Str::RecTab);
    for (int a = static_cast<int>(Action::ShowPlayer); a <= static_cast<int>(Action::SeekFast); ++a) line(a);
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
    if (d.community) { // named only if they asked for it, and read from the server: a nickname can be removed at any time
        boardSeen_ = Now();
        if (const auto it = board_.lessons.find(d.id); it != board_.lessons.end() && !it->second.empty()) {
            const ImVec2 a = ImGui::GetCursorScreenPos();
            const std::string with = Tr(Str::PeopleWith);
            p.text(a, with, 16, kMuted);
            float x = a.x + p.measure(with, 16).x + 8 * s, y = a.y;
            for (const std::string& nick : it->second) {
                int tier = 2;
                for (const Share::Person& who : board_.people) if (who.nick == nick) tier = std::max(tier, Tier(who.accepted, who.lessons));
                const ImVec2 m = p.measure(nick, 16);
                if (x + m.x > a.x + width) { x = a.x; y += m.y + 4 * s; }
                FancyName(p, ImVec2(x, y), nick, 16, tier);
                x += m.x + 14 * s;
            }
            ImGui::Dummy(ImVec2(1, y - a.y + 24 * s));
        }
    }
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

// ---------------------------------------------------------------------------
// Mechanics recorded by the player (Recorder.cpp)
// ---------------------------------------------------------------------------

namespace {
using Rec::kNameLetters;
std::string Clock(double seconds) {
    char b[24];
    const long long tenths = std::llround(std::max(0.0, seconds) * 10); // first, else "0:60.0"
    std::snprintf(b, sizeof(b), "%lld:%02lld.%lld", tenths / 600, tenths / 10 % 60, tenths % 10);
    return b;
}
}

// Where the player is on the way to a shared clip: record, pick, share.
void TitanTrainer::DrawSteps(float width, int current) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, r = 15 * s, part = width / 3;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float cy = a.y + 20 * s;
    const Str names[] = { Str::RecStep1, Str::RecStep2, Str::RecStep3 };
    float end = 0; // of the step before, for the line between them
    for (int i = 0; i < 3; ++i) {
        const std::string name = Tr(names[i]);
        const float px = p.fit(name, 18, part - 2 * r - 50 * s), tw = p.measure(name, px).x, x = a.x + part * i + (i == 2 ? part - 2 * r - 12 * s - tw : i == 1 ? (part - 2 * r - 12 * s - tw) / 2 : 0);
        const ImVec2 c(x + r, cy);
        const bool done = i < current, now = i == current;
        p.dl->AddCircleFilled(c, r, done ? kGo : now ? kAccent : kSurfaceHi, 28);
        if (done) p.check(c, r, kInk);
        else p.textMid(c, std::to_string(i + 1), 16, now ? kInk : kMuted);
        p.text(ImVec2(x + 2 * r + 10 * s, cy - p.measure(name, px).y / 2), name, px, now ? kText : kMuted);
        if (i) p.dl->AddLine(ImVec2(end + 14 * s, cy), ImVec2(x - 14 * s, cy), i <= current ? kGo : kLine, 2 * s);
        end = x + 2 * r + 10 * s + tw;
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + 50 * s));
    ImGui::Dummy(ImVec2(1, 1));
}

// The moving picture of a clip, or how far it is from being made.
void TitanTrainer::DrawFilm(ImVec2 a, ImVec2 b, const Saved& take, float round, float zoom) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    float shape = 16.0f / 9.0f;
    const ImTextureID pic = take.film ? Preview::File(FilmPath(take.path), shape) : nullptr;
    if (pic) { // the middle of a wider screen; closer, on the car, which is a little below the middle
        const float w = std::min(1.0f, (b.x - a.x) / (b.y - a.y) / shape) / zoom, h = 1.0f / zoom, top = (1.0f - h) * 0.75f;
        p.dl->AddImageRounded(pic, a, b, ImVec2(0.5f - w / 2, top), ImVec2(0.5f + w / 2, top + h), 0xFFFFFFFF, round * p.s, ImDrawCornerFlags_All);
        return;
    }
    p.box(a, b, kBgMenu, round);
    const ImVec2 c((a.x + b.x) / 2, (a.y + b.y) / 2);
    if (take.film || filmFailed_.count(take.path)) return;
    const float w = (b.x - a.x) * 0.5f, h = 4 * p.s, done = filmNow_ == take.path ? filmDone_ : 0.0f;
    p.dl->AddRectFilled(ImVec2(c.x - w / 2, c.y - h / 2), ImVec2(c.x + w / 2, c.y + h / 2), kLine, h / 2);
    if (done > 0.0f) p.dl->AddRectFilled(ImVec2(c.x - w / 2, c.y - h / 2), ImVec2(c.x - w / 2 + w * done, c.y + h / 2), kAccent, h / 2);
}

// The players who helped, best first.
void TitanTrainer::DrawPeople(float width) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, row = 56 * s;
    boardSeen_ = Now();
    Label(p, Lang::Raw(Str::PeopleHelp), 17, kText, width);
    ImGui::Dummy(ImVec2(1, 6 * s));
    if (board_.people.empty()) {
        const DoorState state = boardState_;
        if (state == DoorState::NoAnswer || doorState_ == DoorState::NoAnswer) Label(p, Lang::Raw(Str::ShareNoNet), 17, kWait, width);
        else Label(p, Lang::Raw(state == DoorState::Open || doorState_ == DoorState::Closed ? Str::PeopleNone : Str::PeopleWait), 18, kMuted, width);
        return;
    }
    // Same nickname as this player: the server only shows approved ones, each given to one player.
    int rank = 0;
    const std::string language = Lang::kCodes[Lang::current];
    const bool zeroIsOne = language == "fr" || language == "pt"; // "0 leçon", but "0 lessons"
    for (size_t i = 0; i < board_.people.size(); ++i) {
        const Share::Person& who = board_.people[i];
        const Share::Person& before = board_.people[i ? i - 1 : 0];
        if (!i || who.lessons != before.lessons || who.accepted != before.accepted || who.sent != before.sent) rank = static_cast<int>(i) + 1; // equals share a rank
        const bool me = !book_.shown.empty() && who.nick == book_.shown;
        ImGui::PushID(static_cast<int>(i));
        focus.chooseNext = true;
        Focusable(ImGui::InvisibleButton("row", ImVec2(width, row)), s); // to scroll with the keyboard and the controller
        ImGui::PopID();
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const float cy = (a.y + b.y) / 2;
        p.box(a, b, me ? kSurfaceHi : kSurface, 12);
        const std::string place = std::to_string(rank);
        const ImVec2 r = p.measure(place, 20);
        p.text(ImVec2(a.x + 32 * s - r.x / 2, cy - r.y / 2), place, 20, rank == 1 ? kWait : rank <= 3 ? kText : kMuted);
        float x = b.x - 18 * s;
        for (const auto& [n, one, many] : { std::tuple{ who.sent, Str::PeopleSentOne, Str::PeopleSent }, std::tuple{ who.accepted, Str::PeopleKeptOne, Str::PeopleKept }, std::tuple{ who.lessons, Str::PeopleLesson, Str::PeopleLessons } }) {
            const std::string t = Tr(n == 1 || (n == 0 && zeroIsOne) ? one : many, std::to_string(n));
            const ImVec2 m = p.measure(t, 16);
            p.text(ImVec2(x - m.x, cy - m.y / 2), t, 16, n ? kText : kMuted);
            x -= 148 * s;
        }
        const float room = x - a.x - 64 * s - (me ? 70 * s : 0), px = p.fit(who.nick, 22, room);
        const ImVec2 m = p.measure(who.nick, px);
        FancyName(p, ImVec2(a.x + 64 * s, cy - m.y / 2), who.nick, px, Tier(who.accepted, who.lessons));
        if (me) p.chip(a.x + 64 * s + m.x + 12 * s, cy, Tr(Str::PeopleYou), kAccent, kInk);
    }
}

// What became of a shared clip, as a chip.
struct Stage { Str text = Str::ShareWaiting; ImU32 back = kSurfaceHi, ink = kText; };
static Stage StageOf(const Share::Clip& c, bool leaving) {
    using Share::State;
    switch (c.state) {
    case State::Queued: return leaving ? Stage{ Str::ShareLeaving, kAccent, kInk } : Stage{ Str::ShareQueued };
    case State::Failed: return { Str::ShareFailed, kWait, kInk };
    case State::Dropped: return { Str::ShareDropped };
    case State::Review: return { Str::ShareReview, kAccent, kInk };
    case State::Accepted: return { Str::ShareAccepted, kGo, kInk };
    case State::Used: return { Str::ShareUsed, kGo, kInk };
    case State::Refused: return { Str::ShareRefused };
    case State::Gone: return { Str::ShareIsGone };
    default: return { Str::ShareWaiting, kAccent, kInk };
    }
}

void TitanTrainer::DrawTakes(Actions& todo, float width) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, gap = 12 * s;
    DrawSteps(width, takes_.empty() ? 0 : 1);
    if (recNoteBad_ && Now() < recNoteUntil_) Label(p, recNote_.c_str(), 17, kWait, width);
    if (!inFreeplay_) {
        Label(p, Lang::Raw(Str::RecNeed), 17, kWait, width);
        focus.chooseNext = takes_.empty();
        if (BigButton(p, Lang::Raw(Str::OpenFreeplay), ImVec2(width, 50 * s), true)) todo.push_back([this] { OpenFreeplay(); });
    } else if (!running_) {
        const ImVec2 b((width - gap) / 2, 50 * s);
        focus.chooseNext = takes_.empty(); // else the latest one
        if (BigButton(p, Lang::Raw(Str::RecStart), b, true)) todo.push_back([this] { ToggleRecording(); });
        ImGui::SameLine(0, gap);
        const int seconds = keptTicks_ / Rec::kRate;
        if (BigButton(p, Tr(Str::RecKeep, std::to_string(seconds > 1 ? seconds : Rec::kKeptSeconds)).c_str(), b, false, seconds > 1, "keep")) todo.push_back([this] { KeepLast(); });
        if (const std::string key = KeyOf(Action::Record, usingPad_); !key.empty()) {
            const ImVec2 a = ImGui::GetCursorScreenPos();
            const std::string hold = Tr(RecordHeld(usingPad_) ? Str::RecHold : Str::RecPress, KeyToken(key));
            const ImVec2 m = Rich(p, a, hold, 16, 0, playStation_, 0, false);
            Rich(p, ImVec2(a.x + (b.x - m.x) / 2, a.y), hold, 16, kMuted, playStation_);
            ImGui::Dummy(ImVec2(1, m.y));
        }
    }
    // A key that also drives the car. Said even when the warnings of the lessons are off.
    // Of both devices: with a mouse click the player is on keyboard, and the line must not leave under the mouse.
    const int record = static_cast<int>(Action::Record);
    const bool pad = usingPad_ ? !Conflict(record, true).empty() : Conflict(record, false).empty();
    if (const std::string clash = Conflict(record, pad); !clash.empty()) {
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + width, a.y + 48 * s);
        p.box(a, b, Rgba(66, 50, 14), 10);
        const std::string text = Tr(Str::RecClash, KeyToken(KeyOf(Action::Record, pad)), clash);
        const ImVec2 m = Rich(p, a, text, 16, 0, playStation_, 0, false);
        Rich(p, ImVec2(a.x + 16 * s, (a.y + b.y - m.y) / 2), text, 16, kText, playStation_);
        ImGui::SetCursorScreenPos(ImVec2(b.x - 246 * s, a.y + 7 * s));
        if (BigButton(p, Lang::Raw(Str::ConflictFix), ImVec2(236 * s, 34 * s), true)) todo.push_back([this, pad] { FixConflict(static_cast<int>(Action::Record), pad); });
        ImGui::SetCursorScreenPos(ImVec2(a.x, b.y + 4 * s));
        ImGui::Dummy(ImVec2(1, 1));
    }
    if (!book_.clips.empty() && BigButton(p, Tr(Str::ShareMine, std::to_string(book_.clips.size())).c_str(), ImVec2(width, 44 * s), false, true, "shared")) OpenPage(Page::Shared);
    ImGui::Dummy(ImVec2(1, 4 * s));
    if (takes_.empty()) {
        Label(p, Lang::Raw(Str::RecEmpty), 18, kMuted, width);
        return;
    }
    // The next clip to film: the one the player is on, then those on screen, then the others.
    int film = -1, filmRank = 0;
    for (int i = 0; i < static_cast<int>(takes_.size()); ++i) {
        const Rec::Take& t = takes_[i].info;
        const bool ready = t.to - t.from <= Rec::kShareTicks;
        const float row = (ready ? 116 : 64) * s, left = ready ? 212 * s : 66 * s, up = ready ? 26 * s : 0;
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + width, a.y + row);
        const bool seen = ImGui::IsRectVisible(a, b);
        ImGui::PushID(reinterpret_cast<const char*>(takes_[i].path.filename().u8string().c_str()));
        if (i == std::clamp(takeSelected_, 0, static_cast<int>(takes_.size()) - 1)) focus.chooseNext = true; // back where the player was
        const bool clicked = ImGui::InvisibleButton("take", ImVec2(width, row)), hovered = ImGui::IsItemHovered();
        const bool open = Focusable(clicked, s), active = Chosen(hovered);
        ImGui::PopID();
        p.box(a, b, active ? kSurfaceHi : kSurface, 12);
        if (const int rank = active ? 3 : seen ? 2 : 1; ready && !takes_[i].film && rank > filmRank && !filmFailed_.count(takes_[i].path)) { film = i; filmRank = rank; }
        if (ready && seen) DrawFilm(ImVec2(a.x + 6 * s, a.y + 6 * s), ImVec2(a.x + 6 * s + (row - 12 * s) * 16 / 9, b.y - 6 * s), takes_[i], 8, 1.4f);
        const ImVec2 c(a.x + 34 * s, a.y + row / 2);
        if (!ready) p.dl->AddCircleFilled(c, 17 * s, active ? kAccent : kSurfaceHi, 28);
        if (!ready) p.dl->AddTriangleFilled(ImVec2(c.x - 5 * s, c.y - 8 * s), ImVec2(c.x - 5 * s, c.y + 8 * s), ImVec2(c.x + 9 * s, c.y), active ? kInk : kText);
        const Share::Clip* sent = SharedOf(takes_[i].path);
        const Stage st = sent ? StageOf(*sent, call_ == Call::Send && callClip_ == sent->id) : Stage{};
        const std::string length = Clock(t.seconds());
        const float lw = p.measure(length, 20).x;
        p.text(ImVec2(b.x - 22 * s - lw, c.y - p.measure(length, 20).y / 2), length, 20, kText);
        const float chip = p.chip(b.x - 46 * s - p.measure("00:00.0", 20).x, c.y, Tr(sent ? st.text : ready ? Str::RecReady : Str::RecToCut), sent ? st.back : ready ? kGo : kLine, sent ? st.ink : ready ? kInk : kText, true);
        p.text(ImVec2(a.x + left, a.y + 9 * s + up), t.name, p.fit(t.name, 20, width - chip - left - 164 * s), kText);
        p.text(ImVec2(a.x + left, a.y + 37 * s + up), t.clip ? std::string("Clip   |   ") + t.created : t.created, 15, t.clip ? kAccent : kMuted);
        if (open) { takeSelected_ = i; OpenPage(Page::Take); }
        ImGui::Dummy(ImVec2(1, 2 * s));
    }
    filmWanted_ = film < 0 ? std::filesystem::path() : takes_[film].path;
    filmAsked_ = Now();
}

static std::string DateText(const std::string& iso);

// A text box with its title: typed on the keyboard, or with the one on the screen for a controller.
bool TitanTrainer::DrawField(const char* id, const char* title, char* text, size_t most, int letters, float width) {
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s;
    bool done = fieldDone_ == text;
    if (done) fieldDone_ = nullptr;
    Label(p, title, 17, kMuted, 0);
    const auto [font, size] = p.fontFor(20);
    ImGui::PushFont(font);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14 * s, 10 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10 * s);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, kSurface);
    ImGui::PushStyleColor(ImGuiCol_Text, kText);
    ImGui::PushItemWidth(width);
    ImGui::InputText(id, text, most);
    typing_ |= ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        std::snprintf(text, most, "%s", Text::Clean(text, letters).c_str());
        done = true;
    }
    Focusable(false, s);
    if (focus.accept == ImGui::GetItemID()) {
        if (!usingPad_) ImGui::SetKeyboardFocusHere(-1);
        else OpenOsk(title, text, letters, [this, text, most](Actions&, const std::string& to) {
            std::snprintf(text, most, "%s", to.c_str());
            fieldDone_ = text;
        });
    }
    ImGui::PopItemWidth();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
    return done;
}

// What the video will look like.
void TitanTrainer::DrawVideo(Actions& todo, float width) {
    if (takeSelected_ < 0 || takeSelected_ >= static_cast<int>(takes_.size())) { takeSelected_ = 0; OpenPage(Page::Takes); return; }
    const Saved& saved = takes_[takeSelected_];
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, gap = 12 * s;
    auto set = [&](const char* name, int v) { todo.push_back([this, name, v] { cvarManager->getCvar(name).setValue(v); cvarManager->executeCommand("writeconfig", false); }); };
    Label(p, Tr(Str::VideoHow, Clock((saved.info.to - saved.info.from) / static_cast<double>(Rec::kRate) + 3)).c_str(), 18, kText, width);
    ImGui::Dummy(ImVec2(1, 8 * s));
    // Only the sizes smaller than the screen, then the screen itself: a bigger picture would not be sharper.
    const int screen = static_cast<int>(ImGui::GetIO().DisplaySize.y);
    std::vector<int> sizes;
    std::vector<std::string> names;
    for (int h : { 720, 1080 }) if (h < screen) { sizes.push_back(h); names.push_back(std::to_string(h) + "p"); }
    sizes.push_back(0);
    names.push_back(Tr(Str::VideoScreen, std::to_string(screen) + "p"));
    int chosen = static_cast<int>(sizes.size()) - 1;
    for (int i = 0; i < static_cast<int>(sizes.size()); ++i) if (sizes[i] == videoSize_) chosen = i;
    Label(p, Lang::Raw(Str::VideoSize), 17, kMuted, 0);
    focus.chooseNext = true;
    if (const int i = Segments(p, "size", names, chosen, width); i >= 0 && i != chosen) set("tt_video_size", sizes[i]);
    ImGui::Dummy(ImVec2(1, 8 * s));
    Label(p, Lang::Raw(Str::VideoGraphics), 17, kMuted, 0);
    if (const int i = Segments(p, "graphics", { Tr(Str::VideoMine), Tr(Str::VideoBest) }, videoBest_ ? 1 : 0, width); i >= 0) set("tt_video_best", i);
    Label(p, Lang::Raw(Str::VideoBestHelp), 15, kMuted, width);
    ImGui::Dummy(ImVec2(1, 8 * s));
    if (Switch(p, Lang::Raw(Str::VideoSound), videoSound_, width)) set("tt_video_sound", videoSound_ ? 0 : 1);
    ImGui::Dummy(ImVec2(1, 10 * s));
    const ImVec2 half((width - gap) / 2, 50 * s);
    if (BigButton(p, Lang::Raw(Str::VideoGo), half, true, inFreeplay_ && export_ == Export::None && !filming_)) todo.push_back([this, path = saved.path] { ExportTake(path); });
    ImGui::SameLine(0, gap);
    if (BigButton(p, Lang::Raw(Str::VideoOpen), half, false)) todo.push_back([] { OpenVideos(); });
    const std::u8string where = (VideoFolder().parent_path().filename() / VideoFolder().filename()).u8string(); // the whole path holds the name of the Windows session
    const std::string folder(where.begin(), where.end());
    p.text(ImGui::GetCursorScreenPos(), folder, p.fit(folder, 15, width), kMuted);
    ImGui::Dummy(ImVec2(1, 28 * s));
    if (!inFreeplay_) Label(p, Lang::Raw(Str::RecNeed), 17, kWait, width);
    else if (!videoNote_.empty()) Label(p, videoNote_.c_str(), 18, videoNoteBad_ ? kWait : kGo, width);
}

// While a video is made. It is drawn after the picture is taken: it is not in the video.
void TitanTrainer::DrawExport(const HudState& h, Actions& todo) {
    for (Nav n : TakeNav()) if (n == Nav::Back) todo.push_back([this, n] { PlayerKey(n); });
    std::string key = KeyOf(Action::Back, usingPad_);
    if (key.empty()) key = "Escape";
    const float done = std::clamp(static_cast<float>((h.play.at - h.play.from) / std::max(1, h.play.to - 1 - h.play.from)), 0.0f, 1.0f);
    const Painter p{ ImGui::GetBackgroundDrawList(), uiScale_ };
    const float s = p.s, w = 420 * s;
    const std::string title = Tr(Str::VideoNow, std::to_string(static_cast<int>(done * 100))), text = Tr(Str::VideoCancel, KeyToken(key));
    const ImVec2 scr = ImGui::GetIO().DisplaySize, a((scr.x - w) / 2, scr.y - 130 * s), m = Rich(p, ImVec2(0, 0), text, 16, 0, playStation_, 0, false);
    p.card(a, ImVec2(a.x + w, a.y + 92 * s), 12);
    p.text(ImVec2(a.x + 20 * s, a.y + 14 * s), title, 18, kText);
    Rich(p, ImVec2(a.x + w - 20 * s - m.x, a.y + 25 * s - m.y / 2), text, 16, kMuted, playStation_);
    p.box(ImVec2(a.x + 20 * s, a.y + 58 * s), ImVec2(a.x + w - 20 * s, a.y + 66 * s), kLine, 4);
    if (done > 0) p.box(ImVec2(a.x + 20 * s, a.y + 58 * s), ImVec2(a.x + 20 * s + std::max(8 * s, (w - 40 * s) * done), a.y + 66 * s), kAccent, 4);
}

// What the player says about a clip before it leaves.
void TitanTrainer::DrawShare(Actions& todo, float width) {
    if (takeSelected_ < 0 || takeSelected_ >= static_cast<int>(takes_.size())) { takeSelected_ = 0; OpenPage(Page::Takes); return; }
    const Saved& saved = takes_[takeSelected_];
    if (SharedOf(saved.path)) { OpenPage(Page::Shared); return; } // it has just left
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, gap = 12 * s;
    shareSeen_ = Now();
    if (form_.take != saved.path) {
        form_ = {};
        form_.take = saved.path;
        form_.agreed = book_.terms == Share::kTerms;
        // Unless it is a name the plugin gave
        std::string name = saved.info.name;
        name.erase(name.find_last_not_of("0123456789") + 1);
        bool given = false;
        for (int l = 0; l < Lang::kCount; ++l) for (Str t : { Str::RecName, Str::RecClipName }) { const std::string k = Lang::Raw(t, l); given |= name == k.substr(0, k.find("{0}")); }
        std::snprintf(form_.name, sizeof(form_.name), "%s", given ? "" : saved.info.name.c_str());
        std::snprintf(form_.nick, sizeof(form_.nick), "%s", book_.nick.c_str());
    }
    DrawSteps(width, 2);
    Label(p, Lang::Raw(Str::RecWho), 18, kText, width);
    ImGui::Dummy(ImVec2(1, 6 * s));
    const float pic = 300 * s, text = width - pic - 2 * gap;
    const ImVec2 a(ImGui::GetCursorScreenPos().x + width - pic, ImGui::GetCursorScreenPos().y + 4 * s);
    DrawFilm(a, ImVec2(a.x + pic, a.y + pic * 9 / 16), saved, 12);
    filmWanted_ = saved.film || filmFailed_.count(saved.path) ? std::filesystem::path() : saved.path;
    filmAsked_ = Now();
    focus.chooseNext = true;
    DrawField("##sharename", Lang::Raw(Str::ShareName), form_.name, sizeof(form_.name), kNameLetters, text);
    ImGui::Dummy(ImVec2(1, 4 * s));
    DrawField("##sharewhen", Lang::Raw(Str::ShareWhen), form_.note, sizeof(form_.note), Share::kNoteLetters, text);
    ImGui::Dummy(ImVec2(1, 6 * s));
    Label(p, Lang::Raw(Str::ShareHard), 17, kMuted, 0);
    if (const int hard = Segments(p, "hard", { Tr(Str::ShareHard1), Tr(Str::ShareHard2), Tr(Str::ShareHard3), Tr(Str::ShareHard4), Tr(Str::ShareHard5) }, form_.difficulty - 1, width); hard >= 0) form_.difficulty = hard + 1;
    ImGui::Dummy(ImVec2(1, 6 * s));
    // One nickname for all the clips of a player: once given, it is changed or erased at one place.
    if (!book_.nick.empty() && std::any_of(book_.clips.begin(), book_.clips.end(), [](const Share::Clip& c) { return c.sent() && c.state != Share::State::Gone; })) {
        Label(p, Tr(book_.nick == book_.shown ? Str::ShareNickNow : Str::ShareNickWait, book_.nick).c_str(), 17, kText, width);
        Label(p, Lang::Raw(Str::ShareNickThere), 15, kMuted, width);
    } else {
        DrawField("##sharenick", Lang::Raw(Str::ShareNick), form_.nick, sizeof(form_.nick), Share::kNickLetters, text);
        Label(p, Lang::Raw(Str::ShareNickHelp), 15, kMuted, width);
    }
    ImGui::Dummy(ImVec2(1, 6 * s));
    if (book_.terms != Share::kTerms) { // once
        Label(p, Lang::Raw(Str::ShareTerms1), 16, kText, width);
        Label(p, Lang::Raw(Str::ShareTerms2), 16, kText, width);
        if (Switch(p, Lang::Raw(Str::ShareAgree), form_.agreed, width)) form_.agreed = !form_.agreed;
        ImGui::Dummy(ImVec2(1, 4 * s));
    }
    const DoorState door = doorState_;
    if (door == DoorState::Closed || door == DoorState::NoAnswer) Label(p, Lang::Raw(door == DoorState::Closed ? Str::ShareClosed : Str::ShareNoNet), 17, kWait, width);
    const int today = Share::SentToday(book_, std::time(nullptr));
    const bool full = today >= Share::kPerDay;
    if (full && door == DoorState::Open) Label(p, Tr(Str::ShareFullAsk, std::to_string(Share::kPerDay)).c_str(), 17, kWait, width);
    const ImVec2 half((width - gap) / 2, 50 * s);
    const std::string name = Text::Clean(form_.name, kNameLetters);
    if (BigButton(p, Lang::Raw(full ? Str::ShareSendLater : Str::ShareSend), half, true, door == DoorState::Open && form_.agreed && form_.difficulty > 0 && !name.empty())) {
        todo.push_back([this, f = form_, name] { ShareTake(f.take, name, f.note, f.nick, f.difficulty); });
        OpenPage(Page::Shared);
    }
    ImGui::SameLine(0, gap);
    if (BigButton(p, Lang::Raw(Str::SharePrivacy), half, false)) todo.push_back([] { OpenPrivacy(); });
    if (!full) Label(p, Tr(Str::ShareToday, std::to_string(today), std::to_string(Share::kPerDay)).c_str(), 15, kMuted, width);
}

// The clips the player shared, and what became of them.
void TitanTrainer::DrawShared(Actions& todo, float width) {
    using Share::State;
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, button = 230 * s;
    static std::string sure; // which button was pressed once: it cannot be undone
    static double sureUntil = 0.0;
    auto confirmed = [](const std::string& what) {
        const bool yes = sure == what && Now() < sureUntil;
        sure = yes ? "" : what;
        sureUntil = Now() + 3.0;
        return yes;
    };
    auto asking = [](const std::string& what) { return sure == what && Now() < sureUntil; };
    shareSeen_ = shareListSeen_ = Now();
    Label(p, Lang::Raw(Str::RecWho), 17, kText, width);
    if (Now() < shareNoteUntil_) Label(p, shareNote_.c_str(), 16, shareNoteBad_ ? kWait : kGo, width); // same height: nothing moves under the mouse
    else Label(p, Tr(Str::ShareToday, std::to_string(Share::SentToday(book_, std::time(nullptr))), std::to_string(Share::kPerDay)).c_str(), 16, kMuted, width);
    ImGui::Dummy(ImVec2(1, 4 * s));
    if (const int made = static_cast<int>(book_.lessons.size())) { // thanks
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const float w = Badge(p, ImVec2(a.x, a.y + 16 * s), made);
        const std::string text = Tr(made > 1 ? Str::BadgeWhy : Str::BadgeWhyOne, std::to_string(made));
        p.text(ImVec2(a.x + w + 12 * s, a.y + 6 * s), text, p.fit(text, 17, width - w - 12 * s), kText);
        ImGui::Dummy(ImVec2(1, 36 * s));
    }
    if (book_.clips.empty()) Label(p, Lang::Raw(Str::ShareEmpty), 18, kMuted, width);
    focus.chooseNext = !nickOpen_;
    int film = -1; // the next preview to make: those on screen first
    bool filmSeen = false;
    for (const Share::Clip& c : book_.clips) {
        std::vector<int> made; // the lessons of this clip that this version has
        for (const std::string& id : c.lessons)
            for (int i = 0; i < static_cast<int>(library_.size()); ++i) if (library_[i].id == id) made.push_back(i);
        const float row = std::max(104.0f, 16.0f + 46 * made.size()) * s, pic = 92 * s, left = pic * 16 / 9 + 20 * s;
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + width, a.y + row);
        const bool seen = ImGui::IsRectVisible(a, b);
        const float cy = (a.y + b.y) / 2;
        const bool leaving = call_ == Call::Send && callClip_ == c.id, deleting = !shareDelete_.empty(); // one at a time
        p.box(a, b, kSurface, 12);
        const Stage st = StageOf(c, leaving);
        const float right = b.x - 16 * s - button - 14 * s, chip = p.chip(right, cy, Tr(st.text), st.back, st.ink, true), room = right - chip - 16 * s - left - a.x;
        const ImVec2 f(a.x + 6 * s, a.y + 6 * s), g(f.x + pic * 16 / 9, f.y + pic);
        const auto take = std::find_if(takes_.begin(), takes_.end(), [&](const Saved& t) { return Text::Utf8(t.path.filename()) == c.take; });
        if (take == takes_.end()) {
            p.box(f, g, kBgMenu, 8);
            p.textMid(ImVec2((f.x + g.x) / 2, (f.y + g.y) / 2), Lang::Raw(Str::ShareNoFilm), 14, kMuted, g.x - f.x - 10 * s);
        } else {
            if (seen) DrawFilm(f, g, *take, 8, 1.4f);
            if (!take->film && !filmFailed_.count(take->path) && (film < 0 || (seen && !filmSeen))) { film = static_cast<int>(take - takes_.begin()); filmSeen = seen; }
        }
        p.text(ImVec2(a.x + left, a.y + 9 * s), c.name, p.fit(c.name, 20, room), kText);
        std::string facts;
        auto add = [&facts](const std::string& t) { facts += (facts.empty() ? "" : "   |   ") + t; };
        if (c.sent() || c.maybe) add(Tr(Str::ShareNumber, c.id));
        if (!c.day.empty()) add(DateText(c.day));
        add(Clock(c.seconds));
        add(std::to_string(c.difficulty) + "/5");
        p.text(ImVec2(a.x + left, a.y + 37 * s), facts, p.fit(facts, 15, room), kMuted);
        const std::string& why = c.problem;
        const std::string line = c.state == State::Failed ? Tr(why == "duplicate" ? Str::ShareTwice : Str::ShareBad)
                               : c.state == State::Dropped ? Tr(Str::ShareDropping)
                               : c.state != State::Queued ? (c.kept() ? Tr(Str::ShareKept) : c.note)
                               : c.tries == 0 ? c.note : Tr(c.full() ? Str::ShareFull : why == "old_terms" ? Str::ShareUpdate : Str::ShareLater);
        if (c.state == State::Used) {
            const std::string where = c.lessons.empty() ? "" : made.empty() ? Tr(Str::ShareInNew) : made.size() > 1 ? Tr(Str::ShareInLessons, std::to_string(made.size())) : Tr(Str::ShareInLesson, LessonName(library_[made[0]]));
            if (!where.empty()) p.text(ImVec2(a.x + left, a.y + 78 * s), where, p.fit(where, 15, room), kGo);
            for (size_t i = 0; i < made.size(); ++i) {
                ImGui::SetCursorScreenPos(ImVec2(b.x - 16 * s - button, cy + (46 * (i - (made.size() - 1) / 2.0f) - 20) * s));
                const std::string label = made.size() > 1 ? LessonName(library_[made[i]]) : Tr(Str::ShareLesson);
                if (BigButton(p, label.c_str(), ImVec2(button, 40 * s), true, true, ("go" + c.id + std::to_string(i)).c_str())) {
                    menuSelected_ = made[i];
                    OpenPage(Page::Lesson);
                    lessonShared_ = true;
                }
            }
        }
        if (!line.empty()) p.text(ImVec2(a.x + left, a.y + 57 * s), line, p.fit(line, 15, room), c.state == State::Failed || (c.state == State::Queued && c.tries) ? kWait : kMuted);
        if (!c.kept() && c.state != State::Dropped) {
            const std::string& key = c.id;
            const bool local = c.state == State::Failed || c.state == State::Gone;
            ImGui::SetCursorScreenPos(ImVec2(b.x - 16 * s - button, cy - 20 * s));
            const bool again = asking(key);
            if (BigButton(p, Lang::Raw(again ? Str::RecSure : c.state == State::Queued ? Str::ShareCancel : local ? Str::ShareForget : Str::RecDelete), ImVec2(button, 40 * s), again, !leaving && !deleting, ("del" + key).c_str())
                && (local || c.state == State::Queued || confirmed(key))) todo.push_back([this, id = c.id] { Unshare(id); });
        }
        ImGui::SetCursorScreenPos(ImVec2(a.x, b.y + 8 * s));
        ImGui::Dummy(ImVec2(1, 1));
    }
    filmWanted_ = film < 0 ? std::filesystem::path() : takes_[film].path;
    filmAsked_ = Now();
    ImGui::Dummy(ImVec2(1, 6 * s));
    const ImVec2 half((width - 12 * s) / 2, 44 * s);
    const bool there = std::any_of(book_.clips.begin(), book_.clips.end(), [](const Share::Clip& c) { return c.sent() && c.state != State::Gone; }), named = !book_.nick.empty(), busy = shareNickOff_ || !nickAsk_.empty();
    if (there || named) {
        if (named) Label(p, Tr(book_.nick == book_.shown ? Str::ShareNickNow : Str::ShareNickWait, book_.nick).c_str(), 17, book_.nick == book_.shown ? kText : kWait, width);
        else Label(p, Lang::Raw(Str::ShareNickNone), 17, kText, width);
        if (named && !book_.shown.empty() && book_.shown != book_.nick) Label(p, Tr(Str::ShareNickStill, book_.shown).c_str(), 16, kText, width);
        if (!book_.nickNo.empty() && !nickOpen_) Label(p, Tr(book_.nickWhy == "taken" ? Str::ShareNickTaken : book_.nickWhy == "limit" ? Str::ShareNickLate : Str::ShareNickBad, book_.nickNo).c_str(), 16, kWait, width);
        Label(p, Lang::Raw(named ? Str::ShareNickWhy : Str::ShareNickHow), 15, kMuted, width);
        if (there && book_.nickLeft >= 0) Label(p, (book_.nickLeft ? Tr(Str::ShareNickLeft, std::to_string(book_.nickLeft)) : Tr(Str::ShareNickLimit)).c_str(), 15, book_.nickLeft ? kMuted : kWait, width);
    }
    if (!there) nickOpen_ = false; // nothing to ask the server with: the nickname goes with the next clip
    if (nickOpen_) {
        ImGui::Dummy(ImVec2(1, 4 * s));
        focus.chooseNext = true;
        if (DrawField("##newnick", Lang::Raw(Str::ShareNickNew), nickText_, sizeof(nickText_), Share::kNickLetters, half.x)) nickNote_.clear();
        if (!nickNote_.empty()) Label(p, nickNote_.c_str(), 16, kWait, width);
        const std::string name = Text::Clean(nickText_, Share::kNickLetters);
        ImGui::Dummy(ImVec2(1, 4 * s));
        if (BigButton(p, Lang::Raw(Str::ShareNickGo), half, true, !busy && book_.nickLeft != 0 && !name.empty() && name != book_.nick, "nickgo")) { nickAsk_ = name; nickNote_.clear(); }
        ImGui::SameLine(0, 12 * s);
        if (BigButton(p, Lang::Raw(Str::BindCancel), half, false, !busy, "nickno")) { nickOpen_ = false; focus.id = 0; }
    } else if (there) {
        if (BigButton(p, Lang::Raw(named ? Str::ShareNickEdit : Str::ShareNickAdd), half, false, !busy && book_.nickLeft != 0, "nickset")) {
            nickOpen_ = true;
            nickNote_.clear();
            std::snprintf(nickText_, sizeof(nickText_), "%s", book_.nick.c_str());
            focus.id = 0; // on the text box
        }
        if (named) ImGui::SameLine(0, 12 * s);
    }
    if (named && !nickOpen_ && BigButton(p, Lang::Raw(asking("nick") ? Str::ShareNickSure : Str::ShareNickOff), half, asking("nick"), !busy, "nick") && confirmed("nick")) shareNickOff_ = true;
    if (there || named) ImGui::Dummy(ImVec2(1, 6 * s));
    if (BigButton(p, Lang::Raw(Str::SharePrivacy), half, false)) todo.push_back([] { OpenPrivacy(); });
}

void TitanTrainer::DrawTake(Actions& todo, float width) {
    if (takeSelected_ < 0 || takeSelected_ >= static_cast<int>(takes_.size())) { takeSelected_ = 0; OpenPage(Page::Takes); return; }
    const Saved& saved = takes_[takeSelected_];
    const Painter p{ ImGui::GetWindowDrawList(), menuScale_ };
    const float s = p.s, gap = 12 * s;
    const std::filesystem::path path = saved.path;
    static double sureUntil = 0.0; // a second press is needed: it cannot be undone
    if (takeNamed_ != path) { takeNamed_ = path; std::snprintf(takeName_, sizeof(takeName_), "%s", saved.info.name.c_str()); sureUntil = 0.0; }
    const bool ready = saved.info.to - saved.info.from <= Rec::kShareTicks;

    DrawSteps(width, ready ? 2 : 1);
    const ImVec2 half((width - gap) / 2, 50 * s);
    auto play = [&](Str label, bool primary) { if (BigButton(p, Lang::Raw(label), half, primary)) todo.push_back([this, path] { PlayTake(path); }); };
    if (!inFreeplay_) {
        Label(p, Lang::Raw(Str::RecNeed), 17, kWait, width);
        focus.chooseNext = true;
        if (BigButton(p, Lang::Raw(Str::OpenFreeplay), ImVec2(width, 50 * s), true)) todo.push_back([this] { OpenFreeplay(); });
    } else if (ready) {
        const bool shared = SharedOf(path) != nullptr;
        focus.chooseNext = true;
        if (BigButton(p, Lang::Raw(shared ? Str::ShareSee : Str::ShareBtn), half, !shared)) OpenPage(shared ? Page::Shared : Page::Share);
        ImGui::SameLine(0, gap);
        play(Str::RecWatch, false);
    } else {
        focus.chooseNext = true;
        play(Str::RecPlay, true);
        ImGui::SameLine(0, gap);
        BigButton(p, Lang::Raw(Str::ShareBtn), half, false, false);
    }
    ImGui::Dummy(ImVec2(1, 2 * s));
    Label(p, Lang::Raw(Str::RecWho), 18, kText, width);
    ImGui::Dummy(ImVec2(1, 2 * s));
    if (inFreeplay_ && clipPath_ == path && !clipSource_.empty() && BigButton(p, Lang::Raw(Str::RecMore), ImVec2(width, 44 * s), false))
        todo.push_back([this, from = clipSource_, at = clipSourceAt_] { PlayTake(from, at); });
    ImGui::Dummy(ImVec2(1, 10 * s));
    if (DrawField("##name", Lang::Raw(Str::RecNameLabel), takeName_, sizeof(takeName_), kNameLetters, width) && takeName_[0]) todo.push_back([this, path, to = std::string(takeName_)] { RenameTake(path, to); });
    ImGui::Dummy(ImVec2(1, 8 * s));
    if (ready) { // its moving picture, beside what follows
        const ImVec2 a(ImGui::GetCursorScreenPos().x + half.x + gap, ImGui::GetCursorScreenPos().y + 4 * s);
        DrawFilm(a, ImVec2(a.x + half.x, a.y + half.x * 9 / 16), saved, 12);
        filmWanted_ = saved.film || filmFailed_.count(saved.path) ? std::filesystem::path() : saved.path;
        filmAsked_ = Now();
    }
    const auto& t = saved.info;
    const std::string facts = t.created + "   |   " + Clock(t.seconds()) + "   |   " + std::to_string((saved.bytes + 1023) / 1024) + " KB";
    Label(p, facts.c_str(), 16, kMuted, 0);
    ImGui::Dummy(ImVec2(1, 14 * s));
    if (BigButton(p, Lang::Raw(Str::VideoBtn), ImVec2(half.x, 44 * s), false, inFreeplay_)) { videoNote_.clear(); OpenPage(Page::Video); }
    ImGui::Dummy(ImVec2(1, 2 * s));
    const bool sure = Now() < sureUntil;
    if (BigButton(p, Lang::Raw(sure ? Str::RecSure : Str::RecDelete), ImVec2(half.x, 44 * s), sure, true, "delete")) {
        if (!sure) sureUntil = Now() + 3.0;
        else { sureUntil = 0.0; todo.push_back([this, path] { DeleteTake(path); }); OpenPage(Page::Takes); }
    }
}

// ---------------------------------------------------------------------------
// The keyboard on the screen, for a controller. Its buttons are those the menu already uses: the main button of the
// page erases, its reset button is the space bar, the triggers are the capitals and the end, the tabs move the cursor.
// ---------------------------------------------------------------------------

namespace {

constexpr int kOskCols = 10, kOskRows = 5; // and a line of words under them
constexpr int kOskPages = 3; // the letters, the symbols, the letters of other languages
enum OskWord { OskShiftKey, OskPageKey, OskSpaceKey, OskEraseKey, OskDoneKey };

std::vector<std::string> Letters(const std::string& t) {
    std::vector<std::string> out;
    for (size_t i = 0, n; i < t.size(); i += n) {
        n = 1;
        while (i + n < t.size() && (static_cast<unsigned char>(t[i + n]) & 0xC0) == 0x80) ++n;
        out.push_back(t.substr(i, n));
    }
    return out;
}

// The letters where the player's own keyboard has them, then the accents of the language.
const std::string& OskLetter(int page, int row, int col) {
    static const std::vector<std::string> others[] = {
        Letters("1234567890" "!?.,:;'\"-_" "()[]{}<>/\\" "@#&%+=*~^|" "$\xC2\xA3\xC2\xA5\xC2\xA2\xC2\xA7\xC2\xB0`\xC2\xBF\xC2\xA1\xC3\x97"),
        Letters("\xC3\xA1\xC3\xA0\xC3\xA2\xC3\xA4\xC3\xA3\xC3\xA5\xC3\xA6\xC3\xA7\xC3\xA9\xC3\xA8" "\xC3\xAA\xC3\xAB\xC3\xAD\xC3\xAC\xC3\xAE\xC3\xAF\xC3\xB1\xC3\xB3\xC3\xB2\xC3\xB4"
                "\xC3\xB6\xC3\xB5\xC3\xB8\xC3\xBA\xC3\xB9\xC3\xBB\xC3\xBC\xC3\xBD\xC3\xBF\xC3\x9F" "\xC3\xB0\xC3\xBE\xC2\xAB\xC2\xBB\xC2\xBF\xC2\xA1\xC2\xBA\xC2\xAA\xC2\xB9\xC2\xB2"
                "\xC2\xB3\xC2\xBC\xC2\xBD\xC2\xBE\xC2\xB1\xC3\xB7\xC3\x97\xC2\xB5\xC2\xA9\xC2\xAE"),
    };
    if (page) return others[page - 1][row * kOskCols + col];
    static const std::vector<std::string> digits = Letters("1234567890"), qwerty = Letters("qwertyuiopasdfghjkl'zxcvbnm,.-"), azerty = Letters("azertyuiopqsdfghjklmwxcvbn',.-"), qwertz = Letters("qwertzuiopasdfghjkl'yxcvbnm,.-");
    static const std::vector<std::string> marks[Lang::kCount] = {
        Letters("!?&+#():/_"),
        Letters("\xC3\xA9\xC3\xA8\xC3\xAA\xC3\xA0\xC3\xA7\xC3\xB9\xC3\xB4\xC3\xAE!?"),
        Letters("\xC3\xA1\xC3\xA9\xC3\xAD\xC3\xB3\xC3\xBA\xC3\xBC\xC3\xB1\xC3\xA7!?"),
        Letters("\xC3\xA4\xC3\xB6\xC3\xBC\xC3\x9F\xC3\xA9&+:!?"),
        Letters("\xC3\xA0\xC3\xA8\xC3\xA9\xC3\xAC\xC3\xB2\xC3\xB9&+!?"),
        Letters("\xC3\xA3\xC3\xA1\xC3\xA2\xC3\xA0\xC3\xA7\xC3\xA9\xC3\xAA\xC3\xAD\xC3\xB3\xC3\xB5"),
    };
    const int language = Lang::current;
    if (row == 0) return digits[col];
    if (row == kOskRows - 1) return marks[language][col];
    const std::string code = Lang::kCodes[language];
    return (code == "fr" ? azerty : code == "de" ? qwertz : qwerty)[(row - 1) * kOskCols + col];
}

std::string Capital(std::string t) {
    if (t.size() == 1) t[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(t[0])));
    else if (t.size() == 2 && t[0] == '\xC3' && static_cast<unsigned char>(t[1]) >= 0xA0 && t[1] != '\xB7' && t[1] != '\xBF') t[1] = static_cast<char>(t[1] - 0x20);
    return t;
}

int OskWordAt(int col) { return col / 2; }

} // namespace

void TitanTrainer::OpenOsk(const std::string& title, const std::string& text, int most, std::function<void(Actions&, const std::string&)> done) {
    osk_.title = title;
    osk_.text = text;
    osk_.at = text.size();
    osk_.row = 1;
    osk_.col = osk_.page = 0;
    osk_.most = most;
    osk_.shift = text.empty();
    osk_.done = std::move(done);
    osk_.open = true;
}

void TitanTrainer::OskInsert(const std::string& letter) {
    if (static_cast<int>(Letters(osk_.text).size()) >= osk_.most) return;
    osk_.text.insert(osk_.at, letter);
    osk_.at += letter.size();
    osk_.shift = false;
}

void TitanTrainer::OskMove(int by) {
    if (by < 0 && osk_.at) do --osk_.at; while (osk_.at && (static_cast<unsigned char>(osk_.text[osk_.at]) & 0xC0) == 0x80);
    if (by > 0 && osk_.at < osk_.text.size()) do ++osk_.at; while (osk_.at < osk_.text.size() && (static_cast<unsigned char>(osk_.text[osk_.at]) & 0xC0) == 0x80);
}

void TitanTrainer::OskErase() {
    const size_t end = osk_.at;
    OskMove(-1);
    osk_.text.erase(osk_.at, end - osk_.at);
}

void TitanTrainer::OskPress(int row, int col, Actions& todo) {
    if (row < kOskRows) { const std::string& t = OskLetter(osk_.page, row, col); OskInsert(osk_.shift ? Capital(t) : t); return; }
    switch (OskWordAt(col)) {
    case OskShiftKey: osk_.shift = !osk_.shift; break;
    case OskPageKey: osk_.page = (osk_.page + 1) % kOskPages; break;
    case OskSpaceKey: OskInsert(" "); break;
    case OskEraseKey: OskErase(); break;
    default:
        osk_.open = false;
        osk_.done(todo, Text::Clean(osk_.text, osk_.most));
    }
}

void TitanTrainer::OskKey(Nav n, Actions& todo) {
    int &row = osk_.row, &col = osk_.col;
    switch (n) {
    case Nav::Up: row = (row + kOskRows) % (kOskRows + 1); break;
    case Nav::Down: row = (row + 1) % (kOskRows + 1); break;
    case Nav::Left: case Nav::Right: {
        const int by = n == Nav::Left ? kOskCols - 1 : 1, word = OskWordAt(col);
        do col = (col + by) % kOskCols; while (row == kOskRows && OskWordAt(col) == word); // over the whole word
        break;
    }
    case Nav::Accept: OskPress(row, col, todo); break;
    case Nav::Back: osk_.open = false; break;
    case Nav::PrevTab: OskMove(-1); break;
    case Nav::NextTab: OskMove(1); break;
    case Nav::Hide: OskErase(); break;
    case Nav::Usual: OskInsert(" "); break;
    case Nav::Smaller: osk_.shift = !osk_.shift; break;
    case Nav::MenuNews: osk_.page = (osk_.page + 1) % kOskPages; break;
    case Nav::Bigger: OskPress(kOskRows, kOskCols - 1, todo); break;
    default: break;
    }
}

void TitanTrainer::DrawOsk(Actions& todo, ImVec2 menu, ImVec2 size) {
    // A real keyboard works too.
    ImGuiIO& io = ImGui::GetIO();
    for (ImWchar c : io.InputQueueCharacters) {
        if (c < 32 || c == 127 || c > 0xFF) continue;
        OskInsert(c < 128 ? std::string(1, static_cast<char>(c)) : std::string{ static_cast<char>(0xC0 | (c >> 6)), static_cast<char>(0x80 | (c & 0x3F)) });
    }
    if (ImGui::IsKeyPressed(VK_BACK)) OskErase();
    if (ImGui::IsKeyPressed(VK_LEFT)) OskMove(-1);
    if (ImGui::IsKeyPressed(VK_RIGHT)) OskMove(1);
    if (ImGui::IsKeyPressed(VK_RETURN, false)) OskPress(kOskRows, kOskCols - 1, todo);

    const float s = menuScale_, key = 66 * s, tall = 48 * s, gap = 6 * s, w = kOskCols * key + (kOskCols - 1) * gap + 48 * s, h = 90 * s + (kOskRows + 1) * (tall + gap) + 48 * s;
    ImGui::SetNextWindowPos(menu, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, Rgba(0, 0, 0, 150));
    if (ImGui::Begin("TitanTrainer##osk", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        const Painter p{ ImGui::GetWindowDrawList(), s };
        const ImVec2 a(menu.x + (size.x - w) / 2, menu.y + (size.y - h) / 2), b(a.x + w, a.y + h);
        p.box(a, b, kSurface | 0xFF000000u, 16);
        p.dl->AddRect(a, b, kDim, 16 * s, ImDrawCornerFlags_All, 1.5f * s);
        const float x0 = a.x + 24 * s;
        p.text(ImVec2(x0, a.y + 12 * s), osk_.title, 15, kMuted);
        const std::string left = std::to_string(Letters(osk_.text).size()) + " / " + std::to_string(osk_.most);
        p.text(ImVec2(b.x - 24 * s - p.measure(left, 15).x, a.y + 12 * s), left, 15, kMuted);
        // The end of a long text: where the cursor is stays visible.
        const ImVec2 t0(x0, a.y + 34 * s), t1(b.x - 24 * s, t0.y + 44 * s);
        p.box(t0, t1, kBgMenu, 10);
        const float cursor = p.measure(osk_.text.substr(0, osk_.at), 20).x, room = t1.x - t0.x - 28 * s, tx = t0.x + 14 * s - std::max(0.0f, cursor - room), ty = t0.y + 22 * s - p.measure("A", 20).y / 2;
        p.dl->PushClipRect(t0, t1, true);
        p.text(ImVec2(tx, ty), osk_.text, 20, kText);
        if (std::fmod(Now(), 1.0) < 0.6) p.box(ImVec2(tx + cursor, t0.y + 10 * s), ImVec2(tx + cursor + 2 * s, t1.y - 10 * s), kAccent, 0);
        p.dl->PopClipRect();
        const float y0 = t1.y + 12 * s;
        for (int row = 0; row <= kOskRows; ++row) {
            for (int col = 0; col < kOskCols; ++col) {
                int last = col;
                if (row == kOskRows) while (last + 1 < kOskCols && OskWordAt(last + 1) == OskWordAt(col)) ++last;
                const ImVec2 k0(x0 + col * (key + gap), y0 + row * (tall + gap)), k1(x0 + last * (key + gap) + key, k0.y + tall);
                ImGui::SetCursorScreenPos(k0);
                ImGui::PushID(row * kOskCols + col);
                const bool hit = ImGui::InvisibleButton("key", ImVec2(k1.x - k0.x, tall));
                ImGui::PopID();
                const bool on = osk_.row == row && osk_.col >= col && osk_.col <= last;
                if (hit) { osk_.row = row; osk_.col = col; }
                p.box(k0, k1, on ? kAccent : ImGui::IsItemHovered() ? kLine : kSurfaceHi, 8);
                const ImVec2 c((k0.x + k1.x) / 2, (k0.y + k1.y) / 2);
                const ImU32 fg = on ? kInk : kText;
                if (row < kOskRows) p.textMid(c, osk_.shift ? Capital(OskLetter(osk_.page, row, col)) : OskLetter(osk_.page, row, col), 20, fg);
                else {
                    const struct { Action quick; Str name; } words[] = { { Action::Smaller, Str::OskShift }, { Action::MenuNews, Str::OskShift }, { Action::Usual, Str::OskSpace }, { Action::Hide, Str::OskErase }, { Action::Bigger, Str::OskDone } };
                    const auto& word = words[OskWordAt(col)];
                    if (OskWordAt(col) == OskShiftKey && osk_.shift && !on) p.dl->AddRect(k0, k1, kAccent, 8 * s, ImDrawCornerFlags_All, 2 * s);
                    float x = k0.x + 10 * s;
                    if (const std::string cap = usingPad_ ? KeyOf(word.quick, true) : ""; !cap.empty()) x += KeyCap(p, x, c.y, cap, playStation_) + 6 * s;
                    static const char* const pages[kOskPages] = { "!?#", "\xC3\xA0\xC3\xB1\xC3\xB8", "abc" }; // what the next one holds
                    p.textMid(ImVec2((x + k1.x - 8 * s) / 2, c.y), OskWordAt(col) == OskPageKey ? pages[osk_.page] : Tr(word.name), 16, fg, k1.x - 8 * s - x);
                }
                if (hit) OskPress(row, col, todo);
                col = last;
            }
        }
        const float cy = b.y - 24 * s;
        float x = x0;
        auto hint = [&](std::initializer_list<Action> keys, Str label) {
            for (Action k : keys) if (const std::string cap = KeyOf(k, true); !cap.empty()) x += KeyCap(p, x, cy, cap, playStation_) + 4 * s;
            const std::string text = Tr(label);
            p.text(ImVec2(x + 3 * s, cy - p.measure(text, 15).y / 2), text, 15, kMuted);
            x += p.measure(text, 15).x + 24 * s;
        };
        if (usingPad_) {
            hint({ Action::Accept }, Str::OskType);
            hint({ Action::PrevTab, Action::NextTab }, Str::OskMove);
            hint({ Action::Back }, Str::BindCancel);
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

// A red dot that blinks in a corner while recording, and a ring around it while the key is held. Then, in the same
// corner, what became of the recording.
void TitanTrainer::DrawRecording(const HudState& h) {
    const float held = placing_ ? 0.0f : recHold_.load();
    const bool on = h.rec.on || placing_, ring = held > 0.25f;
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    const Painter p{ ImGui::GetBackgroundDrawList(), uiScale_ * look_.at(Element::Record).size };
    const float s = p.s, r = 16 * s;
    const ImVec2 a = Place(Element::Record, ImVec2(2 * r, 2 * r), ImVec2(scr.x - 24 * uiScale_, 24 * uiScale_), 1.0f, 0.0f), c(a.x + r, a.y + r);
    // Said once in the middle of the top, whatever is shown of the rest; then the dot alone.
    if (h.rec.on && !placing_ && Now() - recBegan_ < 3.0) {
        const Painter q{ p.dl, uiScale_ };
        const std::string key = KeyOf(Action::Record, usingPad_), text = key.empty() ? Tr(Str::RecBegan) : Tr(RecordHeld(usingPad_) ? Str::RecBeganHold : Str::RecBeganPress, KeyToken(key));
        const ImVec2 m = Rich(q, ImVec2(), text, 20, 0, playStation_, 0, false);
        const float w = m.x + 68 * q.s, x = (scr.x - w) / 2, y = 52 * q.s;
        q.card(ImVec2(x, y - 26 * q.s), ImVec2(x + w, y + 26 * q.s), 14);
        q.dl->AddCircleFilled(ImVec2(x + 28 * q.s, y), 8 * q.s, kBad, 24);
        Rich(q, ImVec2(x + 48 * q.s, y - m.y / 2), text, 20, kText, playStation_);
    }
    if (on || ring) {
        if (!Shown(Element::Record) && !ring) return;
        if (on && (placing_ || std::fmod(Now(), 1.2) < 0.75)) {
            p.dl->AddCircleFilled(c, 8.5f * s, Rgba(0, 0, 0, 90), 24);
            p.dl->AddCircleFilled(c, 7 * s, kBad, 24);
        }
        if (ring) {
            p.dl->AddCircle(c, 13 * s, Rgba(0, 0, 0, 130), 32, 4 * s);
            p.dl->PathArcTo(c, 13 * s, -1.5708f, -1.5708f + 6.2832f * (held - 0.25f) / 0.75f, 32);
            p.dl->PathStroke(on ? kText : kBad, false, 3.5f * s);
        }
        return;
    }
    if (h.rec.note.empty()) return;
    const ImVec2 m = p.measure(h.rec.note, 16);
    const float w = m.x + 52 * s, x = std::clamp(c.x > scr.x / 2 ? a.x + 2 * r - w : a.x, 0.0f, std::max(0.0f, scr.x - w));
    p.card(ImVec2(x, c.y - 19 * s), ImVec2(x + w, c.y + 19 * s), 12);
    const ImVec2 k(x + 22 * s, c.y);
    p.dl->AddCircleFilled(k, 9 * s, recNoteBad_ ? kWait : kGo, 24);
    if (recNoteBad_) p.textMid(k, "!", 15, kInk);
    else p.check(k, 9 * s, kInk);
    p.text(ImVec2(x + 38 * s, c.y - m.y / 2), h.rec.note, 16, kText);
}

// The window of a recording being played: along the bottom usually, or upright once attached to the left or the right.
namespace {
constexpr float kPlayerW = 1040, kPlayerH = 224, kPlayerLongH = 244, kUprightW = 300, kUprightH = 700; // 1080p pixels
}

float TitanTrainer::PlayerScale() const {
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    const Spot& spot = look_.at(Element::Player);
    const float w = spot.side ? kUprightW : kPlayerW, h = spot.side ? kUprightH : playerLong_ ? kPlayerLongH : kPlayerH;
    return std::min({ uiScale_ * spot.size, scr.x / w, scr.y / h });
}

ImVec2 TitanTrainer::PlayerSize() const {
    const float s = PlayerScale();
    return look_.at(Element::Player).side ? ImVec2(kUprightW * s, kUprightH * s) : ImVec2(kPlayerW * s, (playerLong_ ? kPlayerLongH : kPlayerH) * s);
}

ImVec2 TitanTrainer::PlacePlayer() {
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    const int side = look_.at(Element::Player).side;
    if (!side) return Place(Element::Player, PlayerSize(), ImVec2(scr.x / 2, scr.y - 24 * uiScale_), 0.5f, 1.0f);
    return Place(Element::Player, PlayerSize(), ImVec2(side == 1 ? 0.0f : scr.x, scr.y / 2), side == 1 ? 0.0f : 1.0f, 0.5f);
}

// Its corner goes there. snap: to the edges and the middle of the screen when it is close to them.
void TitanTrainer::PutPlayer(ImVec2 corner, bool snap) {
    const ImVec2 scr = ImGui::GetIO().DisplaySize, size = PlayerSize();
    const float u = uiScale_, close = 24 * u;
    Spot& spot = look_.at(Element::Player);
    const float right = std::max(0.0f, scr.x - size.x), bottom = std::max(0.0f, scr.y - size.y);
    float x = std::clamp(corner.x, 0.0f, right), y = std::clamp(corner.y, 0.0f, bottom);
    if (snap) {
        x = x < close ? 0.0f : x > right - close ? right : std::fabs(x - right / 2) < close ? right / 2 : x;
        const float usual = bottom - 24 * u;
        y = y < close ? 0.0f : y > bottom - 10 * u ? bottom : !spot.side && std::fabs(y - usual) < 14 * u ? usual : std::fabs(y - bottom / 2) < close ? bottom / 2 : y;
    }
    spot.x = spot.side ? 0.0f : (x + size.x / 2 - scr.x / 2) / u;
    spot.y = spot.side ? (y + size.y / 2 - scr.y / 2) / u : (y + size.y - scr.y) / u + 24;
    lookChanged_ = true;
}

// Pushed past the left or the right of the screen, it attaches itself there; pulled away, it lies down again.
void TitanTrainer::DragPlayer(ImVec2 mouse) {
    const ImVec2 scr = ImGui::GetIO().DisplaySize;
    const float u = uiScale_;
    Spot& spot = look_.at(Element::Player);
    ImVec2 size = PlayerSize(), corner(mouse.x - playerDrag_.grab.x, mouse.y - playerDrag_.grab.y);
    if (!spot.side) {
        if (corner.x < -40 * u || corner.x + size.x > scr.x + 40 * u) {
            spot.side = corner.x < 0 ? 1 : 2;
            playerDrag_.flip = mouse.x;
            size = PlayerSize();
            playerDrag_.grab.y = size.y / 2;
            corner.y = mouse.y - playerDrag_.grab.y;
        }
    } else {
        const float away = spot.side == 1 ? mouse.x - playerDrag_.flip : playerDrag_.flip - mouse.x;
        if (away < 0) playerDrag_.flip = mouse.x;
        else if (away > 80 * u) {
            const bool left = spot.side == 1;
            spot.side = 0;
            size = PlayerSize();
            playerDrag_.grab = ImVec2(left ? std::min(mouse.x, size.x / 2) : std::max(size.x - (scr.x - mouse.x), size.x / 2), size.y / 2);
            corner = ImVec2(mouse.x - playerDrag_.grab.x, mouse.y - playerDrag_.grab.y);
        }
    }
    PutPlayer(corner, true);
}

// The same with the keys, the stick and the D-pad: against an edge, one more press attaches it.
void TitanTrainer::NudgePlayer(Nav n) {
    if (n > Nav::Right) return;
    const double now = Now();
    nudges_ = now - nudgedAt_ < 0.25 ? nudges_ + 1 : 0;
    nudgedAt_ = now;
    Spot& spot = look_.at(Element::Player);
    const ImVec2 scr = ImGui::GetIO().DisplaySize, size = PlayerSize(), at = PlacePlayer();
    const float step = std::min(6.0f + 4.0f * nudges_, 48.0f) * uiScale_, dx = n == Nav::Left ? -step : n == Nav::Right ? step : 0.0f, dy = n == Nav::Up ? -step : n == Nav::Down ? step : 0.0f;
    const float middle = at.y + size.y / 2;
    if (dx != 0.0f && spot.side) {
        if ((spot.side == 1) == (dx < 0)) return;
        const bool left = spot.side == 1;
        spot.side = 0;
        PutPlayer(ImVec2(left ? 0.0f : scr.x, middle - PlayerSize().y / 2), false);
    } else if (!nudges_ && ((dx < 0 && at.x <= 1.0f) || (dx > 0 && at.x + size.x >= scr.x - 1.0f))) {
        spot.side = dx < 0 ? 1 : 2;
        PutPlayer(ImVec2(0, middle - PlayerSize().y / 2), false);
    } else PutPlayer(ImVec2(at.x + dx, at.y + dy), false);
}

// Nothing over the game but, for a moment, how to get the player back.
void TitanTrainer::DrawHiddenPlayer(const HudState& h, Actions& todo) {
    for (Nav n : TakeNav()) {
        if (n == Nav::ShowPlayer || n == Nav::Back) playerHidden_ = false;
        else if (n <= Nav::Accept || n == Nav::Usual) todo.push_back([this, n] { PlayerKey(n); });
    }
    // Without its cursor the mouse does not come through ImGui.
    static bool wasDown = true;
    DWORD front = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &front);
    const bool down = front == GetCurrentProcessId() && (GetAsyncKeyState(VK_LBUTTON) & 0x8000);
    if (down && !wasDown) playerHidden_ = false;
    wasDown = down;
    if (Now() - hiddenAt_ > 2.5) return;
    std::string key = KeyOf(Action::ShowPlayer, usingPad_);
    if (key.empty()) key = KeyOf(Action::Back, usingPad_);
    if (key.empty()) key = "Escape";
    const Painter p{ ImGui::GetBackgroundDrawList(), uiScale_ };
    const float s = p.s;
    const std::string text = Tr(Str::RecShowAgain, KeyToken(key));
    const ImVec2 m = Rich(p, ImVec2(0, 0), text, 16, 0, playStation_, 0, false), scr = ImGui::GetIO().DisplaySize, a((scr.x - m.x) / 2 - 16 * s, scr.y - 80 * s);
    p.card(a, ImVec2(a.x + m.x + 32 * s, a.y + 44 * s), 12);
    Rich(p, ImVec2(a.x + 16 * s, a.y + 22 * s - m.y / 2), text, 16, kText, playStation_);
}

// A recording being played in the game. On its bar, what is chosen is bright, and everything that cannot be in the same
// clip is hatched: between the two, the bar always measures the longest clip that can be shared.
void TitanTrainer::DrawPlayer(const HudState& h, Actions& todo) {
    const bool live = !placing_; // else an example, on the display page
    Spot& spot = look_.at(Element::Player);
    const auto& t = h.play;
    playerLong_ = t.count > Rec::kZoomSeconds * Rec::kRate;
    if (live) for (Nav n : TakeNav()) {
        if (n == Nav::ShowPlayer) { playerHidden_ = true; hiddenAt_ = Now(); playerMoving_ = false; }
        else if (n == Nav::MovePlayer) playerMoving_ = !playerMoving_;
        else if (!playerMoving_) todo.push_back([this, n] { PlayerKey(n); });
        else if (n == Nav::Accept || n == Nav::Back) playerMoving_ = false;
        else if (n == Nav::Smaller || n == Nav::Bigger) { spot.size = ChangeSize(spot.size, n == Nav::Bigger ? 1 : -1, false); lookChanged_ = true; }
        else if (n == Nav::Usual) { spot = Spot(); lookChanged_ = true; }
        else NudgePlayer(n);
    }
    const ImVec2 mousePos = ImGui::GetIO().MousePos;
    if (live && playerDrag_.on) {
        if (!ImGui::IsMouseDown(0)) playerDrag_.on = false;
        else if (playerDrag_.sizing) { // it grows from its middle: twice as much as the mouse moves
            const float to = spot.side ? std::fabs(mousePos.x - (spot.side == 1 ? 0.0f : ImGui::GetIO().DisplaySize.x)) / (kUprightW * uiScale_)
                                       : playerDrag_.size + 2 * (mousePos.x - playerDrag_.from.x) / (kPlayerW * uiScale_);
            const float size = std::clamp(std::round(to * 50.0f) / 50.0f, kMinSize, kMaxSize);
            if (size != spot.size) { spot.size = size; lookChanged_ = true; }
        } else if (playerDrag_.from.x != mousePos.x || playerDrag_.from.y != mousePos.y) { playerDrag_.from = ImVec2(-1, -1); DragPlayer(mousePos); }
    }
    const bool upright = spot.side != 0, moving = live && (playerMoving_ || playerDrag_.on);
    const float s = PlayerScale();
    const ImVec2 size = PlayerSize(), o = PlacePlayer(), e(o.x + size.x, o.y + size.y);
    const float x = o.x, y = o.y, w = size.x, hgt = size.y;
    ImGui::SetNextWindowPos(o, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(8, 8));
    if (ImGui::Begin("TitanTrainer##player", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav |
                                                          (live ? 0 : ImGuiWindowFlags_NoInputs))) {
        const Painter p{ ImGui::GetWindowDrawList(), s };
        p.card(o, e);
        if (moving) p.dl->AddRect(ImVec2(x + 2 * s, y + 2 * s), ImVec2(e.x - 2 * s, e.y - 2 * s), kAccent, 13 * s, ImDrawCornerFlags_All, 3 * s);
        const float last = static_cast<float>(std::max(1, t.count - 1));

        // What is played
        const ImVec2 c(x + 38 * s, y + 28 * s);
        if (t.moving) for (float k : { -5.0f, 2.0f }) p.dl->AddRectFilled(ImVec2(c.x + k * s, c.y - 8 * s), ImVec2(c.x + (k + 4) * s, c.y + 8 * s), kAccent);
        else p.dl->AddTriangleFilled(ImVec2(c.x - 6 * s, c.y - 9 * s), ImVec2(c.x - 6 * s, c.y + 9 * s), ImVec2(c.x + 9 * s, c.y), kAccent);
        const std::string time = Clock(t.at / Rec::kRate) + " / " + Clock(static_cast<double>(t.count) / Rec::kRate), speed = SpeedText(t.rate);
        int tries = 1, now = 1;
        if (t.tries) {
            tries = static_cast<int>(t.tries->size());
            now = std::max(1, static_cast<int>(std::upper_bound(t.tries->begin(), t.tries->end(), static_cast<int>(t.at)) - t.tries->begin()));
        }
        const std::string which = tries > 1 ? Tr(Str::RecTry, std::to_string(now) + "/" + std::to_string(tries)) : "";
        const float tw = p.measure(time, 18).x, sw = p.measure(speed, 18).x, rw = p.measure(which, 18).x;
        const ImU32 speedCol = t.rate < 0.99f ? kWait : kMuted;
        if (upright) {
            p.text(ImVec2(x + 60 * s, y + 16 * s), t.name, p.fit(t.name, 20, w - 80 * s), kText);
            p.text(ImVec2(x + 24 * s, y + 48 * s), time, 18, kText);
            p.text(ImVec2(e.x - 24 * s - sw, y + 48 * s), speed, 18, speedCol);
            p.text(ImVec2(x + 24 * s, y + 74 * s), which, 16, kMuted);
        } else {
            const float bx = x + 24 * s, bw = w - 48 * s;
            p.text(ImVec2(bx + 36 * s, y + 16 * s), t.name, p.fit(t.name, 20, bw - tw - sw - rw - 110 * s), kText);
            p.text(ImVec2(bx + bw - tw - sw - rw - 48 * s, y + 18 * s), which, 18, kMuted);
            p.text(ImVec2(bx + bw - tw, y + 18 * s), time, 18, kText);
            p.text(ImVec2(bx + bw - tw - sw - 24 * s, y + 18 * s), speed, 18, speedCol);
        }

        // The bar, along the window whichever way it is: u goes from its start to its end, v across it.
        const float u0 = upright ? y + 116 * s : x + 24 * s, len = upright ? hgt - 116 * s - 104 * s : w - 48 * s, mid = upright ? x + (playerLong_ ? 68 : 44) * s : y + (playerLong_ ? 94 : 74) * s;
        auto pt = [&](float u, float v) { return upright ? ImVec2(v, u) : ImVec2(u, v); };
        auto box = [&](float a, float b, float v0, float v1, ImU32 col, float r) { p.box(pt(a, v0), pt(b, v1), col, r); };
        auto clip = [&](float a, float b, float v0, float v1) { p.dl->PushClipRect(pt(a, v0), pt(b, v1), true); };

        // A long recording has a thin bar for all of it, and the usual one around the chosen part.
        double v0 = 0, v1 = last;
        if (playerLong_) {
            const double span = Rec::kZoomSeconds * Rec::kRate;
            v0 = std::clamp((t.from + t.to) / 2.0 - span / 2, 0.0, last - span);
            if (t.at < v0) v0 = t.at;
            if (t.at > v0 + span) v0 = t.at - span;
            v1 = v0 + span; // always the same scale
        }
        static double grabbed = 0; // the part shown does not move under the mouse
        static bool dragging = false;
        if (dragging) { v1 += grabbed - v0; v0 = grabbed; }
        auto at = [&](double tick) { return u0 + len * static_cast<float>(std::clamp((tick - v0) / std::max(1.0, v1 - v0), 0.0, 1.0)); };
        const double mouse = std::clamp(((upright ? mousePos.y : mousePos.x) - u0) / len, 0.0f, 1.0f), under = v0 + mouse * (v1 - v0);
        bool held = false;
        auto area = [&](const char* id, float a, float b, float c0, float c1) {
            ImGui::SetCursorScreenPos(pt(a, c0));
            const ImVec2 q0 = pt(a, c0), q1 = pt(std::max(b, a + 1), c1);
            ImGui::InvisibleButton(id, ImVec2(q1.x - q0.x, q1.y - q0.y));
        };
        auto grab = [&](const char* id, float a, float b, float c0, float c1) {
            area(id, a, b, c0, c1);
            if (ImGui::IsItemActivated()) grabbed = v0;
            held |= ImGui::IsItemActive();
            return ImGui::IsItemActive();
        };
        // The edges first: they are over the bar.
        bool lit[2] = {};
        for (int k = 0; k < 2; ++k) {
            const int tick = k ? t.to - 1 : t.from;
            if (tick < v0 || tick > v1) continue;
            const float ex = at(tick) + (k ? 6 : -6) * s;
            if (grab(k ? "end" : "start", ex - 9 * s, ex + 9 * s, mid - 18 * s, mid + 18 * s)) todo.push_back([this, k, to = static_cast<int>(under)] { MoveEdge(k == 1, to + k); });
            lit[k] = ImGui::IsItemActive() || ImGui::IsItemHovered();
        }
        if (grab("bar", u0, u0 + len, mid - 14 * s, mid + 14 * s)) todo.push_back([this, under] { SeekTake(under); });
        if (playerLong_) {
            const float ov = mid - (upright ? 40 : 36) * s;
            auto all = [&](double tick) { return u0 + len * static_cast<float>(std::clamp(tick / last, 0.0, 1.0)); };
            area("all", u0, u0 + len, ov - 8 * s, ov + 8 * s);
            if (ImGui::IsItemActive()) todo.push_back([this, to = mouse * last] { SeekTake(to); });
            box(u0, u0 + len, ov - 2 * s, ov + 2 * s, kDim, 2);
            box(all(v0), std::max(all(v1), all(v0) + 4 * s), ov - 5 * s, ov + 5 * s, kSurfaceHi, 3);
            box(all(t.from), std::max(all(t.to), all(t.from) + 2 * s), ov - 2 * s, ov + 2 * s, kAccent, 2);
            p.dl->AddCircleFilled(pt(all(t.at), ov), 5 * s, kText, 16);
        }
        dragging = held;
        const float lo = mid - 9 * s, hi = mid + 9 * s, reach = at(t.from + Rec::kShareTicks), first = at(t.from), end = at(t.to - 1);
        box(u0, u0 + len, lo, hi, Fade(kDim, 0.35f), 5);
        clip(u0, u0 + len, lo, hi);
        for (const auto& [a, b] : { std::pair<float, float>{ u0, first }, { reach, u0 + len } }) {
            if (b - a < 1) continue;
            clip(a, b, lo, hi);
            for (float k = u0 - 18 * s; k < b; k += 9 * s) if (k + 18 * s > a) p.dl->AddLine(pt(k, hi), pt(k + 18 * s, lo), Fade(kDim, 0.9f), 1.5f * s);
            p.dl->PopClipRect();
        }
        p.dl->PopClipRect();
        if (reach > end) box(end, reach, lo, hi, kSurfaceHi, 3); // what the clip can still take
        box(first, std::max(end, first + 2 * s), lo, hi, kAccent, 3);
        if (t.tries) for (int start : *t.tries) if (start > v0 && start < v1) box(at(start) - 1 * s, at(start) + 1 * s, mid - 14 * s, mid + 14 * s, kText, 0);
        // Its two edges, as brackets
        for (int k = 0; k < 2; ++k) {
            const int tick = k ? t.to - 1 : t.from;
            if (tick < v0 || tick > v1) continue;
            const float ex = at(tick), out = (k ? 1 : -1) * 7 * s;
            p.dl->AddRectFilled(pt(std::min(ex, ex + out), mid - 16 * s), pt(std::max(ex, ex + out), mid + 16 * s), lit[k] ? kText : kGo, 3 * s,
                                upright ? (k ? ImDrawCornerFlags_Bot : ImDrawCornerFlags_Top) : (k ? ImDrawCornerFlags_Right : ImDrawCornerFlags_Left));
        }
        box(at(t.at) - 2 * s, at(t.at) + 2 * s, mid - 20 * s, mid + 20 * s, kInk, 2);
        box(at(t.at) - 1 * s, at(t.at) + 1 * s, mid - 20 * s, mid + 20 * s, kText, 0);
        p.dl->AddCircleFilled(pt(at(t.at), mid - 20 * s), 6 * s, kText, 20);

        // The button everything here is for, with the length of the clip
        const std::string keep = Tr(Str::RecClip), length = Clock(static_cast<double>(t.to - t.from) / Rec::kRate), keepKey = KeyOf(Action::Hide, usingPad_);
        const float capW = keepKey.empty() ? 0 : KeyCap(p, 0, 0, keepKey, playStation_, false) + 10 * s, kw = upright ? w - 48 * s : std::max(p.measure(keep, 18).x, p.measure(length, 15).x) + capW + 36 * s;
        const float kh = upright ? 56 * s : 68 * s;
        const ImVec2 k1(e.x - 24 * s, e.y - (upright ? 24 : 22) * s), k0(k1.x - kw, k1.y - kh);
        ImGui::SetCursorScreenPos(k0);
        if (ImGui::InvisibleButton("keep", ImVec2(kw, kh))) todo.push_back([this] { PlayerKey(Nav::Hide); });
        p.box(k0, k1, ImGui::IsItemHovered() ? kAccentHi : kAccent, 12);
        if (!keepKey.empty()) KeyCap(p, k0.x + 16 * s, (k0.y + k1.y) / 2, keepKey, playStation_);
        const float km = (k0.x + 16 * s + capW + k1.x - 16 * s) / 2, ky = (k0.y + k1.y) / 2;
        p.textMid(ImVec2(km, ky - 11 * s), keep, 18, kInk, k1.x - k0.x - capW - 24 * s);
        p.textMid(ImVec2(km, ky + 12 * s), length, 15, kInk);

        // The keys, one under the other when it is upright, else on as many lines as they need. Those about the window
        // itself are buttons too.
        const float left = upright ? mid + 34 * s : x + 24 * s, right = upright ? e.x - 16 * s : k0.x - 14 * s, line = (upright ? 32 : 31) * s;
        float kx = left, cy = upright ? u0 + 10 * s : k0.y + 6 * s;
        auto hint = [&](std::initializer_list<Action> keys, Str label, const char* or_ = nullptr, const char* button = nullptr) {
            std::vector<std::string> caps;
            for (Action a : keys) if (std::string key = KeyOf(a, usingPad_); !key.empty()) caps.push_back(key);
            if (caps.empty() && or_) caps.push_back(or_);
            if (caps.empty() && !button) return false;
            float used = 0;
            for (const std::string& key : caps) used += KeyCap(p, 0, 0, key, playStation_, false) + 4 * s;
            const std::string text = Tr(label);
            const float px = upright ? p.fit(text, 15, right - left - used - 3 * s) : 15, full = used + 3 * s + p.measure(text, px).x;
            if (!upright && kx > left && kx + full > right) { kx = left; cy += line; }
            bool hit = false, hot = false;
            if (button) {
                ImGui::SetCursorScreenPos(ImVec2(kx - 4 * s, cy - 15 * s));
                hit = ImGui::InvisibleButton(button, ImVec2(full + 8 * s, 30 * s));
                hot = ImGui::IsItemHovered();
                p.box(ImVec2(kx - 4 * s, cy - 15 * s), ImVec2(kx + full + 4 * s, cy + 15 * s), hot ? kLine : kSurface, 8);
            }
            float cx = kx;
            for (const std::string& key : caps) cx += KeyCap(p, cx, cy, key, playStation_) + 4 * s;
            p.text(ImVec2(cx + 3 * s, cy - p.measure(text, px).y / 2), text, px, hot ? kText : kMuted);
            if (upright) cy += line;
            else kx += full + 18 * s;
            return hit;
        };
        if (moving) {
            if (usingPad_) { // the stick works too
                Arrow(p, ImVec2(kx + 12 * s, cy), Dir::None, true);
                const std::string text = Tr(Str::LookMove);
                p.text(ImVec2(kx + 32 * s, cy - p.measure(text, 15).y / 2), text, 15, kMuted);
                if (upright) cy += line; else kx += 50 * s + p.measure(text, 15).x;
            } else hint({ Action::NavLeft, Action::NavRight, Action::NavUp, Action::NavDown }, Str::LookMove);
            hint({ Action::Smaller, Action::Bigger }, Str::LookSize);
            if (hint({ Action::Usual }, Str::LookResetOne, nullptr, "usual")) { spot = Spot(); lookChanged_ = true; }
            if (hint({ Action::Accept }, Str::LookDone, nullptr, "done")) playerMoving_ = false;
            if (!upright) {
                const std::string text = Tr(Str::RecEdges);
                p.text(ImVec2(left, e.y - 30 * s - p.measure(text, 15).y / 2), text, p.fit(text, 15, right - left), kMuted);
            } else p.text(ImVec2(left, cy), Tr(Str::RecEdgeOff), 15, kMuted, right - left);
        } else {
            hint({ Action::Accept }, Str::RecPause);
            hint({ Action::NavLeft, Action::NavRight }, Str::RecSeek);
            hint({ Action::SeekFine }, Str::RecFine);
            hint({ Action::SeekFast }, Str::RecFast);
            hint({ Action::PrevTab }, Str::RecFrom);
            hint({ Action::NextTab }, Str::RecTo);
            if (tries > 1) hint({ Action::NavUp, Action::NavDown }, Str::RecOther);
            hint({ Action::Usual }, Str::RecSpeed);
            if (hint({ Action::ShowPlayer }, Str::RecHide, nullptr, "hide")) { playerHidden_ = true; hiddenAt_ = Now(); }
            if (hint({ Action::MovePlayer }, Str::RecMove, nullptr, "place")) playerMoving_ = true;
            if (hint({ Action::Back }, Str::RecBack, usingPad_ ? nullptr : "Escape", "back")) todo.push_back([this] { StopPlaying(true); });
        }

        // Dragged by anything that is not a button, and resized by a corner
        const ImVec2 g(spot.side == 2 ? x : e.x, upright ? e.y : y);
        const float gx = spot.side == 2 ? 1.0f : -1.0f, gy = upright ? -1.0f : 1.0f;
        ImGui::SetCursorScreenPos(ImVec2(std::min(g.x, g.x + gx * 20 * s), std::min(g.y, g.y + gy * 20 * s)));
        ImGui::InvisibleButton("size", ImVec2(20 * s, 20 * s));
        const bool onGrip = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (ImGui::IsItemActivated()) { playerDrag_ = {}; playerDrag_.on = playerDrag_.sizing = true; playerDrag_.from = mousePos; playerDrag_.size = spot.size; }
        for (float k : { 8.0f, 13.0f }) p.dl->AddLine(ImVec2(g.x + gx * k * s, g.y + gy * 5 * s), ImVec2(g.x + gx * 5 * s, g.y + gy * k * s), onGrip ? kAccent : kDim, 1.5f * s);
        ImGui::SetCursorScreenPos(o);
        ImGui::InvisibleButton("window", size);
        if (ImGui::IsItemActivated()) { playerDrag_ = {}; playerDrag_.on = true; playerDrag_.grab = ImVec2(mousePos.x - x, mousePos.y - y); playerDrag_.from = mousePos; playerDrag_.flip = mousePos.x; }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    if (live && !h.rec.note.empty()) DrawRecording(h);
}

// "2026-12-31" as the player writes it.
static std::string DateText(const std::string& iso) {
    int y = 0, m = 0, d = 0;
    if (sscanf_s(iso.c_str(), "%d-%d-%d", &y, &m, &d) != 3 || m < 1 || m > 12) return iso;
    return Tr(Str::DateForm, std::to_string(d), Parts(Str::Months)[m - 1], std::to_string(y));
}

void TitanTrainer::OpenNews(int tab) {
    newsOpen_ = true;
    newsTab_ = tab;
}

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
    // What there is to read: a heading is a version and its date, a note is grey, the rest are the points.
    struct Line { enum { Heading, Note, Point } kind; std::string text; };
    std::vector<Line> lines;
    if (newsTab_) {
        if (!roadmap_.updated.empty()) lines.push_back({ Line::Note, Tr(Str::NewsUpdated, DateText(roadmap_.updated)) });
        if (!roadmap_.intro.now().empty()) lines.push_back({ Line::Note, roadmap_.intro.now() });
        for (const Roadmap::Line& l : roadmap_.items) lines.push_back({ Line::Point, l.now() });
        if (roadmapUnseen_.exchange(false)) gameWrapper->Execute([this, mark = roadmap_.mark](GameWrapper*) { cvarManager->getCvar("tt_roadmap_seen").setValue(mark); cvarManager->executeCommand("writeconfig", false); });
    } else for (const NewsOf& r : kNews) {
        lines.push_back({ Line::Heading, std::string(r.version) + "|" + DateText(r.date) });
        for (const std::string& t : Parts(r.text)) lines.push_back({ Line::Point, t });
    }
    float textW = 470 * s;
    for (const Line& l : lines) if (l.kind == Line::Point) textW = std::max(textW, m.measure(l.text, 17).x);
    textW = std::min({ textW, 640 * s, scr.x - 2 * side - dot - 40 * s });
    const float room = textW + dot;
    auto tall = [&](const Line& l) { return l.kind == Line::Point ? m.measure(l.text, 17, textW).y : l.kind == Line::Note ? m.measure(l.text, 16, room).y : 30 * s; };
    float textH = -gap;
    for (const Line& l : lines) textH += tall(l) + gap;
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
        for (const Line& l : lines) {
            if (l.kind == Line::Heading) {
                const size_t bar = l.text.find('|');
                const std::string version = l.text.substr(0, bar), date = l.text.substr(bar + 1);
                const float x = c.x + q.measure(version, 20).x + 12 * s, cy = y + 15 * s;
                q.text(ImVec2(c.x, cy - q.measure(version, 20).y / 2), version, 20, kAccent);
                q.text(ImVec2(x, cy - q.measure(date, 15).y / 2 + 1 * s), date, 15, kMuted);
                q.dl->AddLine(ImVec2(x + q.measure(date, 15).x + 12 * s, cy + 2 * s), ImVec2(c.x + room, cy + 2 * s), kLine);
            } else if (l.kind == Line::Note) q.text(ImVec2(c.x, y), l.text, 16, kMuted, room);
            else {
                q.dl->AddCircleFilled(ImVec2(c.x + 7 * s, y + q.measure("A", 17).y / 2), 4 * s, kAccent, 16);
                q.text(ImVec2(c.x + dot, y), l.text, 17, kText, textW);
            }
            y += tall(l) + gap;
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
        const bool menu = e == Element::Menu, always = menu || e == Element::Player, controls = e == Element::Controls;
        Spot& spot = look_.spots[i];
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(ImVec2(o.x, y));
        if (always) p.text(ImVec2(o.x, y + 16 * s - p.measure(names[i], 17).y / 2), names[i], 17, kMuted);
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
        if (layoutPick_ == Element::Menu || layoutPick_ == Element::Player) return; // or there would be no way back
        if (layoutPick_ == Element::Controls) todo.push_back([this, on = !showInputs_] { cvarManager->getCvar("tt_inputs").setValue(on); });
        else { look_.at(layoutPick_).shown = !look_.at(layoutPick_).shown; lookChanged_ = true; }
    };
    auto usualPlace = [&] { Spot& spot = look_.at(layoutPick_); const bool shown = spot.shown; spot = Spot(); spot.shown = shown; lookChanged_ = true; };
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
        } else if (v > Nav::Right) continue; // not for this page
        else if (layoutPick_ == Element::Player) NudgePlayer(v);
        else {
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
        playerDrag_ = {};
        playerDrag_.grab = grab;
        playerDrag_.flip = mouse.x;
    }
    if (!ImGui::IsMouseDown(0)) {
        if (grabbed && layoutPick_ != Element::Player) { // dropped next to its usual place: that is what was meant
            Spot& spot = look_.at(layoutPick_);
            if (std::fabs(spot.x) < 8.0f) spot.x = 0.0f;
            if (std::fabs(spot.y) < 8.0f) spot.y = 0.0f;
        }
        grabbed = false;
    }
    if (grabbed && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) layoutPick_ == Element::Player ? DragPlayer(mouse) : moveTo(ImVec2(mouse.x - grab.x, mouse.y - grab.y));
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
    else if (layoutPick_ == Element::Record) DrawRecording(h);
    else if (layoutPick_ == Element::Player) {
        const int count = 20 * Rec::kRate;
        h.play = { true, false, false, 0.4 * count, count / 4, 3 * count / 4, count, 0.5f, Tr(Str::RecName, "1"), std::make_shared<const std::vector<int>>(std::vector<int>{ 0, count / 5 }) };
        DrawPlayer(h, todo);
    }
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
        const bool always = menu || layoutPick_ == Element::Player;
        if (!always) {
            ImGui::SetCursorScreenPos(ImVec2(x, y));
            if (Switch(p, Lang::Raw(Str::LookShown), isShown(layoutPick_), w)) toggle();
            const std::string key = QuickKey(Nav::Hide, usingPad_);
            capAt(x + w - 56 * s - capWidth(key), y + 16 * s, key);
        }
        y += always ? 22 * s : 40 * s;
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
