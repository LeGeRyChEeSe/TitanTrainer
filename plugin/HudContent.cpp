// What the HUD says, decided on the game thread. How it looks is in TitanTrainerGUI.cpp.
#include "TitanTrainer.h"

#include <algorithm>
#include <chrono>
#include <cmath>

using DashCoach::Dir;
using Lang::DirText;
using Lang::Str;
using Lang::Tr;
using TitanTrainerData::Drill;
using TitanTrainerData::DrillFrame;
using Icon = HudState::Icon;
using State = HudState::TileState;
using Tone = HudState::Tone;

namespace {

constexpr float kDeg = 57.29578f;
constexpr float kLeanEnough = 20.0f, kLeanTooMuch = 48.0f;

std::string Num(float v) { return std::to_string(static_cast<int>(std::lround(v))); }

// Texts are stored as "TITLE|detail".
void Say(HudState& h, const std::string& text, Tone tone) {
    const size_t cut = text.find('|');
    h.title = text.substr(0, cut);
    h.detail = cut == std::string::npos ? "" : text.substr(cut + 1);
    h.tone = tone;
}

std::string MissText(const DashCoach::Coach& c) {
    using DashCoach::Fault;
    switch (c.fault) {
    case Fault::TooEarly: return Tr(Str::MissEarly);
    case Fault::TooFlat: return Tr(Str::MissFlat);
    case Fault::TooLate: return Tr(c.dashes.empty() ? Str::MissLate : Str::MissLateChain);
    case Fault::DoubleJump: return Tr(Str::MissDoubleJump);
    case Fault::WeakDash: return Tr(Str::MissWeak);
    case Fault::WrongDirection: return Tr(Str::MissWrongWay, DirText(c.dashes.back().dir), DirText(c.dashes.back().expected));
    case Fault::FlippedOver: {
        const Dir d = c.dashes.back().dir;
        if (c.pressedBeforeRockBack) return Tr(Str::MissRollSoon, DirText(d == Dir::L ? Dir::R : Dir::L));
        return Tr(c.dashes.size() > 1 && (d == Dir::FL || d == Dir::FR) ? Str::MissRollLate : Str::MissRoll);
    }
    default: return Tr(c.dashes.empty() ? Str::MissNoDash : Str::MissStopped);
    }
}

std::string DemoStepText(const Drill& d, int index, Dir lean) {
    const auto& st = d.steps[index];
    if (st.action == "jump") return Tr(Str::DemoJump);
    if (st.action == "lean") return Tr(Str::DemoLean, DirText(lean));
    const Dir dir = DashCoach::DirFromCode(st.dir);
    const auto& prev = d.steps[std::max(0, index - 1)];
    if (prev.action != "dash") return Tr(Str::DemoFirstDash, DirText(dir));
    const float roll = SampleDrillFrame(d, st.time).roll * kDeg;
    const std::string gap = Num((st.time - prev.time) * 1000.0f), side = DirText(roll > 0 ? Dir::R : Dir::L);
    if (prev.dir.size() == 2 && st.dir.size() == 1) return Tr(Str::DemoDashRock, DirText(dir), gap, side);
    return std::fabs(roll) < 10.0f ? Tr(Str::DemoDashLevel, DirText(dir), gap) : Tr(Str::DemoDashLean, DirText(dir), gap, side);
}

} // namespace

