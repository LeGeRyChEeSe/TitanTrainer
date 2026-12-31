#pragma once
// Text written by somebody else (a name typed by a player, a file found on the web): kept as plain text that can be
// shown on one line. Nothing is ever run from it.

#include <cstdint>
#include <filesystem>
#include <string>

namespace Text {

// Paths as UTF-8 text and back: path::string() throws on what the Windows code page does not have.
inline std::string Utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}
inline std::filesystem::path Path(const std::string& t) { return std::filesystem::path(std::u8string(t.begin(), t.end())); }

inline void Append(std::string& out, uint32_t c) {
    if (c < 0x80) out += static_cast<char>(c);
    else if (c < 0x800) { out += static_cast<char>(0xC0 | (c >> 6)); out += static_cast<char>(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { out += static_cast<char>(0xE0 | (c >> 12)); out += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); out += static_cast<char>(0x80 | (c & 0x3F)); }
    else { out += static_cast<char>(0xF0 | (c >> 18)); out += static_cast<char>(0x80 | ((c >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); out += static_cast<char>(0x80 | (c & 0x3F)); }
}

// The next character of a UTF-8 text, 0 when it is not valid (one byte is then skipped).
inline uint32_t Next(const std::string& t, size_t& i) {
    const unsigned char a = static_cast<unsigned char>(t[i++]);
    if (a < 0x80) return a;
    const int more = a >= 0xF0 && a < 0xF5 ? 3 : a >= 0xE0 && a < 0xF0 ? 2 : a >= 0xC2 && a < 0xE0 ? 1 : 0;
    if (!more || i + more > t.size()) return 0;
    uint32_t c = a & (0x3F >> more);
    for (int k = 0; k < more; ++k) {
        const unsigned char b = static_cast<unsigned char>(t[i + k]);
        if ((b & 0xC0) != 0x80) return 0;
        c = c << 6 | (b & 0x3F);
    }
    if ((more == 2 && c < 0x800) || (more == 3 && (c < 0x10000 || c > 0x10FFFF)) || (c >= 0xD800 && c < 0xE000)) return 0;
    i += more;
    return c;
}

// Without control characters, line breaks, or the invisible ones that hide or turn text around; no longer than most
// characters. latin: only what the fonts of the plugin can draw, the usual typographic signs become plain ones.
inline std::string Clean(const std::string& t, int most, bool latin = false) {
    std::string out;
    int n = 0;
    for (size_t i = 0; i < t.size() && n < most;) {
        uint32_t c = Next(t, i);
        if (c == '\t' || c == '\n' || c == '\r' || c == 0x2028 || c == 0x2029) c = ' ';
        const bool hidden = c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0xAD || c == 0x61C || c == 0x180E || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) ||
                            (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF || (c >= 0xFFF0 && c <= 0xFFFF) || c >= 0xE0000;
        if (hidden || (c == ' ' && (out.empty() || out.back() == ' '))) continue;
        if (latin && c > 0xFF) {
            const char* plain = c == 0x2018 || c == 0x2019 ? "'" : c == 0x201C || c == 0x201D ? "\"" : c == 0x2013 || c == 0x2014 ? "-" : c == 0x2026 ? "..." : c == 0x2022 ? "-" : c == 0x152 ? "OE" : c == 0x153 ? "oe" : c == 0x202F ? " " : "?";
            out += plain;
        } else Append(out, c);
        ++n;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

} // namespace Text
