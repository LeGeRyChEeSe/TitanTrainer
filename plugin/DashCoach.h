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

// The direction the player meant: a stick up to 35 degrees off still counts as the expected one, so that a miss is
// called by its real name. How far off the car stays upright is another matter: see Drift.
inline Dir DirMeant(float fwd, float side, Dir expected) {
    const Dir raw = DirFromStick(fwd, side);
    if (raw == Dir::None || expected == Dir::None) return raw;
    float ef = 0.0f, es = 0.0f;
    DirVector(expected, ef, es);
    const float n = std::sqrt(fwd * fwd + side * side);
    return (fwd * ef + side * es) / n >= 0.819f ? expected : raw; // cos 35
}

// How far the stick is from a dash, in degrees, towards the side that rolls the car over (negative: the other side).
// Measured in game, 27 tries a dash: the first one rolls over when the stick is 20 degrees off towards the side the
// car leans to, a sideways one from 10 to 20 degrees too far forward, a diagonal one from 10. The other way, 20 to 30
// degrees are fine. It is what is left of the move before, when the stick is not let go of between two dashes.
inline float Drift(float fwd, float side, Dir expected, float rollDeg) {
    float ef = 0.0f, es = 0.0f;
    DirVector(expected, ef, es);
    if (ef < -0.1f || (ef == 0.0f && es == 0.0f) || fwd * fwd + side * side < 0.01f) return 0.0f;
    const float off = std::remainder(std::atan2(side, fwd) - std::atan2(es, ef), 6.2831853f) * 57.29578f; // > 0: too far right
    return expected == Dir::F ? (rollDeg < 0.0f ? -off : off) : es > 0.0f ? -off : off;
}
inline float MaxDrift(Dir d) { return d == Dir::FL || d == Dir::FR ? 8.0f : 10.0f; }
// The stick pushed forward in the air makes the nose dive, and the first dash rolls the car over.
// Measured in game: harmless up to 75 ms before the wheel touches, 2 tries lost out of 12 at 100 ms, all at 200 ms.
constexpr int kNoseTicks = 9;
constexpr int kNoseLost = 24; // no try ever lands after that long
constexpr float kNosePush = 0.3f, kNoseDeg = -3.0f;

// Whether powerslide is asked for between dash i and the next one. In a straight chain, from the first dash to the end.
// In a turn (side: +1 right, -1 left), only to swing the car before a sideways dash.
inline bool AsksSlide(const std::vector<Dir>& plan, size_t i, float side) {
    if (side == 0.0f) return i < plan.size();
    return i + 1 < plan.size() && plan[i + 1] == (side > 0.0f ? Dir::R : Dir::L);
}
// Held at the next press, or for a good part of the time before it: the player may squeeze it a little late.
inline bool SlideHeld(bool atPress, int held, int span) { return atPress || held * 5 >= span * 2; }
constexpr int kLastSlideTicks = 24; // after the last dash, there is no next press to wait for
constexpr int kMaxSlideTicks = 48;  // later, the player has given up on the chain
// A dash pressed just before the wheel touches can work too. Measured in game, 180 tries: with the wheel down within 3 ticks
// of the press it often does and the chain goes on, within 4 sometimes; any later, the car always rolls over. So the result decides.
constexpr int kEarlyTicks = 6;      // no wheel by then: too early
constexpr int kEarlyLost = 4;       // a wheel later than that never saved a dash
constexpr float kEarlyHeight = 80.0f; // from higher up, no wheel can touch in time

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
    float yawDeg = 0.0f;  // > 0: turned right
    bool slide = false;
};

struct Dash {
    Dir dir = Dir::None;
    Dir expected = Dir::None;
    int tick = 0;
    int waitTicks = 0;      // ticks between "dodge ready" and the press
    float pitchDeg = 0.0f;
    float rollDeg = 0.0f;
    float drift = 0.0f;     // see Drift
    float z = 0.0f;         // height at the press
    float speedBefore = 0.0f;
    float gain = 0.0f;
    bool gainSet = false;
    bool measured = false;
    bool rolledOver = false;
    bool grounded = false;  // wheel contact at the press, or just after it
    bool pending = false;   // pressed in the air: the wheel has a few ticks to touch
    int early = 0;          // ticks from the press to that wheel
    int slideHeld = 0, slideSpan = 0; // ticks
    bool slideJudged = false, slideMissed = false; // asked for after this dash, and not held: the dash still counts
    // Sideways dashes mostly redirect the car, so only forward ones have to gain speed.
    bool good() const {
        const bool forward = dir == Dir::F || dir == Dir::FL || dir == Dir::FR;
        return (grounded || pending) && !rolledOver && (!measured || !forward || gain >= kMinGain || speedBefore + gain >= 2150.0f);
    }
    static constexpr float kMinGain = 100.0f;
};

