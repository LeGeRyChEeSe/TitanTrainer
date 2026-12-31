#pragma once
// The versions told about in the "What's new" window, the latest first. scripts/package.ps1 refuses to make a release
// whose version and date are not the first ones here.
#include "Lang.h"

struct NewsOf { const char* version; const char* date; Lang::Str text; };
inline constexpr NewsOf kNews[] = {
    { "1.3.1", "2026-12-31", Lang::Str::News131 },
    { "1.3.0", "2026-12-31", Lang::Str::News130 },
    { "1.2.1", "2026-12-31", Lang::Str::News121 },
    { "1.2.0", "2026-12-30", Lang::Str::News120 },
};
