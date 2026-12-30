// Keys and buttons drawn the way they look on the player's keyboard, mouse or controller, alone or inside a sentence.
#pragma once

#include "Lang.h"
#include "UiTheme.h"

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

std::string KeyLabel(const std::string& key, bool playStation);

namespace Ui {

using DashCoach::Dir;

// Inside a text, a key is its name in the game between these two characters.
constexpr char kKeyOpen = '\x01', kKeyClose = '\x02';
inline std::string KeyToken(const std::string& key) { return key.empty() ? "" : kKeyOpen + key + kKeyClose; }
// The left stick pushed in a direction, as a key.
inline std::string StickToken(Dir d) { return KeyToken("Stick" + std::to_string(static_cast<int>(d))); }

constexpr ImU32 kButton = Rgba(22, 26, 36), kButtonEdge = Rgba(92, 104, 134);

// One direction: an arrow key, or a D-pad with that side lit (Dir::None: the whole D-pad).
inline void Arrow(const Painter& p, ImVec2 c, Dir d, bool pad) {
    const float s = p.s, r = 12 * s, w = 4.2f * s;
    if (!pad) {
        p.box(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), kButtonEdge, 5);
        p.box(ImVec2(c.x - r + s, c.y - r + s), ImVec2(c.x + r - s, c.y + r - 3 * s), kButton, 4);
        p.arrow(ImVec2(c.x, c.y - s), 6 * s, d, kText);
        return;
    }
    p.dl->AddCircleFilled(c, r + s, kButton, 28);
    for (Dir side : { Dir::F, Dir::B, Dir::L, Dir::R }) {
        const float dx = side == Dir::L ? -1.0f : side == Dir::R ? 1.0f : 0.0f, dy = side == Dir::F ? -1.0f : side == Dir::B ? 1.0f : 0.0f, end = r - 1.5f * s;
        const ImVec2 a(c.x + dx * w, c.y + dy * w), b(c.x + dx * end, c.y + dy * end);
        const float ox = dx ? 0.0f : w, oy = dy ? 0.0f : w;
        p.box(ImVec2(std::min(a.x, b.x) - ox, std::min(a.y, b.y) - oy), ImVec2(std::max(a.x, b.x) + ox, std::max(a.y, b.y) + oy), side == d || d == Dir::None ? kText : kDim, 2);
    }
    p.box(ImVec2(c.x - w, c.y - w), ImVec2(c.x + w, c.y + w), d == Dir::None ? kText : kDim, 0);
}