// The lean that lets the chain go on depends on how hard the car lands, so on how long jump was held. Measured in game,
// 180 tries: the range moves up by about 6 degrees for every 100 uu/s of fall, from that of the shortest hop, which the lessons give.
inline float LeanShift(float fallSpeed) { return std::clamp((fallSpeed - 245.0f) * 0.062f, 0.0f, 12.0f); }

enum class Fault { None, TooEarly, TooFlat, TooLate, DoubleJump, FlippedOver, WrongDirection, WeakDash, NoTurn };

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
    float landRoll = 0.0f;      // signed roll when the first wheel came down after the jump
    bool landed = false;
    bool pressedBeforeRockBack = false;
    float minTurn = 0.0f;       // turning lesson: how far the nose must turn, towards its sideways dashes (0: straight chain)
    float turned = 0.0f;        // degrees towards that side from the first dash to the last (after it, even a straight chain swings around)
    int faultDash = -1;         // the dash that went wrong: more may follow before the run ends
    int pushTicks = 0;          // stick forward in the air, before the first dash
    bool noseSoon = false;      // ...for so long that the nose was down when the car landed
    int steerTicks = 0;         // stick towards the turn without powerslide, before the first dash

    void reset(std::vector<Dir> p, float turn = 0.0f) { *this = Coach{}; plan = std::move(p); minTurn = turn; }

    // Side of the turn: +1 right, -1 left, 0 for a straight chain.
    float turnSide() const {
        if (minTurn > 0.0f) for (Dir d : plan) if (d == Dir::L || d == Dir::R) return d == Dir::R ? 1.0f : -1.0f;
        return 0.0f;
    }

    int goodDashes() const {
        int n = 0;
        for (const auto& d : dashes) {
            if (!d.good() || d.pending) break;
            if (d.expected != Dir::None && d.dir != d.expected) break;
            ++n;
        }
        return n;
    }
    std::vector<int> slidesMissed() const { // dash numbers, from 1
        std::vector<int> out;
        for (size_t i = 0; i < dashes.size(); ++i) if (dashes[i].slideMissed) out.push_back(static_cast<int>(i) + 1);
        return out;
    }
    bool steerMissed() const { return turnSide() != 0.0f && (landed || !dashes.empty()) && steerTicks < 3; }
    // The chain passed, but a move that was asked for is missing.
    bool partial() const { return succeeded() && (steerMissed() || noseSoon || !slidesMissed().empty()); }
    // Why it rolled over: the nose was down from the start, or the stick still held a part of the move before.
    bool lostOnNose() const { return !succeeded() && noseSoon && dashes.empty() && pushTicks >= kNoseLost; } // whatever came next, that is why
    bool rolledOnNose() const { return fault == Fault::FlippedOver && noseSoon && faultDash == 0; }
    bool rolledOnDrift() const { return fault == Fault::FlippedOver && faultDash >= 0 && dashes[faultDash].drift > MaxDrift(dashes[faultDash].expected); }
    bool rolledTooSoonInTurn() const { return fault == Fault::FlippedOver && soonInTurn_; }
    bool succeeded() const { return !plan.empty() && fault == Fault::None && goodDashes() >= static_cast<int>(plan.size()); }
    Dir nextDir() const { return dashes.size() < plan.size() ? plan[dashes.size()] : Dir::None; }

    void update(const Tick& s) {
        if (finished) return;
        if (tick == 0) prev_ = s;
        ++tick;
        topSpeed = std::max(topSpeed, s.speed);
        measureLast(s);
        if (const float side = turnSide(); side != 0.0f) {
            if (!dashes.empty() && dashes.size() < plan.size()) turned += std::remainder(s.yawDeg - prev_.yawDeg, 360.0f) * side;
            else if (jumps > 0 && s.contacts == 0 && !s.slide && s.stickSide * side > 0.4f) ++steerTicks;
        }

        if (jumps > 0 && dashes.empty() && !landed && s.contacts == 0 && s.stickFwd > kNosePush) ++pushTicks;

        const bool newDodge = s.doubleJumped && !prev_.doubleJumped;
        const bool newJump = s.jumped && !prev_.jumped && !newDodge;
        watchSlide(s, newDodge || newJump);

        // Pressing again once the chain is complete is not a mistake: the run just ends there.
        const bool complete = !plan.empty() && dashes.size() >= plan.size() && fault == Fault::None;
        if (complete && (newDodge || newJump)) {
            if (std::fabs(s.rollDeg) < 60.0f) { finish(); return; } // tipping over: let the roll-over check decide
        } else if (newDodge) onDodge(s);
        else if (newJump) onJump();
        watchEarly(s);

        if (jumps > 0 && dashes.empty() && !landed && tick - lastJumpTick_ > 15 && s.contacts > 0) { landed = true; landRoll = prev_.rollDeg; watchNose(); }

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
            if (dashes.back().slideSpan >= kLastSlideTicks / 2) judgeSlide(false);
            setFault(earlyRoll() ? Fault::TooEarly : Fault::FlippedOver);
        }

        groundTicks_ = s.onGround ? groundTicks_ + 1 : 0;
        const bool planDone = !plan.empty() && dashes.size() >= plan.size() && tick - dashes.back().tick > 60; // long enough to see a roll-over
        const bool chainOver = jumps > 0 && groundTicks_ > 36 && tick - lastJumpTick_ > 60;
        if (planDone || chainOver || (fault != Fault::None && tick - faultTick_ > 45) || tick > 120 * 12) finish();
        prev_ = s;
    }

    // Measured in game: a sideways dash after a diagonal one rolls the car over every time, unless the car
    // has first rocked back onto the wheels opposite to the dash (roll of 6 degrees or more).
    // While turning, the car has to be level instead: it tips the other way after the first dash, and comes back
    // from its lean into the turn after the others.
    bool mustRockBack(Dir next, float rollDeg) const {
        if (dashes.empty() || (next != Dir::L && next != Dir::R)) return false;
        if (const float side = turnSide(); side != 0.0f) return dashes.size() == 1 ? rollDeg * side < kLevelDeg : rollDeg * side > 0.0f;
        const Dir last = dashes.back().dir;
        if (last != Dir::FL && last != Dir::FR) return false;
        return (next == Dir::L ? rollDeg : -rollDeg) < kRockBackDeg;
    }
    static constexpr float kRockBackDeg = 6.0f, kLevelDeg = -2.5f;

