// What the HUD says, decided on the game thread. How it looks is in TitanTrainerGUI.cpp.
#include "TitanTrainer.h"

#include "KeyIcons.h"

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

std::string Num(float v) { return std::to_string(static_cast<int>(std::lround(v))); }

// Texts are stored as "TITLE|detail".
void Say(HudState& h, const std::string& text, Tone tone) {
    const size_t cut = text.find('|');
    h.title = text.substr(0, cut);
    h.detail = cut == std::string::npos ? "" : text.substr(cut + 1);
    h.tone = tone;
}

std::string MissText(const DashCoach::Coach& c, const HudState& h) {
    using DashCoach::Fault;
    if (c.lostOnNose()) return Tr(Str::StickSoon, DirText(Dir::F));
    switch (c.fault) {
    case Fault::TooEarly: return Tr(Str::MissEarly);
    case Fault::TooFlat: return Tr(Str::MissFlat, Num(h.leanMin), Num(h.leanMax));
    case Fault::TooLate: return Tr(c.dashes.empty() ? Str::MissLate : Str::MissLateChain);
    case Fault::DoubleJump: return Tr(Str::MissDoubleJump);
    case Fault::WeakDash: return Tr(Str::MissWeak);
    case Fault::WrongDirection: return Tr(Str::MissWrongWay, DirText(c.dashes[c.faultDash].dir), DirText(c.dashes[c.faultDash].expected));
    case Fault::NoTurn: return Tr(Str::MissNoTurn, DirText(c.turnSide() < 0 ? Dir::L : Dir::R));
    case Fault::FlippedOver: {
        if (c.rolledOnNose()) return Tr(Str::MissRollNose, DirText(c.dashes[0].expected));
        if (c.rolledOnDrift()) return Tr(Str::MissRollStick, DirText(c.dashes[c.faultDash].expected), Num(c.dashes[c.faultDash].drift));
        if (c.rolledTooSoonInTurn()) return Tr(Str::MissRollLevel);
        const Dir last = c.dashes[c.faultDash].dir;
        if (c.pressedBeforeRockBack) return Tr(Str::MissRollSoon, DirText(last == Dir::L ? Dir::R : Dir::L));
        return Tr(c.faultDash > 0 && (last == Dir::FL || last == Dir::FR) ? Str::MissRollLate : Str::MissRoll);
    }
    default: return Tr(c.dashes.empty() ? Str::MissNoDash : Str::MissStopped);
    }
}

std::string Numbers(const std::vector<int>& list) {
    std::string out;
    for (int n : list) out += (out.empty() ? "" : ", ") + std::to_string(n);
    return out;
}

// All that went wrong in an attempt, at once: the main reason gives the title, the rest is listed under it.
std::string ReviewText(const DashCoach::Coach& c, const HudState& h, const std::string& leanWas) {
    std::vector<std::string> lines;
    std::string title;
    const std::string slides = Numbers(c.slidesMissed()), turn = DirText(c.turnSide() < 0 ? Dir::L : Dir::R);
    if (c.succeeded()) {
        if (!c.steerMissed() && !c.noseSoon) return Tr(c.turnSide() != 0.0f ? Str::NoSlideTurn : Str::NoSlide, slides);
        title = Tr(Str::Almost);
    } else {
        const std::string main = MissText(c, h);
        const size_t cut = main.find('|');
        title = main.substr(0, cut);
        const bool lean = !leanWas.empty() && !c.lostOnNose(); // the nose changes it
        if (c.fault != DashCoach::Fault::TooFlat || !lean) lines.push_back(main.substr(cut + 1)); // the lean says it better
        if (c.fault == DashCoach::Fault::TooEarly && c.dashes[c.faultDash].dir != c.dashes[c.faultDash].expected) {
            const std::string way = Tr(Str::MissWrongWay, DirText(c.dashes[c.faultDash].dir), DirText(c.dashes[c.faultDash].expected));
            lines.push_back(way.substr(way.find('|') + 1));
        }
        if (lean) lines.push_back(leanWas);
    }
    if (c.noseSoon && !c.rolledOnNose() && !c.lostOnNose()) lines.push_back(Tr(Str::MissNose, DirText(Dir::F)));
    if (c.steerMissed()) lines.push_back(Tr(Str::MissSteer, turn));
    if (!slides.empty()) lines.push_back(Tr(Str::MissSlide, slides));
    std::string text = title + "|";
    for (size_t i = 0; i < lines.size(); ++i) text += (i ? "\n" : "") + (lines.size() > 1 ? std::to_string(i + 1) + ". " : std::string()) + lines[i];
    return text;
}

