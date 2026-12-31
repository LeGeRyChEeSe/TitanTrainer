#pragma once
// A mechanic recorded in Free Play: everything the player pressed and everything that moved, 120 times a second.
// File: "TTR1", the length of the header (4 bytes, little endian), the header (JSON), then one stream per column.
// Column: 1 byte for how many times the values were differenced (0 to 2), then zigzag varints; a 0 is followed by the
// number of other zeros after it. The header names the columns and their step, so a reader needs nothing else.
// The same in Python: tools/recordings/ttr.py. No game here: tested by tools/recordings/test.py.

#include "DrillData.h"
#include "Text.h"

#include <array>
#include <cstdint>
#include <cstdio>

namespace Rec {

// ---- Durations, in seconds: everything else follows them ----
// kShareSeconds is also in tools/recordings/ttr.py (SHARE_SECONDS), used by the server: change both, then the server first.
constexpr int kShareSeconds = 30;       // the longest clip that can be shared
constexpr int kMaxSeconds = 3600;       // the longest recording: then it goes on in another file
constexpr float kShortestSeconds = 0.5f; // of a recording or a clip
constexpr int kNameLetters = 60;        // of the name, also what the server takes
constexpr int kKeptSeconds = 15;        // always remembered, for a mechanic nobody expected
constexpr int kJournalSeconds = 5;      // what a crash of the game can lose
constexpr int kZoomSeconds = 2 * kShareSeconds; // a longer recording gets a second bar, zoomed on this much

enum Col {
    X, Y, Z, Pitch, Yaw, Roll, VX, VY, VZ, AX, AY, AZ,
    BallX, BallY, BallZ, BallPitch, BallYaw, BallRoll, BallVX, BallVY, BallVZ, BallAX, BallAY, BallAZ,
    Throttle, Steer, InPitch, InYaw, InRoll, DodgeForward, DodgeSide, Buttons, Boost, State, Contacts, kCols
};
struct ColInfo { const char* id; float step; };
constexpr ColInfo kColInfo[] = {
    { "x", .01f }, { "y", .01f }, { "z", .01f }, { "pitch", 1 }, { "yaw", 1 }, { "roll", 1 }, { "vx", .01f }, { "vy", .01f }, { "vz", .01f }, { "ax", .0001f }, { "ay", .0001f }, { "az", .0001f },
    { "ball_x", .01f }, { "ball_y", .01f }, { "ball_z", .01f }, { "ball_pitch", 1 }, { "ball_yaw", 1 }, { "ball_roll", 1 }, { "ball_vx", .01f }, { "ball_vy", .01f }, { "ball_vz", .01f }, { "ball_ax", .0001f }, { "ball_ay", .0001f }, { "ball_az", .0001f },
    { "throttle", .001f }, { "steer", .001f }, { "in_pitch", .001f }, { "in_yaw", .001f }, { "in_roll", .001f }, { "dodge_forward", .001f }, { "dodge_side", .001f }, { "buttons", 1 }, { "boost", .001f }, { "state", 1 }, { "contacts", 1 },
};
static_assert(std::size(kColInfo) == kCols);

enum Button { Jump = 1, Handbrake = 2, ActivateBoost = 4, HoldingBoost = 8, Jumped = 16 };
enum StateBit { OnGround = 1, HasJumped = 2, DoubleJumped = 4, Dodging = 8, NewCar = 16, NoBall = 32, BallCam = 64, CarCam = 128 }; // NewCar: reset by the player on this tick. Neither camera: recorded before they were

constexpr int kRate = 120, kMaxTicks = kRate * kMaxSeconds, kShareTicks = kRate * kShareSeconds, kShortest = static_cast<int>(kRate * kShortestSeconds);
constexpr size_t kMaxFile = 32 << 20, kMaxHeader = 16384;

struct Sample {
    std::array<int32_t, kCols> v{};
    float get(Col c) const { return v[c] * kColInfo[c].step; }
    void set(Col c, float value) {
        if (!std::isfinite(value)) value = 0;
        v[c] = static_cast<int32_t>(std::lround(std::clamp(static_cast<double>(value) / kColInfo[c].step, -2e9, 2e9)));
    }
};

struct Take {
    std::string name, map, created; // created: local date and time, only for the player's own list
    std::string plugin, game, device; // device: "controller" or "keyboard"
    int body = 0;
    float deadzone = 0, dodgeDeadzone = 0, steering = 0, airSteering = 0;
    int from = 0, to = 0; // the part that counts: from included, to excluded
    bool clip = false;    // cut by the player out of a recording
    std::vector<Sample> samples;
    float seconds() const { return static_cast<float>(to - from) / kRate; }
};

namespace detail {

inline void Varint(std::string& out, uint64_t v) {
    for (; v > 127; v >>= 7) out += static_cast<char>(v | 128);
    out += static_cast<char>(v);
}

inline std::string Column(const std::vector<Sample>& s, int c) {
    std::string best;
    std::vector<int64_t> d(s.size());
    for (size_t i = 0; i < s.size(); ++i) d[i] = s[i].v[c];
    for (int order = 0; order < 3; ++order) {
        if (order) for (size_t i = d.size(); i-- > 1;) d[i] -= d[i - 1];
        std::string out(1, static_cast<char>(order));
        for (size_t i = 0; i < d.size();) {
            Varint(out, (static_cast<uint64_t>(d[i]) << 1) ^ static_cast<uint64_t>(d[i] >> 63));
            if (d[i++]) continue;
            size_t run = 0;
            while (i < d.size() && !d[i]) { ++i; ++run; }
            Varint(out, run);
        }
        if (!order || out.size() < best.size()) best = std::move(out);
    }
    return best;
}

struct Reader {
    const std::string& s;
    size_t at;
    bool varint(uint64_t& v) {
        v = 0;
        for (int shift = 0; shift < 63 && at < s.size(); shift += 7) {
            const unsigned char c = static_cast<unsigned char>(s[at++]);
            v |= static_cast<uint64_t>(c & 127) << shift;
            if (c < 128) return true;
        }
        return false;
    }
};

inline std::string Quote(const std::string& t) {
    std::string out = "\"";
    for (char c : t) {
        if (c == '"' || c == '\\') out += '\\';
        out += static_cast<unsigned char>(c) < 32 ? ' ' : c;
    }
    return out + "\"";
}

} // namespace detail

inline std::string Encode(const Take& t) {
    std::string h = "{\"format\":1,\"rate\":" + std::to_string(kRate) + ",\"count\":" + std::to_string(t.samples.size()) + ",\"from\":" + std::to_string(t.from) + ",\"to\":" + std::to_string(t.to);
    for (const auto& [k, v] : { std::pair<const char*, const std::string*>{ "name", &t.name }, { "map", &t.map }, { "created", &t.created }, { "plugin", &t.plugin }, { "game", &t.game }, { "device", &t.device } })
        h += std::string(",\"") + k + "\":" + detail::Quote(*v);
    if (t.clip) h += ",\"clip\":1";
    char num[160];
    std::snprintf(num, sizeof(num), ",\"body\":%d,\"deadzone\":%.3f,\"dodge_deadzone\":%.3f,\"steering\":%.3f,\"air_steering\":%.3f,\"columns\":[", t.body, t.deadzone, t.dodgeDeadzone, t.steering, t.airSteering);
    h += num;
    for (int c = 0; c < kCols; ++c) {
        std::snprintf(num, sizeof(num), "%s[\"%s\",%g]", c ? "," : "", kColInfo[c].id, kColInfo[c].step);
        h += num;
    }
    h += "]}";
    std::string out = "TTR1";
    for (int i = 0; i < 4; ++i) out += static_cast<char>(h.size() >> (8 * i));
    out += h;
    for (int c = 0; c < kCols; ++c) out += detail::Column(t.samples, c);
    return out;
}

// headerOnly: for the list, without the samples. Never trusts the file: it can come from somebody else.
inline bool Decode(const std::string& file, Take& out, bool headerOnly = false) {
    using TitanTrainerData::MiniJson::Value;
    if (file.size() < 8 || file.size() > kMaxFile || file.compare(0, 4, "TTR1") != 0) return false;
    size_t len = 0;
    for (int i = 0; i < 4; ++i) len |= static_cast<size_t>(static_cast<unsigned char>(file[4 + i])) << (8 * i);
    if (len > kMaxHeader || 8 + len > file.size()) return false;
    const std::string text = file.substr(8, len);
    if (std::count(text.begin(), text.end(), '[') + std::count(text.begin(), text.end(), '{') > 200) return false; // nothing nested deeply
    Value root;
    if (!TitanTrainerData::MiniJson::Parser(text).parse(root) || root.type != Value::Type::Object) return false;
    auto integer = [&](const char* k) { const Value* v = root.find(k); return v && v->type == Value::Type::Number && std::fabs(v->n) < 1e6 ? static_cast<int>(v->n) : -1; };
    auto number = [&](const char* k) { const Value* v = root.find(k); return v && std::isfinite(v->n) ? static_cast<float>(v->n) : 0.0f; };
    Take t;
    const int count = integer("count");
    t.from = integer("from");
    t.to = integer("to");
    if (integer("format") != 1 || integer("rate") != kRate || count < 2 || count > kMaxTicks || t.from < 0 || t.to <= t.from || t.to > count) return false;
    const Value* cols = root.find("columns");
    if (!cols || cols->arr.size() != kCols) return false;
    for (int c = 0; c < kCols; ++c) if (cols->arr[c].arr.size() != 2 || cols->arr[c].arr[0].s != kColInfo[c].id || std::fabs(cols->arr[c].arr[1].n - kColInfo[c].step) > 1e-6) return false;
    for (const auto& [k, v] : { std::pair<const char*, std::string*>{ "name", &t.name }, { "map", &t.map }, { "created", &t.created }, { "plugin", &t.plugin }, { "game", &t.game }, { "device", &t.device } })
        if (const Value* s = root.find(k)) *v = Text::Clean(s->asString(), v == &t.name ? kNameLetters : 200); // shown, and maybe written by somebody else
    t.body = integer("body");
    t.clip = integer("clip") == 1;
    t.deadzone = number("deadzone"); t.dodgeDeadzone = number("dodge_deadzone"); t.steering = number("steering"); t.airSteering = number("air_steering");
    if (!headerOnly) {
        t.samples.resize(count);
        detail::Reader in{ file, 8 + len };
        for (int c = 0; c < kCols; ++c) {
            if (in.at >= file.size()) return false;
            const int order = static_cast<unsigned char>(file[in.at++]);
            if (order > 2) return false;
            int64_t sum[2] = {};
            uint64_t zeros = 0;
            for (int i = 0; i < count; ++i) {
                int64_t d = 0;
                if (zeros) --zeros;
                else {
                    uint64_t raw;
                    if (!in.varint(raw)) return false;
                    d = static_cast<int64_t>(raw >> 1) ^ -static_cast<int64_t>(raw & 1);
                    if (!d && (!in.varint(zeros) || zeros > static_cast<uint64_t>(count - i - 1))) return false;
                }
                if (d > (int64_t(1) << 36) || d < -(int64_t(1) << 36)) return false;
                // The first value was never differenced, the second only once: starting from 0 comes to the same.
                for (int o = order; o-- > 0;) d = sum[o] += d;
                if (d > INT32_MAX || d < INT32_MIN) return false;
                t.samples[i].v[c] = static_cast<int32_t>(d);
            }
        }
        if (in.at != file.size()) return false;
    }
    out = std::move(t);
    return true;
}

// The car or the ball was put somewhere else between two samples: a reset. At full speed they move 20 and 50 units.
inline bool Reset(const Sample& a, const Sample& b) {
    auto jumped = [&](int at) {
        double d = 0;
        for (int i = at; i < at + 3; ++i) { const double k = (static_cast<double>(b.v[i]) - a.v[i]) * kColInfo[i].step; d += k * k; }
        return d > 200.0 * 200.0;
    };
    return (b.v[State] & NewCar) || jumped(X) || (!((a.v[State] | b.v[State]) & NoBall) && jumped(BallX));
}

// Where each try starts: the player resets, and goes again.
inline std::vector<int> Tries(const std::vector<Sample>& s) {
    std::vector<int> out{ 0 };
    for (int i = 1; i < static_cast<int>(s.size()); ++i) {
        if (!Reset(s[i - 1], s[i])) continue;
        if (i - out.back() < kRate / 2) out.back() = i; // the car and the ball do not always move on the same tick
        else out.push_back(i);
    }
    return out;
}

// The chosen part, from included and to excluded, never longer than what can be shared. The start goes anywhere: the
// end only moves when it is before it or too far. The end pulls the start along, always at the longest distance.
inline void SetStart(int tick, int count, int& from, int& to) {
    from = std::clamp(tick, 0, std::max(0, count - kShortest));
    if (to < from + kShortest || to > from + kShareTicks) to = std::min(count, from + kShareTicks);
}
inline void SetEnd(int tick, int count, int& from, int& to) {
    to = std::clamp(tick, std::min(count, kShortest), count);
    if (from > to - kShortest || from < to - kShareTicks) from = std::max(0, to - kShareTicks);
}

// Between two samples, for slow motion. Buttons and states are those of the first one.
inline Sample Blend(const Sample& a, const Sample& b, float k) {
    Sample s = a;
    const float dx = b.get(X) - a.get(X), dy = b.get(Y) - a.get(Y), dz = b.get(Z) - a.get(Z);
    if (k <= 0 || dx * dx + dy * dy + dz * dz > 200.0f * 200.0f) return s; // put somewhere else: nothing in between
    for (int c = X; c <= BallAZ; ++c) {
        const bool angle = (c >= Pitch && c <= Roll) || (c >= BallPitch && c <= BallRoll);
        const double d = static_cast<double>(b.v[c]) - a.v[c];
        s.v[c] = a.v[c] + static_cast<int32_t>(std::lround((angle ? std::remainder(d, 65536.0) : d) * k));
    }
    return s;
}

} // namespace Rec
