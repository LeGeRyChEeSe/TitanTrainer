#pragma once
// Dash detection and coaching. Pure logic (no BakkesMod types) so it can be
// tested offline against real physics logs: see tools/lab/coach_test.cpp.
//
// How ground dashes work, as measured in game and in Titan replays:
//  * a dodge fired while 1-2 wheels touch the turf turns the flip into speed;
//  * when the 3rd wheel touches, the game refreshes jump + dodge;
//  * if the car then rocks back onto 1-2 wheels, the next jump press is a new
//    DODGE, not a jump. That window is where a dash chain lives.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace DashCoach {

constexpr float kTickSec = 1.0f / 120.0f;

enum class Dir { None = 0, F, FL, FR, L, R, B, BL, BR };

inline const char* DirName(Dir d) {
    switch (d) {
    case Dir::F: return "FORWARD";
    case Dir::FL: return "FORWARD-LEFT";
    case Dir::FR: return "FORWARD-RIGHT";
    case Dir::L: return "LEFT";
    case Dir::R: return "RIGHT";
    case Dir::B: return "BACK";
    case Dir::BL: return "BACK-LEFT";
    case Dir::BR: return "BACK-RIGHT";
    default: return "NEUTRAL";
    }
}

inline Dir DirFromCode(const std::string& c) {
    if (c == "F") return Dir::F;
    if (c == "FL") return Dir::FL;
    if (c == "FR") return Dir::FR;
    if (c == "L") return Dir::L;
    if (c == "R") return Dir::R;
    if (c == "B") return Dir::B;
    if (c == "BL") return Dir::BL;
    if (c == "BR") return Dir::BR;
    return Dir::None;
}

// fwd: +1 = stick up. side: +1 = stick right.
inline Dir DirFromStick(float fwd, float side) {
    if (fwd * fwd + side * side < 0.09f) return Dir::None;
    static const Dir ring[8] = { Dir::F, Dir::FR, Dir::R, Dir::BR, Dir::B, Dir::BL, Dir::L, Dir::FL };
    int oct = static_cast<int>(std::lround(std::atan2(side, fwd) / (3.14159265f / 4.0f)));
    return ring[((oct % 8) + 8) % 8];
}

inline void DirVector(Dir d, float& fwd, float& side) {
    fwd = (d == Dir::F || d == Dir::FL || d == Dir::FR) ? 1.0f : (d == Dir::B || d == Dir::BL || d == Dir::BR) ? -1.0f : 0.0f;
    side = (d == Dir::R || d == Dir::FR || d == Dir::BR) ? 1.0f : (d == Dir::L || d == Dir::FL || d == Dir::BL) ? -1.0f : 0.0f;
    float n = std::sqrt(fwd * fwd + side * side);
    if (n > 0.0f) { fwd /= n; side /= n; }
}

// The direction the player meant: a stick up to 35 degrees off still counts as the expected one.
// Measured in game: that far off, the dash still keeps the car upright and its speed.
inline Dir DirMeant(float fwd, float side, Dir expected) {
    const Dir raw = DirFromStick(fwd, side);
    if (raw == Dir::None || expected == Dir::None) return raw;
    float ef = 0.0f, es = 0.0f;
    DirVector(expected, ef, es);
    const float n = std::sqrt(fwd * fwd + side * side);
    return (fwd * ef + side * es) / n >= 0.819f ? expected : raw; // cos 35
}

// One physics tick (120 Hz of game time, whatever the slow-motion factor).
struct Tick {
    int contacts = 4;
    bool onGround = true;
    bool jumped = false;
    bool doubleJumped = false;
    bool dodging = false;
    float pitchDeg = 0.0f;
    float rollDeg = 0.0f; // > 0: right side down
    float z = 17.0f;
    float speed = 0.0f;   // horizontal
    float stickFwd = 0.0f;
    float stickSide = 0.0f;
};

struct Dash {
    Dir dir = Dir::None;
    Dir expected = Dir::None;
    int tick = 0;
    int waitTicks = 0;      // ticks between "dodge ready" and the press
    float pitchDeg = 0.0f;
    float rollDeg = 0.0f;
    float speedBefore = 0.0f;
    float gain = 0.0f;
    bool gainSet = false;
    bool measured = false;
    bool rolledOver = false;
    bool grounded = false;  // wheel contact at the press
    // Sideways dashes mostly redirect the car, so only forward ones have to gain speed.
    bool good() const {
        const bool forward = dir == Dir::F || dir == Dir::FL || dir == Dir::FR;
        return grounded && !rolledOver && (!measured || !forward || gain >= kMinGain || speedBefore + gain >= 2150.0f);
    }
    static constexpr float kMinGain = 100.0f;
};