std::string DemoStepText(const Drill& d, int index, Dir lean, const std::string& leanKeys) {
    const auto& st = d.steps[index];
    if (st.action == "jump") return Tr(Str::DemoJump);
    if (st.action == "lean") return Tr(Str::DemoLean, DirText(lean), leanKeys, Num(d.leanMin) + "-" + Num(d.leanMax));
    const Dir dir = DashCoach::DirFromCode(st.dir);
    if (st.action == "steer") return Tr(Str::DemoSteer, DirText(dir));
    const auto& prev = d.steps[std::max(0, index - 1)];
    if (d.turn > 0.0f) {
        const std::string side = DirText(lean == Dir::L ? Dir::R : Dir::L); // turning lessons lean away from the turn
        return Tr(prev.action != "dash" ? Str::DemoTurnFirst : st.dir.size() == 1 ? Str::DemoTurnSide : Str::DemoTurnDiag, DirText(dir), side);
    }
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
    std::lock_guard<std::mutex> lock(uiMutex_);
    if (unloading_) return;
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

// Puts the player's own keys in a text: {J} jump, {S} powerslide, {G} accelerate, and the stick ("stick LEFT") or the keys that replace it.
// In small letters the key comes after its name, so it can be left out when there is none.
std::string TitanTrainer::WithKeys(std::string t) const {
    auto replace = [&t](const std::string& from, const std::string& to) {
        for (size_t at = 0; (at = t.find(from, at)) != std::string::npos; at += to.size()) t.replace(at, from.size(), to);
    };
    const struct { const char *must, *may; Drive key; Str word; } moves[] = { { "{J}", " {j}", DriveJump, Str::BtnJump }, { "{S}", " {s}", DriveSlide, Str::BtnSlide }, { "{G}", " {g}", DriveGas, Str::BtnGas } };
    for (const auto& m : moves) {
        const std::string key = Ui::KeyToken(drive_[usingPad_][m.key]);
        replace(m.must, key.empty() ? Lang::Raw(m.word) : key);
        replace(m.may, key.empty() ? "" : " " + key);
    }
    for (Dir d : { Dir::FL, Dir::FR, Dir::BL, Dir::BR, Dir::F, Dir::B, Dir::L, Dir::R }) { // diagonals first, their names start like the others
        const std::string keys = StickKeys(d);
        if (!keys.empty()) replace(Tr(Str::WordStick, DirText(d)), keys);
    }
    return t;
}

void TitanTrainer::UpdateHud() {
    HudState h;
    h.menuHint = inFreeplay_ && !running_ && !gameWrapper->IsPaused();
    h.rec.on = recording_ && h.menuHint;
    h.rec.seconds = static_cast<float>(take_.size()) / Rec::kRate;
    h.rec.tries = takeTries_;
    if ((h.menuHint || playing_) && Now() < recNoteUntil_) h.rec.note = recNote_;
    if (playing_) {
        h.menuHint = false;
        h.play = { !gameWrapper->IsPaused(), export_ != Export::None, playMoving_, playAt_, shown_.from, shown_.to, static_cast<int>(shown_.samples.size()), playRate_, shown_.name, tries_ };
    }
    h.visible = running_ && !library_.empty() && !gameWrapper->IsPaused();
    const std::string* k = drive_[usingPad_];
    h.keys = { Ui::KeyToken(k[DriveJump]), Ui::KeyToken(k[DriveSlide]), Ui::KeyToken(k[DriveGas]), LeanKeys(Dir::R, true) };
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
        h.you = { StickSide(live_), live_.DodgeForward, live_.Jump != 0, live_.Handbrake != 0, live_.Throttle > 0.1f, std::fabs(live_.Roll) > 0.3f };
        h.keys.roll = d.isLesson() ? LeanKeys(d.mirrored ? Dir::L : Dir::R, true) : "";
        const float shift = !demo && coach_.jumps > 0 && d.turn == 0.0f ? leanShift_ : 0.0f; // measured: the turn keeps its range
        h.leanMin = d.leanMin + shift;
        h.leanMax = d.leanMax + shift;
        if (demo) FillDemoHud(h, d);
        else FillPracticeHud(h, d);
        h.detail = WithKeys(h.detail);
        for (int a = 0; a < 4; ++a) {
            const std::string game = d.isLesson() && conflictsShown_ ? Conflict(a, usingPad_) : "";
            h.shared[a] = !game.empty();
            if (h.shared[a] && h.conflict.empty() && (phase_ == Phase::Ready || (demo && demoShownStep_ == 0)))
                h.conflict = Tr(Str::ConflictHud, Ui::KeyToken(KeyOf(static_cast<Action>(a), usingPad_)), game);
        }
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
        const Icon icon = st.action == "dash" ? Icon::Dash : st.action == "lean" ? Icon::Lean : st.action == "steer" ? Icon::Steer : Icon::Jump;
        const bool started = demoTime_ >= d.steps.front().time;
        const bool noSlide = std::find(demoSlideMissed_.begin(), demoSlideMissed_.end(), i) != demoSlideMissed_.end();
        const State state = noSlide ? State::Partial : i == demoShownStep_ && started ? State::Current : h.lesson && started && i < demoShownStep_ ? State::Good : State::Idle;
        if (noSlide && i >= demoShownStep_ - 1) h.note = Tr(Str::SlideWasMissing);
        h.tiles.push_back({ icon, icon == Icon::Lean ? lean : DashCoach::DirFromCode(st.dir), state });
    }
    if (!h.lesson) return;

    const auto& st = d.steps[demoShownStep_];
    if (demoShownStep_ < 2) {
        h.leanSide = d.mirrored ? -1.0f : 1.0f;
        h.leanGauge = demoShownStep_ == 1;
        for (const auto& s : d.steps) if (s.action == "dash") { h.leanEnd = SampleDrillFrame(d, s.time).roll * kDeg; break; }
    }
    h.icon = h.tiles[demoShownStep_].icon;
    h.dir = h.tiles[demoShownStep_].dir;
    h.yourMove = h.hasYou = demoPaused_;
    if (demoPaused_) {
        // Show the move to make, not the recorded frame: both hands at a glance.
        float fwd = 0.0f, side = 0.0f;
        DashCoach::DirVector(h.dir, fwd, side);
        const bool slide = d.turn > 0.0f ? st.action == "dash" && (h.dir == Dir::L || h.dir == Dir::R) : st.action == "dash";
        const bool leaning = st.action == "lean";
        if (leaning && (leanDirect_ || LeanKeys(lean).find(" + ") == std::string::npos)) side = 0.0f; // a dedicated key needs no stick
        h.target = { side, fwd, st.action == "jump" || st.action == "dash", slide, false, leaning };
    }
    if (demoDone_) {
        std::vector<int> missed;
        int dash = 0;
        for (int i = 0; i < static_cast<int>(d.steps.size()); ++i) {
            if (d.steps[i].action != "dash") continue;
            ++dash;
            if (std::find(demoSlideMissed_.begin(), demoSlideMissed_.end(), i) != demoSlideMissed_.end()) missed.push_back(dash);
        }
        h.icon = Icon::None;
        Say(h, Tr(d.turn > 0.0f ? Str::NoSlideTurn : Str::NoSlide, Numbers(missed)), Tone::Wait);
        if (miss_ == Miss::Key) h.note = Tr(Str::PressAny);
    } else if (!demoError_.empty()) Say(h, demoError_, Tone::Bad);
    else Say(h, DemoStepText(d, demoShownStep_, lean, LeanKeys(lean)), demoPaused_ ? Tone::Wait : Tone::Info);
}