private:
    Tick prev_;
    int lastJumpTick_ = 0;
    int firstContactTick_ = -1;
    int groundTicks_ = 0;
    int faultTick_ = 0;
    bool soonInTurn_ = false;

    void watchNose() { noseSoon = pushTicks >= kNoseLost || (pushTicks >= kNoseTicks && prev_.pitchDeg <= kNoseDeg); }

    void watchEarly(const Tick& s) {
        if (dashes.empty() || !dashes.back().pending) return;
        Dash& d = dashes.back();
        const int late = tick - d.tick;
        if (s.contacts < 1 && late < kEarlyTicks && d.z < kEarlyHeight) return;
        d.pending = false;
        if (s.contacts < 1) { setFault(Fault::TooEarly); return; }
        d.grounded = true;
        d.early = late + 1; // the press itself was a tick before the flip
        if (dashes.size() == 1 && !landed) { landed = true; landRoll = d.rollDeg; }
        if (d.expected != Dir::None && d.dir != d.expected) setFault(Fault::WrongDirection);
    }

    // Whether pressing before the wheel touched is what rolled the car over, and not a mistake with the stick or the rhythm.
    bool earlyRoll() const {
        const Dash& d = dashes.back();
        if (!d.early) return false;
        return d.early > kEarlyLost || !((noseSoon && dashes.size() == 1) || d.drift > MaxDrift(d.expected) || pressedBeforeRockBack || soonInTurn_);
    }

    void setFault(Fault f) {
        if (fault != Fault::None) return;
        fault = f;
        faultTick_ = tick;
        faultDash = static_cast<int>(dashes.size()) - 1;
        switch (f) {
        case Fault::TooEarly: message = "TOO EARLY - wait until a wheel touches the grass"; break;
        case Fault::TooFlat: message = "TOO FLAT - lean more before you land"; break;
        case Fault::TooLate:
            message = lostOnNose() ? "NOSE DOWN - stick forward too soon: let go of it until a wheel touches"
                    : dashes.empty() ? "TOO LATE - press jump the moment the first wheel touches"
                                     : "TOO LATE - 3 wheels were down, so you jumped instead of dashing";
            break;
        case Fault::DoubleJump: message = "DOUBLE JUMP - push the stick BEFORE pressing jump"; break;
        case Fault::FlippedOver: {
            const Dir d = dashes.back().dir;
            if (rolledOnNose()) message = "ROLLED OVER - stick forward too soon: let go of it until a wheel touches";
            else if (rolledOnDrift()) message = "ROLLED OVER - stick " + std::to_string(std::lround(dashes.back().drift)) + " degrees off: let go of it between two dashes";
            else if (soonInTurn_) message = "ROLLED OVER - too soon: dash sideways only once the car is level";
            else if (pressedBeforeRockBack)
                message = std::string("ROLLED OVER - too soon: let the car rock back onto its ") + (d == Dir::L ? "RIGHT" : "LEFT") + " wheels first";
            else if (dashes.size() > 1 && (d == Dir::FL || d == Dir::FR)) message = "ROLLED OVER - too late: press sooner, before the car leans that far";
            else message = "ROLLED OVER - dash away from the wheels that touch";
            break;
        }
        case Fault::WrongDirection:
            message = std::string("WRONG WAY - you went ") + DirName(dashes.back().dir) + ", expected " + DirName(dashes.back().expected);
            break;
        case Fault::NoTurn: message = "NO TURN - keep the stick towards the turn between the dashes"; break;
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
        if (d.dir == d.expected) d.drift = Drift(s.stickFwd, s.stickSide, d.expected, prev_.rollDeg);
        if (dashes.empty() && !landed) watchNose();
        d.speedBefore = prev_.speed;
        d.z = prev_.z;
        d.grounded = prev_.contacts >= 1 || prev_.z < 42.0f;
        d.pending = !d.grounded;
        if (fault == Fault::None) pressedBeforeRockBack = mustRockBack(d.dir, prev_.rollDeg);
        if (fault == Fault::None) soonInTurn_ = turnSide() != 0.0f && (soonInTurn_ || pressedBeforeRockBack); // it often rolls over one dash later
        dashes.push_back(d);
        if (d.grounded && d.expected != Dir::None && d.dir != d.expected) setFault(Fault::WrongDirection);
    }

    void judgeSlide(bool atPress) {
        if (dashes.empty() || fault != Fault::None || !AsksSlide(plan, dashes.size() - 1, turnSide())) return;
        Dash& d = dashes.back();
        if (d.slideJudged) return;
        d.slideJudged = true;
        d.slideMissed = !SlideHeld(atPress, d.slideHeld, d.slideSpan);
    }

    void watchSlide(const Tick& s, bool pressed) {
        if (dashes.empty()) return;
        Dash& d = dashes.back();
        const bool last = dashes.size() >= plan.size();
        if (pressed || (last && tick - d.tick > kLastSlideTicks)) { judgeSlide(!last && (s.slide || prev_.slide)); return; }
        if (d.slideSpan >= kMaxSlideTicks) return;
        ++d.slideSpan;
        d.slideHeld += s.slide;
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
        judgeSlide(false);
        if (succeeded() && turned < minTurn) setFault(Fault::NoTurn);
        if (succeeded()) message = "CLEAN CHAIN!";
        else if (fault == Fault::None && plan.empty()) message = dashes.empty() ? "" : "CHAIN OVER";
        else if (fault == Fault::None) message = dashes.empty() ? "NO DASH - press jump again when a wheel touches"
                                                                : "CHAIN STOPPED - press again as soon as this card turns green";
    }
};

} // namespace DashCoach
