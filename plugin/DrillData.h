#pragma once

#include "Text.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace TitanTrainerData {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

// One dash of the sequence: when it happens in the demo, stick direction, and how to do it.
struct DrillStep {
    float time = 0.0f;
    std::string label;
    std::string hint;
    std::string action; // "jump", "lean", "steer", "dash", "info"
    std::string dir;    // dash direction code: F, FL, FR, L, R, B, BL, BR
};

struct DrillFrame {
    float t = 0.0f;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float pitch = 0.0f, yaw = 0.0f, roll = 0.0f; // radians, Unreal convention (pitch > 0 nose up, roll > 0 right side down)
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    float throttle = 0.0f;
    float stickX = 0.0f; // +1 right
    float stickY = 0.0f; // +1 up
    bool jump = false;
    bool boosting = false;
    bool handbrake = false;
    int contacts = 0;
};

struct Drill {
    std::string id;
    std::string name;
    std::string kind;        // "lesson" (recorded in game, playable) or "titan" (replay clip)
    std::string summary;
    std::string pack;        // group in the menu: "titan_dash" for lessons and "titan_replays" for clips when missing
    int preview = 0;         // moving picture of a built-in one (Preview.h)
    std::string sourceReplay;
    float duration = 0.0f;
    float goalSpeed = 0.0f;
    float leanMin = 25.0f, leanMax = 28.0f; // roll at the first landing that lets the chain go on, degrees
    float turn = 0.0f;       // turning lesson: degrees the nose must turn to clear it (0: none asked)
    bool mirrored = false;
    bool community = false;  // made from clips shared by players
    std::vector<DrillStep> steps;
    std::vector<DrillFrame> frames;

    bool isLesson() const { return kind == "lesson"; }
    std::vector<const DrillStep*> dashes() const {
        std::vector<const DrillStep*> out;
        for (const auto& s : steps) if (s.action == "dash") out.push_back(&s);
        return out;
    }
};

namespace MiniJson {

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;

    const Value* find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    std::string asString(const std::string& fallback = "") const {
        return type == Type::String ? s : fallback;
    }

    float asFloat(float fallback = 0.0f) const {
        return type == Type::Number ? static_cast<float>(n) : fallback;
    }

    int asInt(int fallback = 0) const {
        return type == Type::Number ? static_cast<int>(std::lround(n)) : fallback;
    }

    bool asBool(bool fallback = false) const {
        return type == Type::Bool ? b : fallback;
    }
};

class Parser {
public:
    explicit Parser(const std::string& input) : src_(input), pos_(0) {}

    bool parse(Value& out) {
        skipWs();
        return parseValue(out);
    }

private:
    const std::string& src_;
    size_t pos_;