// Returns its width; only measures without draw. 24 units high.
inline float KeyCap(const Painter& p, float x, float cy, const std::string& key, bool playStation, bool draw = true) {
    const float s = p.s, r = 12 * s;
    const ImVec2 c(x + r, cy);
    auto disc = [&](ImVec2 at) { p.dl->AddCircleFilled(at, r, kButton, 28); p.dl->AddCircle(at, r - 0.75f * s, kButtonEdge, 28, 1.5f * s); };

    static const std::pair<const char*, Dir> arrows[] = { { "Up", Dir::F }, { "Down", Dir::B }, { "Left", Dir::L }, { "Right", Dir::R } };
    for (const auto& [name, d] : arrows) {
        const bool pad = key == std::string("XboxTypeS_DPad_") + name;
        if (!pad && key != name) continue;
        if (draw) Arrow(p, c, d, pad);
        return 2 * r;
    }

    // Face buttons
    if (key.size() == 11 && key.rfind("XboxTypeS_", 0) == 0) {
        if (!draw) return 2 * r;
        const char b = key.back();
        disc(c);
        const float w = 2.4f * s;
        if (!playStation) p.textMid(c, std::string(1, b), 16, b == 'A' ? Rgba(120, 208, 72) : b == 'B' ? Rgba(242, 78, 66) : b == 'X' ? Rgba(70, 150, 245) : Rgba(250, 196, 52));
        else if (b == 'A') for (float d : { -1.0f, 1.0f }) p.dl->AddLine(ImVec2(c.x - 5 * s, c.y - 5 * s * d), ImVec2(c.x + 5 * s, c.y + 5 * s * d), Rgba(122, 176, 240), w);
        else if (b == 'B') p.dl->AddCircle(c, 5.8f * s, Rgba(250, 84, 84), 24, w);
        else if (b == 'X') p.dl->AddRect(ImVec2(c.x - 5 * s, c.y - 5 * s), ImVec2(c.x + 5 * s, c.y + 5 * s), Rgba(240, 130, 200), 0, 0, w);
        else p.dl->AddTriangle(ImVec2(c.x, c.y - 6.5f * s), ImVec2(c.x + 6 * s, c.y + 4 * s), ImVec2(c.x - 6 * s, c.y + 4 * s), Rgba(64, 222, 160), w);
        return 2 * r;
    }

    // Sticks: pushed in a direction, moved as an axis, or pressed (L3 / R3)
    const bool pushed = key.rfind("Stick", 0) == 0, leftAxis = key == "XboxTypeS_LeftX" || key == "XboxTypeS_LeftY", rightAxis = key == "XboxTypeS_RightX" || key == "XboxTypeS_RightY";
    if (pushed || leftAxis || rightAxis) {
        const Dir d = pushed ? static_cast<Dir>(std::atoi(key.c_str() + 5)) : Dir::None;
        const ImVec2 m(x + 17 * s, cy);
        if (!draw) return 34 * s;
        float f = 0.0f, sd = 0.0f;
        DashCoach::DirVector(d, f, sd);
        const float n = std::max(0.01f, std::hypot(f, sd));
        const ImVec2 v(sd / n, -f / n);
        p.box(ImVec2(x, cy - 13 * s), ImVec2(x + 34 * s, cy + 13 * s), kButton, 8); // the arrow must show on a bright card
        p.dl->AddCircleFilled(m, 11 * s, kSurfaceHi, 28);
        p.dl->AddCircle(m, 10.2f * s, kButtonEdge, 28, 1.6f * s);
        const ImVec2 knob(m.x + (d == Dir::None ? 0 : v.x * 4 * s), m.y + (d == Dir::None ? 0 : v.y * 4 * s));
        p.dl->AddCircleFilled(knob, 6.5f * s, kText, 24);
        if (d == Dir::None) p.textMid(knob, rightAxis ? "R" : "L", 12, kInk);
        else {
            // Up and down stay inside the line of text, left and right have room on the sides.
            const float reach = std::fabs(v.y) > 0.9f ? 12.5f : 16.0f;
            const ImVec2 tip(m.x + v.x * reach * s, m.y + v.y * reach * s), base(tip.x - v.x * 7 * s, tip.y - v.y * 7 * s);
            const ImVec2 a(base.x - v.y * 4.2f * s, base.y + v.x * 4.2f * s), b(base.x + v.y * 4.2f * s, base.y - v.x * 4.2f * s);
            p.dl->AddTriangleFilled(tip, a, b, kAccent);
            p.dl->AddTriangle(tip, a, b, kInk, 1.0f * s);
        }
        return 34 * s;
    }
    if (key == "XboxTypeS_LeftThumbStick" || key == "XboxTypeS_RightThumbStick") {
        if (!draw) return 2 * r;
        disc(c);
        p.dl->AddCircle(c, 8.8f * s, kButtonEdge, 28, 1.0f * s);
        p.textMid(c, KeyLabel(key, playStation), 12, kText);
        return 2 * r;
    }

    // Bumpers are flat, triggers are tall with a round top
    const bool trigger = key.rfind("XboxTypeS_LeftTrigger", 0) == 0 || key.rfind("XboxTypeS_RightTrigger", 0) == 0;
    if (trigger || key == "XboxTypeS_LeftShoulder" || key == "XboxTypeS_RightShoulder") {
        const float w = 32 * s, top = cy - (trigger ? 12 : 9) * s, bottom = cy + (trigger ? 12 : 9) * s;
        if (!draw) return w;
        for (int i = 0; i < 2; ++i) {
            const float e = i * 1.5f * s;
            p.dl->AddRectFilled(ImVec2(x + e, top + e), ImVec2(x + w - e, bottom - e), i ? kButton : kButtonEdge, (trigger ? 10 : 6) * s - e, ImDrawCornerFlags_Top);
        }
        const bool left = key.find("Left") != std::string::npos;
        p.textMid(ImVec2(x + w / 2, cy + (trigger ? s : 0)), playStation ? (left ? (trigger ? "L2" : "L1") : (trigger ? "R2" : "R1")) : (left ? (trigger ? "LT" : "LB") : (trigger ? "RT" : "RB")), 14, kText);
        return w;
    }
    if (key == "XboxTypeS_Start" || (key == "XboxTypeS_Back" && !playStation)) {
        if (!draw) return 2 * r;
        disc(c);
        if (key == "XboxTypeS_Start") for (int i = -1; i <= 1; ++i) p.box(ImVec2(c.x - 5 * s, c.y + (i * 4 - 0.9f) * s), ImVec2(c.x + 5 * s, c.y + (i * 4 + 0.9f) * s), kText, 0);
        else for (float d : { -1.0f, 1.0f }) p.dl->AddRect(ImVec2(c.x + (d * 2 - 4) * s, c.y + (d * 2 - 3) * s), ImVec2(c.x + (d * 2 + 4) * s, c.y + (d * 2 + 3) * s), kText, 0, 0, 1.5f * s);
        return 2 * r;
    }

    // Mouse, with the button lit
    static const std::pair<const char*, int> mouse[] = { { "LeftMouseButton", 0 }, { "RightMouseButton", 1 }, { "MiddleMouseButton", 2 }, { "ThumbMouseButton", 3 }, { "ThumbMouseButton2", 4 },
                                                        { "MouseScrollUp", 5 }, { "MouseScrollDown", 6 } };
    for (const auto& [name, button] : mouse) {
        if (key != name) continue;
        const float w = 22 * s, x0 = x + 2 * s, x1 = x + w - 2 * s, y0 = cy - r, y1 = cy + r, mx = (x0 + x1) / 2, split = cy - 1 * s;
        if (!draw) return w;
        p.box(ImVec2(x0, y0), ImVec2(x1, y1), kButtonEdge, 9);
        p.box(ImVec2(x0 + 1.5f * s, y0 + 1.5f * s), ImVec2(x1 - 1.5f * s, y1 - 1.5f * s), kButton, 7.5f);
        if (button == 0) p.dl->AddRectFilled(ImVec2(x0 + 1.5f * s, y0 + 1.5f * s), ImVec2(mx, split), kAccent, 7.5f * s, ImDrawCornerFlags_TopLeft);
        if (button == 1) p.dl->AddRectFilled(ImVec2(mx, y0 + 1.5f * s), ImVec2(x1 - 1.5f * s, split), kAccent, 7.5f * s, ImDrawCornerFlags_TopRight);
        p.dl->AddLine(ImVec2(x0 + 1.5f * s, split), ImVec2(x1 - 1.5f * s, split), kButtonEdge, 1.2f * s);
        p.dl->AddLine(ImVec2(mx, y0 + 1.5f * s), ImVec2(mx, split), kButtonEdge, 1.2f * s);
        if (button == 2) p.box(ImVec2(mx - 2.5f * s, y0 + 3 * s), ImVec2(mx + 2.5f * s, split - 1 * s), kAccent, 2);
        if (button == 3 || button == 4) p.box(ImVec2(x0 - 2 * s, cy + (button == 3 ? 3 : -3) * s), ImVec2(x0 + 3 * s, cy + (button == 3 ? 8 : 2) * s), kAccent, 1.5f);
        if (button >= 5) p.arrow(ImVec2(mx, cy + 5 * s), 4.5f * s, button == 5 ? Dir::F : Dir::B, kAccent);
        return w;
    }

    // A keyboard key: a lighter front edge under its face
    const bool shift = key == "LeftShift" || key == "RightShift";
    const std::string t = KeyLabel(key, playStation);
    const float up = shift ? 14 * s : 0.0f, w = std::max(2 * r, p.measure(t, 15).x + up + 14 * s);
    if (draw) {
        p.box(ImVec2(x, cy - r), ImVec2(x + w, cy + r), kButtonEdge, 5);
        p.box(ImVec2(x + s, cy - r + s), ImVec2(x + w - s, cy + r - 3 * s), kButton, 4);
        if (shift) p.arrow(ImVec2(x + 13 * s, cy - s), 5.5f * s, Dir::F, kText);
        p.textMid(ImVec2(x + (w + up) / 2, cy - s), t, 15, kText);
    }
    return w;
}

