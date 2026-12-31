#pragma once
// Guarded access to Unreal's own reflection data, for what the SDK does not expose. Game thread only.
#include <windows.h>

#include "bakkesmod/plugin/bakkesmodplugin.h"

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <utility>

namespace Reflect {

// Unreal object layout, 64-bit Rocket League.
inline constexpr uintptr_t kIndex = 0x38, kName = 0x48, kClass = 0x50, kNext = 0x60, kSuper = 0x80, kChildren = 0x88, kOffset = 0x98, kMask = 0xC8;

inline bool Peek(uintptr_t at, void* out, size_t n) {
    if (at < 0x10000) return false;
    __try { std::memcpy(out, reinterpret_cast<const void*>(at), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

template <class T> T At(uintptr_t at) { T v{}; Peek(at, &v, sizeof(v)); return v; }

template <class T> bool Poke(uintptr_t at, T value) {
    __try { *reinterpret_cast<T*>(at) = value; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

struct Array { uintptr_t data = 0; int count = 0, max = 0; };

inline int NameOf(uintptr_t object) { return At<int>(object + kName); }

// Names are compared as text: the game can hold the same name under several numbers, and GetFNameIndexByString
// returns the latest one, not always the one in use.
inline bool IsNamed(GameWrapper& game, uintptr_t object, const std::string& name) {
    const int index = object ? NameOf(object) : 0;
    return index > 0 && index < 5000000 && game.GetFNameByIndex(index) == name;
}

inline bool IsClass(GameWrapper& game, uintptr_t object, const std::string& name) { return IsNamed(game, At<uintptr_t>(object + kClass), name); }

// A property, looked up in the object's class and its parents. 0 if there is none.
inline uintptr_t Property(GameWrapper& game, uintptr_t object, const std::string& name) {
    static std::map<std::pair<uintptr_t, std::string>, uintptr_t> known; // looking one up is slow
    const auto [it, added] = known.try_emplace({ At<uintptr_t>(object + kClass), name }, uintptr_t{});
    if (!added) return it->second;
    int guard = 0;
    for (uintptr_t c = At<uintptr_t>(object + kClass); c && guard < 50000; c = At<uintptr_t>(c + kSuper))
        for (uintptr_t m = At<uintptr_t>(c + kChildren); m && ++guard < 50000; m = At<uintptr_t>(m + kNext))
            if (IsNamed(game, m, name)) {
                const int offset = At<int>(m + kOffset);
                return it->second = offset > 0 && offset < 0x4000 ? m : 0;
            }
    return 0;
}

inline int PropertyOffset(GameWrapper& game, uintptr_t object, const std::string& name) {
    const uintptr_t p = Property(game, object, name);
    return p ? At<int>(p + kOffset) : 0;
}

// Sets a yes or no property. True: it had the other value.
inline bool SetFlag(GameWrapper& game, uintptr_t object, const std::string& name, bool on) {
    const uintptr_t p = Property(game, object, name);
    if (!p || !IsClass(game, p, "BoolProperty")) return false;
    const uint32_t mask = At<uint32_t>(p + kMask);
    const uintptr_t at = object + At<int>(p + kOffset);
    uint32_t bits = 0;
    if (!mask || (mask & (mask - 1)) || !Peek(at, &bits, sizeof(bits)) || ((bits & mask) != 0) == on) return false;
    return Poke(at, on ? bits | mask : bits & ~mask);
}

} // namespace Reflect