    void skipWs() {
        while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) {
            ++pos_;
        }
    }

    char peek() const { return pos_ < src_.size() ? src_[pos_] : '\0'; }
    char get() { return pos_ < src_.size() ? src_[pos_++] : '\0'; }

    bool parseValue(Value& out) {
        skipWs();
        char c = peek();
        if (c == '{') return parseObject(out);
        if (c == '[') return parseArray(out);
        if (c == '"') {
            out.type = Value::Type::String;
            return parseString(out.s);
        }
        if (c == 't' && src_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.type = Value::Type::Bool;
            out.b = true;
            return true;
        }
        if (c == 'f' && src_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.type = Value::Type::Bool;
            out.b = false;
            return true;
        }
        if (c == 'n' && src_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.type = Value::Type::Null;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parseNumber(out);
        }
        return false;
    }

    bool hex4(uint32_t& code) {
        if (pos_ + 4 > src_.size()) return false;
        code = 0;
        for (int i = 0; i < 4; ++i) {
            const unsigned char c = static_cast<unsigned char>(src_[pos_++]);
            if (!std::isxdigit(c)) return false;
            code = code * 16 + (std::isdigit(c) ? c - '0' : std::tolower(c) - 'a' + 10);
        }
        return true;
    }

    bool parseString(std::string& out) {
        if (get() != '"') return false;
        out.clear();
        while (pos_ < src_.size()) {
            char c = get();
            if (c == '"') return true;
            if (c == '\\' && pos_ < src_.size()) {
                char esc = get();
                switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t code = 0, low = 0;
                    if (!hex4(code)) return false;
                    if (code >= 0xD800 && code < 0xDC00) { // the first half of a character: the other must follow
                        if (src_.compare(pos_, 2, "\\u") == 0) { pos_ += 2; if (!hex4(low)) return false; }
                        code = low >= 0xDC00 && low < 0xE000 ? 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00) : '?';
                    } else if (code == 0 || (code >= 0xDC00 && code < 0xE000)) code = '?';
                    Text::Append(out, code);
                    break;
                }
                default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(Value& out) {
        const char* start = src_.c_str() + pos_;
        char* end = nullptr;
        out.n = std::strtod(start, &end);
        if (end == start) return false;
        out.type = Value::Type::Number;
        pos_ = static_cast<size_t>(end - src_.c_str());
        return true;
    }

    bool parseArray(Value& out) {
        if (get() != '[') return false;
        out.type = Value::Type::Array;
        out.arr.clear();
        skipWs();
        if (peek() == ']') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            Value elem;
            if (!parseValue(elem)) return false;
            out.arr.push_back(std::move(elem));
            skipWs();
            char c = get();
            if (c == ']') return true;
            if (c != ',') return false;
        }
        return false;
    }

    bool parseObject(Value& out) {
        if (get() != '{') return false;
        out.type = Value::Type::Object;
        out.obj.clear();
        skipWs();
        if (peek() == '}') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (get() != ':') return false;
            Value val;
            if (!parseValue(val)) return false;
            out.obj.emplace_back(std::move(key), std::move(val));
            skipWs();
            char c = get();
            if (c == '}') return true;
            if (c != ',') return false;
        }
        return false;
    }
};

} // namespace MiniJson

// Frame columns, in file order. Frames are stored as plain arrays to keep files small.
constexpr size_t kFrameColumns = 17;

inline bool LoadDrill(const std::string& content, Drill& out, std::string& error) {
    MiniJson::Value root;
    MiniJson::Parser parser(content);
    if (!parser.parse(root) || root.type != MiniJson::Value::Type::Object) { error = "invalid JSON"; return false; }

    const auto* ver = root.find("schema_version");
    if (!ver || ver->asInt() != 2) { error = "old format (schema_version 2 required)"; return false; }

    const auto* frames = root.find("frames");
    if (!frames || frames->type != MiniJson::Value::Type::Array || frames->arr.size() < 2) { error = "no frames"; return false; }

    Drill d;
    if (const auto* v = root.find("id")) d.id = v->asString();
    if (const auto* v = root.find("name")) d.name = v->asString(d.id);
    if (const auto* v = root.find("kind")) d.kind = v->asString("titan");
    if (const auto* v = root.find("summary")) d.summary = v->asString();
    if (const auto* v = root.find("source_replay")) d.sourceReplay = v->asString();
    if (const auto* v = root.find("goal_speed")) d.goalSpeed = v->asFloat();
    if (const auto* v = root.find("lean"); v && v->arr.size() == 2) { d.leanMin = v->arr[0].asFloat(); d.leanMax = v->arr[1].asFloat(); }
    if (const auto* v = root.find("community")) d.community = v->asString() == "yes";
    if (const auto* v = root.find("pack")) d.pack = v->asString();
    if (d.pack.empty()) d.pack = d.isLesson() ? "titan_dash" : "titan_replays";
    if (const auto* v = root.find("turn")) d.turn = v->asFloat();

    if (const auto* steps = root.find("steps")) {
        for (const auto& s : steps->arr) {
            DrillStep st;
            if (const auto* v = s.find("time")) st.time = v->asFloat();
            if (const auto* v = s.find("label")) st.label = v->asString();
            if (const auto* v = s.find("hint")) st.hint = v->asString();
            if (const auto* v = s.find("action")) st.action = v->asString();
            if (const auto* v = s.find("dir")) st.dir = v->asString();
            d.steps.push_back(std::move(st));
        }
    }

    if (d.isLesson() && d.dashes().empty()) { error = "no dashes"; return false; }

    d.frames.reserve(frames->arr.size());
    float lastT = -1.0f;
    for (const auto& fn : frames->arr) {
        if (fn.arr.size() != kFrameColumns) { error = "bad frame width"; return false; }
        float c[kFrameColumns];
        for (size_t i = 0; i < kFrameColumns; ++i) {
            c[i] = fn.arr[i].asFloat();
            if (!std::isfinite(c[i])) { error = "non-finite value"; return false; }
        }
        if (c[0] <= lastT) { error = "frames not in time order"; return false; }
        lastT = c[0];
        DrillFrame f;
        f.t = c[0]; f.x = c[1]; f.y = c[2]; f.z = c[3];
        f.pitch = c[4]; f.yaw = c[5]; f.roll = c[6];
        f.vx = c[7]; f.vy = c[8]; f.vz = c[9];
        f.throttle = c[10]; f.stickX = c[11]; f.stickY = c[12];
        f.jump = c[13] > 0.5f; f.boosting = c[14] > 0.5f; f.handbrake = c[15] > 0.5f;
        f.contacts = static_cast<int>(c[16]);
        d.frames.push_back(f);
    }
    d.duration = d.frames.back().t;
    out = std::move(d);
    return true;
}