enum class Fault { None, TooEarly, TooFlat, TooLate, DoubleJump, FlippedOver, WrongDirection, WeakDash };

struct Coach {
    std::vector<Dir> plan;      // expected dodge directions (may be empty)
    std::vector<Dash> dashes;
    Fault fault = Fault::None;
    std::string message;
    int tick = 0;
    int jumps = 0;
    bool ready = false;         // pressing jump now produces a ground dash
    bool cue = false;           // ...and that dash will land on its wheels: this is what the player is told to react to
    int readyTicks = 0;
    bool finished = false;
    float topSpeed = 0.0f;
    float leanPeak = 0.0f;      // largest signed roll reached between the jump and the first dash
    bool pressedBeforeRockBack = false;

    void reset(std::vector<Dir> p) { *this = Coach{}; plan = std::move(p); }

    int goodDashes() const {
        int n = 0;
        for (const auto& d : dashes) {
            if (!d.good()) break;
            if (d.expected != Dir::None && d.dir != d.expected) break;
            ++n;
        }
        return n;
    }
    bool succeeded() const { return !plan.empty() && fault == Fault::None && goodDashes() >= static_cast<int>(plan.size()); }
    Dir nextDir() const { return dashes.size() < plan.size() ? plan[dashes.size()] : Dir::None; }

    void update(const Tick& s) {
        if (finished) return;
        if (tick == 0) prev_ = s;
        ++tick;
        topSpeed = std::max(topSpeed, s.speed);
        measureLast(s);

        const bool newDodge = s.doubleJumped && !prev_.doubleJumped;
        const bool newJump = s.jumped && !prev_.jumped && !newDodge;

        // Pressing again once the chain is complete is not a mistake: the run just ends there.
        const bool complete = !plan.empty() && dashes.size() >= plan.size() && fault == Fault::None;
        if (complete && (newDodge || newJump)) {
            if (std::fabs(s.rollDeg) < 60.0f) { finish(); return; } // tipping over: let the roll-over check decide
        } else if (newDodge) onDodge(s);
        else if (newJump) onJump();

        if (jumps > 0 && dashes.empty() && std::fabs(s.rollDeg) > std::fabs(leanPeak)) leanPeak = s.rollDeg;

        // Ready: airborne-or-tilted state in which the next press is a dodge with wheels on the turf.
        // A wheel still counts just after leaving the ground, so ignore the first ticks of the hop.
        const bool rising = lastJumpTick_ > 0 && tick - lastJumpTick_ < 15 && dashes.empty();
        const bool now = jumps > 0 && !s.onGround && !s.doubleJumped && s.contacts >= 1 && !rising && s.z < 60.0f;
        readyTicks = now ? readyTicks + 1 : 0;
        ready = now;
        cue = ready && dashes.size() < plan.size() && fault == Fault::None && !mustRockBack(nextDir(), s.rollDeg);
        if (now && firstContactTick_ < 0) firstContactTick_ = tick;

        // Landed flat on the first touch: the flip refreshed before any dash was possible.
        if (jumps > 0 && dashes.empty() && fault == Fault::None && tick - lastJumpTick_ > 30 && s.onGround && !prev_.onGround) {
            setFault(firstContactTick_ > 0 && tick - firstContactTick_ > 4 ? Fault::TooLate : Fault::TooFlat);
        }

        if (std::fabs(s.rollDeg) > 100.0f && s.z < 160.0f && !dashes.empty() && fault == Fault::None) {
            dashes.back().rolledOver = true;
            setFault(Fault::FlippedOver);
        }

        groundTicks_ = s.onGround ? groundTicks_ + 1 : 0;
        const bool planDone = !plan.empty() && dashes.size() >= plan.size() && tick - dashes.back().tick > 60; // long enough to see a roll-over
        const bool chainOver = jumps > 0 && groundTicks_ > 36 && tick - lastJumpTick_ > 60;
        if (planDone || chainOver || (fault != Fault::None && tick - faultTick_ > 45) || tick > 120 * 12) finish();
        prev_ = s;
    }