// Only finds where the demo car is on screen; its label is drawn with the rest of the HUD.
void TitanTrainer::UpdatePhoto(CanvasWrapper& canvas) {
    using namespace std::chrono;
    const double now = duration<double>(steady_clock::now().time_since_epoch()).count();
    CarWrapper car = gameWrapper->GetLocalCar();
    CameraWrapper cam = gameWrapper->GetCamera();
    const bool waiting = running_ && !UiOpen() && !gameWrapper->IsPaused() && !car.IsNull() && !cam.IsNull() && liveContacts_ == 4 && liveSpeed_ < 5.0f &&
                         (phase_ == Phase::Ready || (phase_ == Phase::Demo && demoPaused_ && demoShownStep_ == 0));
    auto finish = [this] {
        if (CarWrapper hidden = FindCar(photoCar_); !hidden.IsNull()) hidden.SetHidden2(0);
        photoCar_ = 0;
        photo_ = Photo::Idle;
        photoStill_ = 0.0;
    };
    if (photo_ != Photo::Idle) {
        const int result = photoResult_;
        if (!waiting || result < 0 || now > photoAt_ + 1.0) { finish(); ++photoTries_; }
        else if (photo_ == Photo::WithCar && result > 0) {
            photoCar_ = car.memory_address;
            car.SetHidden2(1);
            photoResult_ = 0;
            photoAt_ = now;
            photo_ = Photo::Hide;
        } else if (photo_ == Photo::Hide && now > photoAt_ + 0.08) photo_ = Photo::WithoutCar; // a few frames for the renderer to catch up
        else if (photo_ == Photo::WithoutCar && result > 0) { photoBody_ = car.GetLoadoutBody(); finish(); }
        return;
    }
    if (!waiting || photoTries_ >= 3 || car.GetLoadoutBody() == photoBody_) { photoStill_ = 0.0; return; }

    // Seen from right behind, whole, with nothing moving for a moment.
    const Vector at = car.GetLocation(), eye = cam.GetLocation();
    const Rotator look = cam.GetRotation(), rot = car.GetRotation();
    const bool still = std::fabs(eye.X - photoEye_.X) + std::fabs(eye.Y - photoEye_.Y) + std::fabs(eye.Z - photoEye_.Z) < 0.5f;
    photoEye_ = eye;
    if (!still || std::cos((look.Yaw - rot.Yaw) * 3.14159265f / 32768.0f) < 0.99f) { photoStill_ = now; return; }
    if (photoStill_ == 0.0) photoStill_ = now;
    if (now < photoStill_ + 0.5) return;
    const Quat q = RotatorToQuat(rot);
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (float f : { -75.0f, 90.0f }) for (float s : { -50.0f, 50.0f }) for (float u : { -17.0f, 45.0f }) {
        const Vector2F p = canvas.ProjectF(at + RotateVectorWithQuat(Vector(f, s, u), q));
        x0 = std::min(x0, p.X); x1 = std::max(x1, p.X); y0 = std::min(y0, p.Y); y1 = std::max(y1, p.Y);
    }
    const float side = std::max(x1 - x0, y1 - y0) * 1.25f, height = static_cast<float>(gameWrapper->GetScreenSize().Y);
    const float bottom = height - (y0 + y1) / 2; // a low camera leaves little room under the car
    const float half = std::min(side / 2, bottom - 1);
    if (half < side * 0.42f || height < 1) { ++photoTries_; photoStill_ = 0.0; return; }
    photoArea_ = { ((x0 + x1) / 2 - half) / height, ((y0 + y1) / 2 - half) / height, half * 2 / height };
    photoResult_ = 0;
    photoAt_ = now;
    photo_ = Photo::WithCar;
}

// Render thread, before anything of ours is drawn.
void TitanTrainer::TakePhoto() {
    const Photo step = photo_;
    if (photoResult_ != 0 || (step != Photo::WithCar && step != Photo::WithoutCar)) return;
    const bool ok = CarPhoto::Grab(photoArea_, step == Photo::WithCar);
    if (ok && step == Photo::WithoutCar) CarPhoto::Develop();
    photoResult_ = ok ? 1 : -1;
}

void TitanTrainer::RenderCanvas(CanvasWrapper canvas) {
    UpdatePhoto(canvas);
    ghostOnScreen_ = false;
    CarWrapper ghost = FindCar(ghost_);
    CameraWrapper cam = gameWrapper->GetCamera();
    if (ghost.IsNull() || cam.IsNull()) return;
    const Vector at = ghost.GetLocation() + Vector{ 0.0f, 0.0f, 75.0f }, eye = cam.GetLocation();
    const Rotator r = cam.GetRotation();
    const float k = 3.14159265f / 32768.0f, cp = std::cos(r.Pitch * k);
    const float depth = (at.X - eye.X) * cp * std::cos(r.Yaw * k) + (at.Y - eye.Y) * cp * std::sin(r.Yaw * k) + (at.Z - eye.Z) * std::sin(r.Pitch * k);
    if (depth < 50.0f) return;
    const Vector2F p = canvas.ProjectF(at);
    ghostX_ = p.X;
    ghostY_ = p.Y;
    ghostOnScreen_ = true;
}

void TitanTrainer::UpdateHud() {
    HudState h;
    h.visible = running_ && !library_.empty() && !gameWrapper->IsPaused();
    if (h.visible) {
        const auto& d = Current();
        const bool demo = phase_ == Phase::Demo;
        h.phase = phase_;
        h.lesson = d.isLesson();
        h.number = selected_ + 1;
        h.name = LessonName(d);
        h.gameSpeed = demo ? DemoRate() : practiceSpeed_;
        h.streak = streak_;
        h.showInputs = showInputs_;
        h.listOpen = listOpen_;
        h.ghostVisible = ghostOnScreen_ && !demo;
        h.ghostX = ghostX_;
        h.ghostY = ghostY_;
        h.you = { live_.DodgeStrafe, live_.DodgeForward, live_.Jump != 0, live_.Handbrake != 0, live_.Throttle > 0.1f };
        if (demo) FillDemoHud(h, d);
        else FillPracticeHud(h, d);
    }
    std::lock_guard<std::mutex> lock(uiMutex_);
    hud_ = std::move(h);
}

