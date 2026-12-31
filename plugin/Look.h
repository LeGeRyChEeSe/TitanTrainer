#pragma once
// What the player can change in the way the plugin looks: where things are, their size, the colours, the font.
// Plain data, saved as settings (tt_ui_*, tt_color_*).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>

namespace Ui {

// Menu is the window itself, Player the one that plays a recording, Hint the button shown in Free Play and Record the dot
// shown while recording. The others are on the screen during a lesson.
enum class Element { Card, Coach, Lean, Controls, Keys, MenuButton, Hint, Menu, Record, Player, Count };
constexpr int kElements = static_cast<int>(Element::Count);
constexpr const char* kElementIds[] = { "card", "coach", "lean", "controls", "keys", "menubutton", "hint", "menu", "record", "player" };
static_assert(std::size(kElementIds) == kElements);

// x, y: how far from its usual place, in 1080p pixels, so that it stays right on any screen.
// side: attached to the left (1) or the right (2) of the screen, upright. Only for the player.
struct Spot { float x = 0.0f, y = 0.0f, size = 1.0f; bool shown = true; int side = 0; };
constexpr float kMinSize = 0.5f, kMaxSize = 2.0f, kMinMenu = 0.7f, kMaxMenu = 1.3f;

enum class Role { Accent, Back, Go, Wait, Bad, Count };
constexpr int kRoles = static_cast<int>(Role::Count);
constexpr const char* kRoleIds[] = { "accent", "background", "success", "warning", "mistake" };
static_assert(std::size(kRoleIds) == kRoles);

struct Color { float r = 0.0f, g = 0.0f, b = 0.0f; }; // 0 to 1
constexpr Color Hex(uint32_t v) { return { ((v >> 16) & 255) / 255.0f, ((v >> 8) & 255) / 255.0f, (v & 255) / 255.0f }; }

struct Theme { uint32_t colors[kRoles]; }; // same order as Role
constexpr Theme kThemes[] = { // names: Str::LookThemes
    { { 0x38BDF8, 0x0D111C, 0x34E06E, 0xFFC42E, 0xFF5C5C } },
    { { 0xA78BFA, 0x120E1F, 0x34E06E, 0xFFC42E, 0xFF5C5C } },
    { { 0xFB923C, 0x1A120D, 0x34E06E, 0xFFD84A, 0xFF5C5C } },
    { { 0xF472B6, 0x1B0F18, 0x34E06E, 0xFFC42E, 0xFF6A5C } },
    { { 0xD4D8E0, 0x111214, 0x34E06E, 0xFFC42E, 0xFF5C5C } },
    { { 0xC9B6FF, 0x0D111C, 0x4DB4FF, 0xF0E442, 0xFF8A3D } }, // told apart without red and green
};

struct Font { const char* name; const char* file; bool windows; }; // windows: from the Windows fonts, else from BakkesMod's
constexpr Font kFonts[] = {
    { "Roboto", "Roboto-Medium.ttf", false }, { "Ubuntu", "Ubuntu-Regular.ttf", false }, { "Segoe UI", "seguisb.ttf", true }, { "Bahnschrift", "bahnschrift.ttf", true },
    { "Trebuchet", "trebucbd.ttf", true }, { "Verdana", "verdana.ttf", true }, { "Comic Sans", "comicbd.ttf", true }, { "Consolas", "consolab.ttf", true },
};

struct Look {
    Spot spots[kElements];
    Color colors[kRoles];
    float opacity = 0.92f; // of the cards on the screen
    int font = 0;

    Look() { theme(0); }
    void theme(int t) { for (int i = 0; i < kRoles; ++i) colors[i] = Hex(kThemes[t].colors[i]); }
    Spot& at(Element e) { return spots[static_cast<int>(e)]; }
    const Spot& at(Element e) const { return spots[static_cast<int>(e)]; }
};

inline std::string ToText(const Spot& s) {
    char b[64];
    std::snprintf(b, sizeof(b), "%.0f %.0f %.2f %d", std::round(s.x) + 0.0f, std::round(s.y) + 0.0f, /* never "-0" */ s.size, s.shown ? 1 : 0);
    return s.side ? b + std::string(s.side == 1 ? " left" : " right") : b;
}
inline Spot ReadSpot(const std::string& t, bool menu) {
    Spot s;
    int shown = 1;
    if (sscanf_s(t.c_str(), "%f %f %f %d", &s.x, &s.y, &s.size, &shown) < 3 || !std::isfinite(s.x + s.y + s.size)) return {};
    s.x = std::clamp(s.x, -8000.0f, 8000.0f);
    s.y = std::clamp(s.y, -4000.0f, 4000.0f);
    s.size = std::clamp(s.size, menu ? kMinMenu : kMinSize, menu ? kMaxMenu : kMaxSize);
    s.shown = shown != 0;
    s.side = t.find("left") != std::string::npos ? 1 : t.find("right") != std::string::npos ? 2 : 0;
    return s;
}

inline uint32_t ToHex(Color c) {
    auto part = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return part(c.r) << 16 | part(c.g) << 8 | part(c.b);
}
inline std::string ToText(Color c) {
    char b[16];
    std::snprintf(b, sizeof(b), "#%06X", ToHex(c));
    return b;
}
inline Color ReadColor(const std::string& t, Color otherwise) {
    if (t.size() != 7 || t[0] != '#' || t.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) return otherwise;
    return Hex(static_cast<uint32_t>(std::strtoul(t.c_str() + 1, nullptr, 16)));
}

struct Hsv { float h = 0.0f, s = 0.0f, v = 0.0f; }; // 0 to 1
inline Hsv ToHsv(Color c) {
    const float hi = std::max({ c.r, c.g, c.b }), lo = std::min({ c.r, c.g, c.b }), d = hi - lo;
    float h = 0.0f;
    if (d > 0.0f) h = hi == c.r ? (c.g - c.b) / d : hi == c.g ? 2.0f + (c.b - c.r) / d : 4.0f + (c.r - c.g) / d;
    return { h < 0.0f ? h / 6.0f + 1.0f : h / 6.0f, hi > 0.0f ? d / hi : 0.0f, hi };
}
inline Color FromHsv(Hsv k) {
    auto part = [&](float n) { const float t = std::fmod(n + k.h * 6.0f, 6.0f); return k.v - k.v * k.s * std::clamp(std::min(t, 4.0f - t), 0.0f, 1.0f); };
    return { part(5.0f), part(3.0f), part(1.0f) };
}
inline Color Mix(Color a, Color b, float t) { return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t }; }

inline float Light(Color c) { // relative luminance
    auto part = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * part(c.r) + 0.7152f * part(c.g) + 0.0722f * part(c.b);
}
// Dark text is written on these colours and white text on the background: whatever is chosen, it can be read.
inline Color Readable(Color c, Role role) {
    const bool back = role == Role::Back;
    for (int i = 0; i < 40 && (back ? Light(c) > 0.035f : Light(c) < 0.2f); ++i) c = Mix(c, back ? Color{ 0, 0, 0 } : Color{ 1, 1, 1 }, 0.08f);
    return c;
}

} // namespace Ui