void TitanTrainer::FillPracticeHud(HudState& h, const Drill& d) {
    const Dir lean = d.mirrored ? Dir::L : Dir::R, next = coach_.nextDir();
    const float sign = d.mirrored ? -1.0f : 1.0f;
    const bool jumped = coach_.jumps > 0, dashed = !coach_.dashes.empty();
    // What counts is the lean when the first wheel comes down: until then, the one the car is heading for.
    const float lands = (coach_.landed ? coach_.landRoll : landingRoll_) * sign;
    const bool tooFar = lands > h.leanMax + 1.0f, leaned = dashed || (jumped && lands >= h.leanMin - 0.5f);
    const bool leanRight = lands >= h.leanMin - 0.5f && !tooFar;
    const DrillFrame f = SampleDrillFrame(d, attemptTick_ * DashCoach::kTickSec);
    h.carSpeed = phase_ == Phase::Ready ? 0.0f : liveSpeed_;
    h.roll = liveRoll_;
    h.pitch = livePitch_;
    h.contacts = liveContacts_;
    if (!dashed) h.leanSide = sign;
    h.leanEnd = lands * sign;
    h.leanGauge = phase_ == Phase::Attempt && jumped && !dashed && !coach_.landed;
    h.hasYou = true;
    h.hasTarget = phase_ == Phase::Attempt;
    h.target = { f.stickX, f.stickY, f.jump, f.handbrake, f.throttle > 0.1f };

    // The whole recipe: jump, lean, then one tile per dash.
    const bool over = phase_ == Phase::Result, missed = over && !dashed, failed = coach_.fault != DashCoach::Fault::None || (over && !coach_.succeeded());
    const bool leanMissed = failed && coach_.landed && !leanRight;
    const std::string leanWas = leanMissed ? Tr(Str::LeanWas, Num(std::max(0.0f, lands)), Num(h.leanMin), Num(h.leanMax)) : "";
    h.tiles.push_back({ Icon::Jump, Dir::None, jumped ? State::Good : over ? State::Bad : State::Current });
    h.tiles.push_back({ Icon::Lean, lean, leanMissed ? State::Bad : leaned && (dashed || !tooFar) ? State::Good : missed ? State::Bad : jumped ? State::Current : State::Idle });
    const bool turning = coach_.turnSide() != 0.0f, steered = dashed || coach_.steerTicks >= 3;
    const Dir turn = coach_.turnSide() < 0.0f ? Dir::L : Dir::R;
    if (turning) h.tiles.push_back({ Icon::Steer, turn, dashed && coach_.steerMissed() ? State::Partial : steered ? State::Good : missed && leaned ? State::Bad : leaned ? State::Current : State::Idle });
    for (size_t i = 0; i < coach_.plan.size(); ++i) {
        State st = State::Idle;
        if (i < coach_.dashes.size()) {
            const auto& r = coach_.dashes[i];
            st = !r.good() || r.dir != r.expected ? State::Bad : r.slideMissed || (i == 0 && coach_.noseSoon) ? State::Partial : State::Good;
        } else if (i == coach_.dashes.size() && leaned && (steered || !turning)) st = over ? State::Bad : State::Current;
        h.tiles.push_back({ Icon::Dash, coach_.plan[i], st });
    }

    if (phase_ == Phase::Ready) {
        h.title = Tr(Str::HoldGas);
        h.detail = "{G}";
        h.note = Tr(Str::Recipe, DirText(lean));
    } else if (over) {
        if (coach_.succeeded() && !coach_.partial()) Say(h, Tr(Str::CleanChain, Num(coach_.topSpeed)), Tone::Good);
        else Say(h, ReviewText(coach_, h, leanWas), coach_.succeeded() ? Tone::Wait : Tone::Bad);
        h.note = progress_;
        if (Waiting() && miss_ == Miss::Key) h.note += (h.note.empty() ? "" : "\n") + Tr(Str::PressAny);
    } else if (coach_.fault != DashCoach::Fault::None) {
        Say(h, ReviewText(coach_, h, leanWas), Tone::Bad);
    } else if (!jumped) {
        h.icon = Icon::Jump;
        Say(h, Tr(Str::DoJump, DirText(lean)), Tone::Info);
    } else if (!dashed && !coach_.landed && !coach_.cue && live_.DodgeForward > 0.5f && coach_.pushTicks >= DashCoach::kNoseTicks / 2) {
        h.icon = Icon::None;
        Say(h, Tr(Str::StickSoon, DirText(Dir::F)), Tone::Bad);
    } else if (next == Dir::None) {
        Say(h, Tr(Str::LandIt), Tone::Good);
        if (turning) h.detail.clear();
    } else if (coach_.cue) {
        h.icon = Icon::Dash;
        h.dir = next;
        Say(h, Tr(Str::DashNow, DirText(next)), Tone::Go);
    } else if (!dashed && !leaned) {
        h.icon = Icon::Lean;
        h.dir = lean;
        Say(h, Tr(Str::DoLean, DirText(lean), LeanKeys(lean)), Tone::Info);
    } else if (!dashed && tooFar && !coach_.landed) {
        h.icon = Icon::Lean;
        h.dir = lean == Dir::L ? Dir::R : Dir::L;
        Say(h, Tr(Str::LeanTooFar, LeanKeys(h.dir)), Tone::Wait);
    } else if (!dashed && turning && !steered && std::fabs(live_.Roll) < 0.3f) {
        h.icon = Icon::Steer;
        h.dir = turn;
        Say(h, Tr(Str::DemoSteer, DirText(turn)), Tone::Info);
    } else if (!dashed) {
        h.icon = Icon::Dash;
        h.dir = next;
        Say(h, Tr(Str::LeanOk, DirText(next)), Tone::Wait);
    } else {
        h.icon = Icon::Dash;
        h.dir = next;
        if (turning && next == turn) Say(h, Tr(Str::TurnHold, DirText(turn)), Tone::Wait);
        else if (turning) Say(h, Tr(Str::TurnRelease, DirText(next), DirText(turn)), Tone::Neutral);
        else if (coach_.ready && coach_.mustRockBack(next, liveRoll_)) Say(h, Tr(Str::WaitRock), Tone::Wait);
        else Say(h, Tr(Str::NextDash, DirText(next)), Tone::Neutral);
    }
}
