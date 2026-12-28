#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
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

struct DrillStep {
    float time = 0.0f;
    std::string label;
    std::string hint;
    std::string action;
};

struct DrillFrame {
    float t = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float pitch = 0.0f;
    float yaw = 0.0f;
    float roll = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
    int boost = 33;
    float throttle = 0.0f;
    float steer = 0.0f;
    bool jump = false;
    bool boosting = false;
    bool handbrake = false;
};

struct Drill {
    int schemaVersion = 1;
    std::string id;
    std::string name;
    std::string category;
    std::string difficulty;
    std::string sourceReplay;
    std::string targetPlayer;
    float duration = 0.0f;
    int fps = 60;
    Vec3 ballStart{ 0.0f, 0.0f, 92.75f };
    std::vector<DrillStep> steps;
    std::vector<DrillFrame> frames;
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

inline bool LoadDrillFromFile(const std::string& path, Drill& out) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;
    std::stringstream ss;
    ss << ifs.rdbuf();
    std::string content = ss.str();

    MiniJson::Value root;
    MiniJson::Parser parser(content);
    if (!parser.parse(root) || root.type != MiniJson::Value::Type::Object) return false;

    const auto* framesNode = root.find("frames");
    if (!framesNode || framesNode->type != MiniJson::Value::Type::Array || framesNode->arr.empty()) {
        return false;
    }

    Drill d;
    if (const auto* v = root.find("schema_version")) d.schemaVersion = v->asInt(1);
    if (const auto* v = root.find("id")) d.id = v->asString();
    if (const auto* v = root.find("name")) d.name = v->asString(d.id);
    if (const auto* v = root.find("category")) d.category = v->asString("speed");
    if (const auto* v = root.find("difficulty")) d.difficulty = v->asString("medium");
    if (const auto* v = root.find("source_replay")) d.sourceReplay = v->asString();
    if (const auto* v = root.find("target_player")) d.targetPlayer = v->asString("Titan");
    if (const auto* v = root.find("duration")) d.duration = v->asFloat(0.0f);
    if (const auto* v = root.find("fps")) d.fps = v->asInt(60);

    if (const auto* ball = root.find("ball_start")) {
        if (const auto* x = ball->find("x")) d.ballStart.x = x->asFloat(0.0f);
        if (const auto* y = ball->find("y")) d.ballStart.y = y->asFloat(0.0f);
        if (const auto* z = ball->find("z")) d.ballStart.z = z->asFloat(92.75f);
    }

    if (const auto* steps = root.find("steps")) {
        if (steps->type == MiniJson::Value::Type::Array) {
            for (const auto& s : steps->arr) {
                DrillStep st;
                if (const auto* v = s.find("time")) st.time = v->asFloat(0.0f);
                if (const auto* v = s.find("label")) st.label = v->asString();
                if (const auto* v = s.find("hint")) st.hint = v->asString();
                if (const auto* v = s.find("action")) st.action = v->asString();
                d.steps.push_back(std::move(st));
            }
        }
    }

    d.frames.reserve(framesNode->arr.size());
    for (const auto& fn : framesNode->arr) {
        DrillFrame f;
        if (const auto* v = fn.find("t")) f.t = v->asFloat();
        if (const auto* v = fn.find("x")) f.x = v->asFloat();
        if (const auto* v = fn.find("y")) f.y = v->asFloat();
        if (const auto* v = fn.find("z")) f.z = v->asFloat();
        if (const auto* v = fn.find("pitch")) f.pitch = v->asFloat();
        if (const auto* v = fn.find("yaw")) f.yaw = v->asFloat();
        if (const auto* v = fn.find("roll")) f.roll = v->asFloat();
        if (const auto* v = fn.find("vx")) f.vx = v->asFloat();
        if (const auto* v = fn.find("vy")) f.vy = v->asFloat();
        if (const auto* v = fn.find("vz")) f.vz = v->asFloat();
        if (const auto* v = fn.find("boost")) f.boost = v->asInt(0);
        if (const auto* v = fn.find("throttle")) f.throttle = v->asFloat(0.0f);
        if (const auto* v = fn.find("steer")) f.steer = v->asFloat(0.0f);
        if (const auto* v = fn.find("jump")) f.jump = v->asBool(false);
        if (const auto* v = fn.find("boosting")) f.boosting = v->asBool(false);
        if (const auto* v = fn.find("handbrake")) f.handbrake = v->asBool(false);
        d.frames.push_back(f);
    }

    if (d.duration <= 0.0f && !d.frames.empty()) {
        d.duration = d.frames.back().t;
    }

    out = std::move(d);
    return true;
}

inline DrillFrame SampleDrillFrame(const Drill& drill, float t) {
    if (drill.frames.empty()) return DrillFrame{};
    if (t <= drill.frames.front().t) return drill.frames.front();
    if (t >= drill.frames.back().t) return drill.frames.back();

    auto it = std::lower_bound(
        drill.frames.begin(),
        drill.frames.end(),
        t,
        [](const DrillFrame& f, float time) { return f.t < time; }
    );
    if (it == drill.frames.begin()) return *it;
    const DrillFrame& b = *it;
    const DrillFrame& a = *(it - 1);
    float span = std::max(b.t - a.t, 1e-5f);
    float alpha = std::clamp((t - a.t) / span, 0.0f, 1.0f);

    auto lerp = [alpha](float u, float v) { return u + (v - u) * alpha; };
    auto lerpAngle = [alpha](float u, float v) {
        constexpr float PI = 3.14159265358979f;
        float diff = v - u;
        while (diff > PI) diff -= 2.0f * PI;
        while (diff < -PI) diff += 2.0f * PI;
        return u + diff * alpha;
    };

    DrillFrame out;
    out.t = t;
    out.x = lerp(a.x, b.x);
    out.y = lerp(a.y, b.y);
    out.z = lerp(a.z, b.z);
    out.pitch = lerpAngle(a.pitch, b.pitch);
    out.yaw = lerpAngle(a.yaw, b.yaw);
    out.roll = lerpAngle(a.roll, b.roll);
    out.vx = lerp(a.vx, b.vx);
    out.vy = lerp(a.vy, b.vy);
    out.vz = lerp(a.vz, b.vz);
    out.boost = alpha < 0.5f ? a.boost : b.boost;
    out.throttle = lerp(a.throttle, b.throttle);
    out.steer = lerp(a.steer, b.steer);
    out.jump = alpha < 0.5f ? a.jump : b.jump;
    out.boosting = alpha < 0.5f ? a.boosting : b.boosting;
    out.handbrake = alpha < 0.5f ? a.handbrake : b.handbrake;
    return out;
}

} // namespace TitanTrainerData