// Left/right mirror of a lesson. Lessons start facing +Y at x = 0.
inline Drill MirrorDrill(const Drill& src) {
    constexpr float PI = 3.14159265358979f;
    Drill d = src;
    d.mirrored = !src.mirrored;
    for (auto& f : d.frames) {
        f.x = -f.x; f.vx = -f.vx;
        f.yaw = PI - f.yaw; f.roll = -f.roll; f.stickX = -f.stickX;
    }
    for (auto& s : d.steps) {
        for (auto& c : s.dir) c = c == 'L' ? 'R' : c == 'R' ? 'L' : c;
        for (auto* text : { &s.label, &s.hint }) {
            std::string r;
            for (size_t i = 0; i < text->size();) {
                if (text->compare(i, 5, "RIGHT") == 0) { r += "LEFT"; i += 5; }
                else if (text->compare(i, 4, "LEFT") == 0) { r += "RIGHT"; i += 4; }
                else r += (*text)[i++];
            }
            *text = r;
        }
    }
    return d;
}

inline DrillFrame SampleDrillFrame(const Drill& drill, float t) {
    if (drill.frames.empty()) return DrillFrame{};
    if (t <= drill.frames.front().t) return drill.frames.front();
    if (t >= drill.frames.back().t) return drill.frames.back();
    auto it = std::lower_bound(drill.frames.begin(), drill.frames.end(), t,
                               [](const DrillFrame& f, float time) { return f.t < time; });
    if (it == drill.frames.begin()) return *it;
    const DrillFrame& b = *it;
    const DrillFrame& a = *(it - 1);
    const float k = std::clamp((t - a.t) / std::max(b.t - a.t, 1e-5f), 0.0f, 1.0f);
    auto lerp = [k](float u, float v) { return u + (v - u) * k; };
    auto lerpAngle = [k](float u, float v) {
        return u + std::remainder(v - u, 2.0f * 3.14159265358979f) * k;
    };
    DrillFrame o = k < 0.5f ? a : b; // buttons, stick and contacts are not blended
    o.t = t;
    o.x = lerp(a.x, b.x); o.y = lerp(a.y, b.y); o.z = lerp(a.z, b.z);
    o.pitch = lerpAngle(a.pitch, b.pitch); o.yaw = lerpAngle(a.yaw, b.yaw); o.roll = lerpAngle(a.roll, b.roll);
    o.vx = lerp(a.vx, b.vx); o.vy = lerp(a.vy, b.vy); o.vz = lerp(a.vz, b.vz);
    return o;
}

inline bool LoadDrillFromFile(const std::filesystem::path& path, Drill& out, std::string& error) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) { error = "cannot open file"; return false; }
    std::stringstream ss;
    ss << ifs.rdbuf();
    return LoadDrill(ss.str(), out, error);
}

} // namespace TitanTrainerData