void TitanTrainer::FillDemoHud(HudState& h, const Drill& d) {
    const DrillFrame f = SampleDrillFrame(d, demoTime_);
    const Dir lean = d.mirrored ? Dir::L : Dir::R;
    h.carSpeed = std::hypot(f.vx, f.vy);
    h.roll = f.roll * kDeg;
    h.pitch = f.pitch * kDeg;
    h.contacts = h.lesson ? f.contacts : -1; // replays do not record wheel contacts
    h.hasTarget = true;
    h.target = { f.stickX, f.stickY, f.jump, f.handbrake, f.throttle > 0.1f };

    for (int i = 0; i < static_cast<int>(d.steps.size()); ++i) {
        const auto& st = d.steps[i];
        const Icon icon = st.action == "dash" ? Icon::Dash : st.action == "lean" ? Icon::Lean : Icon::Jump;
        const bool started = demoTime_ >= d.steps.front().time;
        const State state = i == demoShownStep_ && started ? State::Current : h.lesson && started && i < demoShownStep_ ? State::Good : State::Idle;
        h.tiles.push_back({ icon, icon == Icon::Lean ? lean : DashCoach::DirFromCode(st.dir), state });
    }
    if (!h.lesson) return;

    const auto& st = d.steps[demoShownStep_];
    if (demoShownStep_ < 2) h.targetRoll = d.mirrored ? -30.0f : 30.0f;
    h.icon = h.tiles[demoShownStep_].icon;
    h.dir = h.tiles[demoShownStep_].dir;
    h.yourMove = h.hasYou = demoPaused_;
    if (demoPaused_) {
        // Show the move to make, not the recorded frame: both hands at a glance.
        float fwd = 0.0f, side = 0.0f;
        DashCoach::DirVector(h.dir, fwd, side);
        h.target = { side, fwd, st.action != "lean", st.action != "jump", false };
    }
    if (!demoError_.empty() && demoErrorUntil_ > lastFrame_) Say(h, demoError_, Tone::Bad);
    else Say(h, DemoStepText(d, demoShownStep_, lean), demoPaused_ ? Tone::Wait : Tone::Info);
}

void TitanTrainer::FillPracticeHud(HudState& h, const Drill& d) {
    const Dir lean = d.mirrored ? Dir::L : Dir::R, next = coach_.nextDir();
    const float sign = d.mirrored ? -1.0f : 1.0f, roll = liveRoll_ * sign;
    const bool jumped = coach_.jumps > 0, dashed = !coach_.dashes.empty();
    const bool leaned = dashed || coach_.leanPeak * sign >= kLeanEnough;
    const DrillFrame f = SampleDrillFrame(d, attemptTick_ * DashCoach::kTickSec);
    h.carSpeed = phase_ == Phase::Ready ? 0.0f : liveSpeed_;
    h.roll = liveRoll_;
    h.pitch = livePitch_;
    h.contacts = liveContacts_;
    if (!dashed) h.targetRoll = 30.0f * sign;
    h.hasYou = true;
    h.hasTarget = phase_ == Phase::Attempt;
    h.target = { f.stickX, f.stickY, f.jump, f.handbrake, f.throttle > 0.1f };

    // The whole recipe: jump, lean, then one tile per dash.
    const bool over = phase_ == Phase::Result, missed = over && !dashed;
    h.tiles.push_back({ Icon::Jump, Dir::None, jumped ? State::Good : over ? State::Bad : State::Current });
    h.tiles.push_back({ Icon::Lean, lean, leaned ? State::Good : missed ? State::Bad : jumped ? State::Current : State::Idle });
    for (size_t i = 0; i < coach_.plan.size(); ++i) {
        State st = State::Idle;
        if (i < coach_.dashes.size()) {
            const auto& r = coach_.dashes[i];
            st = r.good() && r.dir == r.expected ? State::Good : State::Bad;
        } else if (i == coach_.dashes.size() && leaned) st = over ? State::Bad : State::Current;
        h.tiles.push_back({ Icon::Dash, coach_.plan[i], st });
    }

    if (phase_ == Phase::Ready) {
        h.title = Tr(Str::HoldGas);
        h.detail = Tr(Str::Recipe, DirText(lean));
    } else if (over) {
        if (coach_.succeeded()) Say(h, Tr(Str::CleanChain, Num(coach_.topSpeed)), Tone::Good);
        else Say(h, MissText(coach_), Tone::Bad);
        h.note = progress_;
    } else if (coach_.fault != DashCoach::Fault::None) {
        Say(h, MissText(coach_), Tone::Bad);
    } else if (!jumped) {
        h.icon = Icon::Jump;
        Say(h, Tr(Str::DoJump, DirText(lean)), Tone::Info);
    } else if (next == Dir::None) {
        Say(h, Tr(Str::LandIt), Tone::Good);
    } else if (coach_.cue) {
        h.icon = Icon::Dash;
        h.dir = next;
        Say(h, Tr(Str::DashNow, DirText(next)), Tone::Go);
    } else if (!dashed && !leaned) {
        h.icon = Icon::Lean;
        h.dir = lean;
        Say(h, Tr(Str::DoLean, DirText(lean)), Tone::Info);
    } else if (!dashed) {
        h.icon = Icon::Dash;
        h.dir = next;
        Say(h, roll > kLeanTooMuch ? Tr(Str::LeanTooFar) : Tr(Str::LeanOk, DirText(next)), Tone::Wait);
    } else {
        h.icon = Icon::Dash;
        h.dir = next;
        if (coach_.ready && coach_.mustRockBack(next, liveRoll_)) Say(h, Tr(Str::WaitRock), Tone::Wait);
        else Say(h, Tr(Str::NextDash, DirText(next)), Tone::Neutral);
    }
}
