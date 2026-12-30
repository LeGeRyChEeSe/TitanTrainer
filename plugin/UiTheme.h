#pragma once
// Palette and drawing helpers shared by the HUD and the menu. Render thread only.

#include "TitanTrainer.h"
#include "imgui.h"
#include <utility>
#include <iterator>
#include <atomic>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <initializer_list>
#include <string>

namespace Ui {

constexpr ImU32 Rgba(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }

// Set by UsePalette from the player's colours, every frame.
inline ImU32 kBg, kBgMenu, kSurface, kSurfaceHi, kDim, kLine, kMuted, kAccent, kAccentHi, kGo, kWait, kBad;
constexpr ImU32 kText = Rgba(241, 245, 255), kInk = Rgba(9, 14, 24);

inline ImU32 Rgba(Color c, float a = 1.0f) {
    auto part = [](float v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return Rgba(part(c.r), part(c.g), part(c.b), part(a));
}

inline void UsePalette(const Look& look) {
    auto pick = [&](Role r) { return Readable(look.colors[static_cast<int>(r)], r); };
    const Color back = pick(Role::Back), accent = pick(Role::Accent);
    kBg = Rgba(back, look.opacity);
    kBgMenu = Rgba(back, 0.98f);
    // The greys are the background made lighter, with its tint.
    const Hsv k = ToHsv(back);
    auto grey = [&](float s, float v) { return Rgba(FromHsv({ k.h, std::min(1.0f, k.s * s), std::min(1.0f, v + k.v - 0.11f) })); };
    kSurface = grey(0.864f, 0.212f);
    kSurfaceHi = grey(0.848f, 0.302f);
    kLine = grey(0.811f, 0.361f);
    kDim = grey(0.720f, 0.447f);
    kMuted = grey(0.385f, 0.761f);
    kAccent = Rgba(accent);
    kAccentHi = Rgba(Mix(accent, { 1, 1, 1 }, 0.3f));
    kGo = Rgba(pick(Role::Go));
    kWait = Rgba(pick(Role::Wait));
    kBad = Rgba(pick(Role::Bad));
}

inline ImU32 Fade(ImU32 c, float a) {
    return (c & 0x00FFFFFFu) | (static_cast<ImU32>(((c >> 24) & 0xFF) * std::clamp(a, 0.0f, 1.0f)) << 24);
}

// Every text size used, in 1080p pixels. Each has its own font: a font drawn at another size than its own is a bit blurry.
constexpr float kTextSizes[] = { 12, 14, 15, 16, 17, 18, 20, 23, 28, 30, 34 };
// The fonts the player can choose instead only have some of them: the others are drawn from the next one up.
constexpr float kFewSizes[] = { 12, 14, 16, 20, 28, 34 };
inline std::atomic<ImFont*> textFonts[std::size(kTextSizes)]; // filled by TitanTrainer::UseFonts

// Every size is in 1080p pixels, multiplied by the screen scale.
struct Painter {
    ImDrawList* dl;
    float s;
    bool anySize = false; // draw with the current font, for BakkesMod's own windows

    // The smallest font that is big enough, and the size to draw it at.
    std::pair<ImFont*, float> fontFor(float px) const {
        const float size = px * s;
        ImFont *best = nullptr, *biggest = nullptr;
        if (!anySize) for (const auto& font : textFonts) {
            ImFont* f = font;
            if (!f || !f->IsLoaded()) continue;
            if (!biggest || f->FontSize > biggest->FontSize) biggest = f;
            if (f->FontSize > size - 0.6f && (!best || f->FontSize < best->FontSize)) best = f;
        }
        if (!best) best = biggest;
        if (!best) return { ImGui::GetFont(), size }; // still loading
        return { best, std::fabs(best->FontSize - size) < 0.6f ? best->FontSize : size };
    }
    ImVec2 measure(const std::string& t, float px, float wrap = 0.0f) const {
        const auto [font, size] = fontFor(px);
        return font->CalcTextSizeA(size, FLT_MAX, wrap, t.c_str());
    }
    void text(ImVec2 p, const std::string& t, float px, ImU32 col, float wrap = 0.0f) const {
        const auto [font, size] = fontFor(px);
        dl->AddText(font, size, ImVec2(std::floor(p.x), std::floor(p.y)), col, t.c_str(), nullptr, wrap);
    }
    // The biggest size, from px down, at which the text is not wider than maxW.
    float fit(const std::string& t, float px, float maxW) const {
        for (size_t i = std::size(kTextSizes); i-- > 0;)
            if (kTextSizes[i] <= px && measure(t, kTextSizes[i]).x <= maxW) return kTextSizes[i];
        return kTextSizes[0];
    }
    // Centred on c, shrunk to fit maxW.
    void textMid(ImVec2 c, const std::string& t, float px, ImU32 col, float maxW = 0.0f) const {
        if (maxW > 0.0f) px = fit(t, px, maxW);
        const ImVec2 m = measure(t, px);
        text(ImVec2(c.x - m.x / 2, c.y - m.y / 2), t, px, col);
    }
    void box(ImVec2 a, ImVec2 b, ImU32 col, float r) const { dl->AddRectFilled(a, b, col, r * s); }
    void card(ImVec2 a, ImVec2 b, float r = 14.0f) const {
        box(a, b, kBg, r);
        dl->AddRect(a, b, kLine, r * s, ImDrawCornerFlags_All, std::max(1.0f, s));
    }
    // Returns the width used. x is the right edge when rightAligned.
    float chip(float x, float cy, const std::string& t, ImU32 bg, ImU32 fg, bool rightAligned = false) const {
        const ImVec2 m = measure(t, 15);
        const float w = m.x + 22 * s, h = 26 * s;
        if (rightAligned) x -= w;
        box(ImVec2(x, cy - h / 2), ImVec2(x + w, cy + h / 2), bg, 13);
        text(ImVec2(x + 11 * s, cy - m.y / 2), t, 15, fg);
        return w;
    }
    void arrow(ImVec2 c, float r, DashCoach::Dir d, ImU32 col) const {
        float f, sd;
        DashCoach::DirVector(d, f, sd);
        const ImVec2 v(sd, -f), n(-v.y, v.x);
        const float head = r * 0.95f;
        const ImVec2 tip(c.x + v.x * r, c.y + v.y * r), neck(tip.x - v.x * head, tip.y - v.y * head);
        dl->AddLine(ImVec2(c.x - v.x * r, c.y - v.y * r), ImVec2(neck.x + v.x, neck.y + v.y), col, r * 0.42f);
        dl->AddTriangleFilled(tip, ImVec2(neck.x + n.x * head * 0.75f, neck.y + n.y * head * 0.75f),
                              ImVec2(neck.x - n.x * head * 0.75f, neck.y - n.y * head * 0.75f), col);
    }
    // Cartoon car seen from behind, 88 units wide, leaning by some degrees (right is positive). glow: colour of its rim, 0 for the usual one.
    // The player's own car once it has been photographed, a simple drawing until then.
    void car(ImVec2 c, float u, float degrees, ImU32 glow = 0) const {
        if (ImTextureID photo = CarPhoto::Texture()) {
            const float h = 41.0f / CarPhoto::kCarPart * u, t = degrees / 57.29578f, x = std::cos(t) * h, y = std::sin(t) * h;
            const ImVec2 a(c.x - x + y, c.y - y - x), b(c.x + x + y, c.y + y - x), d(c.x + x - y, c.y + y + x), e(c.x - x - y, c.y - y + x);
            dl->AddImageQuad(photo, a, b, d, e, ImVec2(0.5f, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0.5f, 1), glow ? glow : kText);
            dl->AddImageQuad(photo, a, b, d, e, ImVec2(0, 0), ImVec2(0.5f, 0), ImVec2(0.5f, 1), ImVec2(0, 1));
            return;
        }
        struct Corner { float x, y, r; };
        const float a = degrees / 57.29578f, ca = std::cos(a), sa = std::sin(a);
        auto at = [&](float x, float y) { return ImVec2(c.x + (x * ca - y * sa) * u, c.y + (x * sa + y * ca) * u); };
        // Convex shape with rounded corners, listed clockwise.
        auto shape = [&](std::initializer_list<Corner> corners, ImU32 fill, ImU32 edge = 0, float width = 0.0f) {
            ImVec2 pts[64];
            int n = 0;
            const Corner* k = corners.begin();
            const int count = static_cast<int>(corners.size());
            for (int i = 0; i < count; ++i) {
                const Corner &q = k[i], &before = k[(i + count - 1) % count], &after = k[(i + 1) % count];
                const float lb = std::hypot(before.x - q.x, before.y - q.y), la = std::hypot(after.x - q.x, after.y - q.y);
                const float bx = q.x + (before.x - q.x) / lb * q.r, by = q.y + (before.y - q.y) / lb * q.r;
                const float ax = q.x + (after.x - q.x) / la * q.r, ay = q.y + (after.y - q.y) / la * q.r;
                for (int j = 0; j <= 6; ++j) {
                    const float t = j / 6.0f, v = 1.0f - t;
                    pts[n++] = at(v * v * bx + 2 * v * t * q.x + t * t * ax, v * v * by + 2 * v * t * q.y + t * t * ay);
                }
            }
            if (fill) dl->AddConvexPolyFilled(pts, n, fill);
            if (edge) dl->AddPolyline(pts, n, edge, true, width);
        };
        constexpr ImU32 ink = Rgba(24, 16, 44), paint = Rgba(147, 92, 255), light = Rgba(190, 152, 255), dark = Rgba(98, 54, 196), tyre = Rgba(104, 106, 128);
        const float line = std::max(1.5f, 3.4f * u);
        auto parts = [&](ImU32 only, float w) { // the outline of the whole car: everything in one colour, behind it
            for (float x : { -40.0f, 22.0f }) shape({ { x, 6, 5 }, { x + 18, 6, 5 }, { x + 18, 29, 5 }, { x, 29, 5 } }, only ? only : tyre, only ? only : ink, w);
            shape({ { -24, -30, 9 }, { 24, -30, 9 }, { 35, -4, 3 }, { -35, -4, 3 } }, only ? only : paint, only ? only : ink, w);
            shape({ { -44, -8, 9 }, { 44, -8, 9 }, { 42, 18, 7 }, { -42, 18, 7 } }, only ? only : paint, only ? only : ink, w);
        };
        if (glow) parts(glow, line + 8.0f * u);
        parts(0, line);
        shape({ { -19, -25, 5 }, { 19, -25, 5 }, { 26, -9, 3 }, { -26, -9, 3 } }, Rgba(176, 232, 255), ink, line * 0.7f); // rear window
        shape({ { -13, -23, 1 }, { -5, -23, 1 }, { -11, -11, 1 }, { -20, -11, 1 } }, Rgba(255, 255, 255, 190));            // its reflection
        shape({ { -36, -5, 2 }, { 36, -5, 2 }, { 36, -2, 1 }, { -36, -2, 1 } }, light);                                     // shine on the boot
        shape({ { -40, 10, 2 }, { 40, 10, 2 }, { 39, 16, 5 }, { -39, 16, 5 } }, dark);                                      // bumper
        for (float x : { -38.0f, 22.0f }) shape({ { x, 0, 3 }, { x + 16, 0, 3 }, { x + 16, 8, 3 }, { x, 8, 3 } }, Rgba(255, 70, 84), ink, line * 0.6f);
        for (float x : { -35.0f, 25.0f }) shape({ { x, 2, 1 }, { x + 5, 2, 1 }, { x + 5, 4, 1 }, { x, 4, 1 } }, Rgba(255, 205, 205));
        shape({ { -11, 1, 2 }, { 11, 1, 2 }, { 11, 9, 2 }, { -11, 9, 2 } }, Rgba(245, 245, 255), ink, line * 0.5f);         // number plate
    }
    // Jump: arrow leaving the ground. Steer: arrow bending to a side. Lean: tilted car, always in its own colours. Dash: direction arrow.
    void icon(ImVec2 c, float r, HudState::Icon kind, DashCoach::Dir d, ImU32 col) const {
        if (kind == HudState::Icon::Jump) {
            arrow(ImVec2(c.x, c.y - r * 0.3f), r * 0.75f, DashCoach::Dir::F, col);
            dl->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r, c.y + r), col, r * 0.28f);
        } else if (kind == HudState::Icon::Lean) {
            car(ImVec2(c.x, c.y + r * 0.05f), r * 1.28f / 44.0f, d == DashCoach::Dir::L ? -25.0f : 25.0f);
        } else if (kind == HudState::Icon::Steer) {
            const float k = d == DashCoach::Dir::L ? -1.0f : 1.0f, w = r * 0.28f;
            const ImVec2 foot(c.x - k * r * 0.6f, c.y + r * 0.95f), top(c.x - k * r * 0.6f, c.y - r * 0.35f), neck(c.x + k * r * 0.3f, c.y - r * 0.35f);
            dl->AddBezierCurve(foot, top, top, neck, col, w, 16);
            dl->AddTriangleFilled(ImVec2(c.x + k * r, c.y - r * 0.35f), ImVec2(neck.x, neck.y - r * 0.5f), ImVec2(neck.x, neck.y + r * 0.5f), col);
        } else arrow(c, r, d, col);
    }
    void check(ImVec2 c, float r, ImU32 col) const {
        dl->AddLine(ImVec2(c.x - r * 0.45f, c.y + r * 0.02f), ImVec2(c.x - r * 0.1f, c.y + r * 0.36f), col, 2.4f * s);
        dl->AddLine(ImVec2(c.x - r * 0.1f, c.y + r * 0.36f), ImVec2(c.x + r * 0.48f, c.y - r * 0.34f), col, 2.4f * s);
    }
};

} // namespace Ui