    // Measured in game: a sideways dash after a diagonal one rolls the car over every time, unless the car
    // has first rocked back onto the wheels opposite to the dash (roll of 6 degrees or more).
    bool mustRockBack(Dir next, float rollDeg) const {
        if (dashes.empty() || (next != Dir::L && next != Dir::R)) return false;
        const Dir last = dashes.back().dir;
        if (last != Dir::FL && last != Dir::FR) return false;
        return (next == Dir::L ? rollDeg : -rollDeg) < kRockBackDeg;
    }
    static constexpr float kRockBackDeg = 6.0f;

private:
    Tick prev_;
    int lastJumpTick_ = 0;
    int firstContactTick_ = -1;
    int groundTicks_ = 0;
    int faultTick_ = 0;

    void setFault(Fault f) {
        if (fault != Fault::None) return;
        fault = f;
        faultTick_ = tick;
        switch (f) {
        case Fault::TooEarly: message = "TOO EARLY - wait until a wheel touches the grass"; break;
        case Fault::TooFlat: message = "TOO FLAT - lean about 30 degrees before you land"; break;
        case Fault::TooLate:
            message = dashes.empty() ? "TOO LATE - press jump the moment the first wheel touches"
                                     : "TOO LATE - 3 wheels were down, so you jumped instead of dashing";
            break;
        case Fault::DoubleJump: message = "DOUBLE JUMP - push the stick BEFORE pressing jump"; break;
        case Fault::FlippedOver: {
            const Dir d = dashes.back().dir;
            if (pressedBeforeRockBack)
                message = std::string("ROLLED OVER - too soon: let the car rock back onto its ") + (d == Dir::L ? "RIGHT" : "LEFT") + " wheels first";
            else if (dashes.size() > 1 && (d == Dir::FL || d == Dir::FR)) message = "ROLLED OVER - too late: press sooner, before the car leans that far";
            else message = "ROLLED OVER - dash away from the wheels that touch";
            break;
        }
        case Fault::WrongDirection:
            message = std::string("WRONG WAY - you went ") + DirName(dashes.back().dir) + ", expected " + DirName(dashes.back().expected);
            break;
        case Fault::WeakDash: message = "WEAK DASH - lean more so the flip pushes off the grass"; break;
        default: break;
        }
    }

    void onJump() {
        ++jumps;
        lastJumpTick_ = tick;
        firstContactTick_ = -1;
        if (!dashes.empty()) setFault(Fault::TooLate);
    }

    void onDodge(const Tick& s) {
        if (!s.dodging && DirFromStick(s.stickFwd, s.stickSide) == Dir::None) { setFault(Fault::DoubleJump); return; }
        Dash d;
        d.expected = nextDir();
        d.dir = DirMeant(s.stickFwd, s.stickSide, d.expected);
        d.tick = tick;
        d.waitTicks = readyTicks;
        d.pitchDeg = prev_.pitchDeg;
        d.rollDeg = prev_.rollDeg;
        d.speedBefore = prev_.speed;
        d.grounded = prev_.contacts >= 1 || prev_.z < 42.0f;
        pressedBeforeRockBack = mustRockBack(d.dir, prev_.rollDeg);
        dashes.push_back(d);
        if (!d.grounded) setFault(Fault::TooEarly);
        else if (d.expected != Dir::None && d.dir != d.expected) setFault(Fault::WrongDirection);
    }

    void measureLast(const Tick& s) {
        if (dashes.empty() || dashes.back().measured) return;
        Dash& d = dashes.back();
        const float now = s.speed - d.speedBefore;
        d.gain = d.gainSet ? std::max(d.gain, now) : now;
        d.gainSet = true;
        const int age = tick - d.tick;
        const bool nextStarts = s.doubleJumped && !prev_.doubleJumped;
        if (age < 8 && !nextStarts) return;
        d.measured = true;
        if (!d.good()) setFault(Fault::WeakDash);
    }

    void finish() {
        finished = true;
        ready = cue = false;
        if (succeeded()) message = "CLEAN CHAIN!";
        else if (fault == Fault::None && plan.empty()) message = dashes.empty() ? "" : "CHAIN OVER";
        else if (fault == Fault::None) message = dashes.empty() ? "NO DASH - press jump again when a wheel touches"
                                                                : "CHAIN STOPPED - press again as soon as this card turns green";
    }
};

} // namespace DashCoach