// Text with keys in it, at pos. Wraps between words like Painter::text, and returns the size; only measures without draw.
inline ImVec2 Rich(const Painter& p, ImVec2 pos, const std::string& t, float px, ImU32 col, bool playStation, float wrap = 0.0f, bool draw = true) {
    if (t.find(kKeyOpen) == std::string::npos) {
        if (draw) p.text(pos, t, px, col, wrap);
        return p.measure(t, px, wrap);
    }
    const float space = p.measure(" ", px).x, textH = p.measure("A", px).y, lineH = std::max(textH, 28 * p.s);
    float x = 0.0f, y = 0.0f, widest = 0.0f;
    struct Piece { std::string text; bool key; float w; };
    for (size_t i = 0; i < t.size();) {
        if (t[i] == ' ') { x += space; ++i; continue; }
        if (t[i] == '\n') { x = 0.0f; y += lineH; ++i; continue; }
        std::vector<Piece> word;
        float w = 0.0f;
        while (i < t.size() && t[i] != ' ' && t[i] != '\n') {
            const bool key = t[i] == kKeyOpen;
            size_t end = key ? t.find(kKeyClose, i) : t.find_first_of(std::string(" \n") + kKeyOpen, i);
            if (end == std::string::npos) end = t.size();
            Piece piece{ t.substr(i + key, end - i - key), key, 0.0f };
            piece.w = key ? KeyCap(p, 0, 0, piece.text, playStation, false) : p.measure(piece.text, px).x;
            w += piece.w;
            word.push_back(std::move(piece));
            i = std::min(t.size(), end + key);
        }
        if (wrap > 0.0f && x > 0.0f && x + w > wrap) { x = 0.0f; y += lineH; }
        for (const Piece& piece : word) {
            if (draw && piece.key) KeyCap(p, pos.x + x, pos.y + y + lineH / 2, piece.text, playStation);
            else if (draw) p.text(ImVec2(pos.x + x, pos.y + y + (lineH - textH) / 2), piece.text, px, col);
            x += piece.w;
        }
        widest = std::max(widest, x);
    }
    return ImVec2(widest, y + lineH);
}

} // namespace Ui
