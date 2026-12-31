#pragma once
// "What's next?" is written on the website (docs/roadmap.json) and read from there, so it changes for everybody without
// a new version of the plugin. The last one read is kept on the disk, for when there is no connection.

#include "Lang.h"

#include <string>
#include <vector>

struct Roadmap {
    struct Line { std::string text[Lang::kCount]; const std::string& now() const { const std::string& t = text[Lang::current]; return t.empty() ? text[0] : t; } }; // English when not translated
    std::string updated; // 2026-12-31
    Line intro;
    std::vector<Line> items;
    std::string mark;    // changes with the content
};

// Never trusts the text. False when it is not a roadmap.
bool ReadRoadmap(const std::string& json, Roadmap& out);
