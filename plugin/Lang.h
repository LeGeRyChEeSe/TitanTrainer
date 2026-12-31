#pragma once
// Interface languages. Adding one: a column in LangStrings.inc and an entry in kCodes.

#include "DashCoach.h"

#include <array>
#include <atomic>
#include <string>

namespace Lang {

constexpr int kCount = 6;
inline const std::array<const char*, kCount> kCodes{ "en", "fr", "es", "de", "it", "pt" };

enum class Str {
#define S(key, ...) key,
#include "LangStrings.inc"
#undef S
};

inline std::atomic<int> current{ 0 };
inline std::atomic<bool> keyboard{ false }; // the player is on keyboard: say "keys" where a controller has a stick

inline const char* Raw(Str s, int language = -1) { // -1: the one of the player
    static const char* const table[][kCount] = {
#define S(key, ...) { __VA_ARGS__ },
#include "LangStrings.inc"
#undef S
    };
    return table[static_cast<int>(s)][language < 0 ? current.load() : language];
}

inline std::string Tr(Str s, const std::string& a = "", const std::string& b = "", const std::string& c = "") {
    if (keyboard) {
        if (s == Str::Stick) s = Str::StickKeys;
        else if (s == Str::DemoWrongDir) s = Str::DemoWrongDirKeys;
        else if (s == Str::MissDoubleJump) s = Str::MissDoubleJumpKeys;
    }
    std::string out = Raw(s);
    if (keyboard) {
        const std::string stick = Raw(Str::WordStick);
        if (const size_t at = out.find(stick); at != std::string::npos) out.replace(at, stick.size(), Raw(Str::WordKeys));
    }
    const std::string* args[] = { &a, &b, &c };
    for (size_t i = 0; i + 2 < out.size();) {
        if (out[i] == '{' && out[i + 2] == '}' && out[i + 1] >= '0' && out[i + 1] <= '2') {
            const std::string& v = *args[out[i + 1] - '0'];
            out.replace(i, 3, v);
            i += v.size();
        } else ++i;
    }
    return out;
}

inline std::string DirText(DashCoach::Dir d) {
    using DashCoach::Dir;
    switch (d) {
    case Dir::F: return Tr(Str::DirF);
    case Dir::FL: return Tr(Str::DirFL);
    case Dir::FR: return Tr(Str::DirFR);
    case Dir::L: return Tr(Str::DirL);
    case Dir::R: return Tr(Str::DirR);
    case Dir::B: return Tr(Str::DirB);
    case Dir::BL: return Tr(Str::DirBL);
    case Dir::BR: return Tr(Str::DirBR);
    default: return Tr(Str::DirNone);
    }
}

// Index of a language code, or -1.
inline int Find(const std::string& code) {
    for (int i = 0; i < kCount; ++i) if (code == kCodes[i]) return i;
    return -1;
}

} // namespace Lang
