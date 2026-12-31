#include "DrillData.h"
#include "Roadmap.h"
#include "Text.h"

#include <algorithm>

namespace {
constexpr size_t kMostBytes = 64 * 1024, kMostLines = 30;
constexpr int kMostLetters = 400;
}

bool ReadRoadmap(const std::string& json, Roadmap& out) {
    using TitanTrainerData::MiniJson::Value;
    if (json.size() > kMostBytes || std::count(json.begin(), json.end(), '[') + std::count(json.begin(), json.end(), '{') > 100) return false; // nothing nested deeply
    Value root;
    const std::string text = json.compare(0, 3, "\xEF\xBB\xBF") == 0 ? json.substr(3) : json; // the mark some editors add
    if (!TitanTrainerData::MiniJson::Parser(text).parse(root) || root.type != Value::Type::Object) return false;
    auto line = [](const Value& v) {
        Roadmap::Line l;
        for (int i = 0; i < Lang::kCount; ++i) if (const Value* t = v.find(Lang::kCodes[i])) l.text[i] = Text::Clean(t->asString(), kMostLetters, true);
        return l;
    };
    Roadmap r;
    if (const Value* v = root.find("updated")) r.updated = Text::Clean(v->asString(), 10, true);
    if (const Value* v = root.find("intro")) r.intro = line(*v);
    const Value* items = root.find("items");
    if (!items || items->type != Value::Type::Array) return false;
    for (const Value& v : items->arr) if (Roadmap::Line l = line(v); !l.text[0].empty() && r.items.size() < kMostLines) r.items.push_back(std::move(l));
    if (r.items.empty()) return false;
    uint64_t h = 14695981039346656037ull;
    auto add = [&h](const std::string& t) { for (unsigned char c : t + '\n') h = (h ^ c) * 1099511628211ull; };
    add(r.updated);
    for (const std::string& t : r.intro.text) add(t);
    for (const Roadmap::Line& l : r.items) for (const std::string& t : l.text) add(t);
    char mark[20];
    std::snprintf(mark, sizeof(mark), "%016llx", static_cast<unsigned long long>(h));
    r.mark = mark;
    out = std::move(r);
    return true;
}
