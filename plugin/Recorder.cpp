// Recording a mechanic in Free Play and playing it back in the game. Game thread, unless said otherwise.
#include <windows.h>

#include "TitanTrainer.h"
#include "Reflect.h"
#include "bakkesmod/wrappers/GameObject/CameraSettingsActorWrapper.h"
#include "VideoExport.h"
#include "imgui/imgui.h"
#include <d3d11.h>
#include "bakkesmod/wrappers/GameObject/CarComponent/BoostWrapper.h"

#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;
using Lang::Str;
using Lang::Tr;
using Rec::Sample;

namespace {

constexpr size_t kKept = Rec::kKeptSeconds * Rec::kRate, kBlock = Rec::kJournalSeconds * Rec::kRate;
using Rec::kShortest;
// Moving in a recording with left and right: always at the same speed, in seconds per second.
constexpr float kSeekSpeed = 4.0f, kSeekFine = 0.25f, kSeekFast = 20.0f;
constexpr double kSeekDelay = 0.22;       // a shorter press is one step
constexpr double kHoldSeconds = 0.8;      // the key held this long records
constexpr float kRates[] = { 0.1f, 0.25f, 0.5f, 1.0f };

// From the physics, not from the actor: that one is moved a little to look smooth on the screen.
void Put(Sample& s, int at, RBActorWrapper a) {
    const RBState b = a.GetRBState();
    const Vector p = b.Location, v = b.LinearVelocity, w = b.AngularVelocity;
    const Rotator r = QuatToRotator(b.Quaternion);
    const float f[] = { p.X, p.Y, p.Z, 0, 0, 0, v.X, v.Y, v.Z, w.X, w.Y, w.Z };
    for (int i = 0; i < 12; ++i) s.set(static_cast<Rec::Col>(at + i), f[i]);
    const int turn[] = { r.Pitch, r.Yaw, r.Roll };
    for (int i = 0; i < 3; ++i) s.v[at + 3 + i] = static_cast<int16_t>(turn[i]);
}

void Pose(const Sample& s, int at, ActorWrapper a, float rate) {
    auto v = [&](int i, float k = 1.0f) { return Vector{ s.get(static_cast<Rec::Col>(at + i)) * k, s.get(static_cast<Rec::Col>(at + i + 1)) * k, s.get(static_cast<Rec::Col>(at + i + 2)) * k }; };
    a.SetLocation(v(0));
    a.SetRotation(Rotator{ s.v[at + 3], s.v[at + 4], s.v[at + 5] });
    a.SetVelocity(v(6, rate));
    a.SetAngularVelocity(v(9, rate), false);
}

bool ReadFile(const fs::path& path, std::string& out, size_t most = Rec::kMaxFile) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    std::ifstream in(path, std::ios::binary);
    if (ec || !in) return false;
    out.resize(static_cast<size_t>(std::min<uintmax_t>(size, most)));
    in.read(out.data(), static_cast<std::streamsize>(out.size()));
    return in.gcount() == static_cast<std::streamsize>(out.size());
}

// Beside the old file first: a crash must not lose it.
bool WriteFile(const fs::path& path, const std::string& data) {
    fs::path part = path;
    part += ".part";
    std::ofstream out(part, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    std::error_code ec;
    if (out) fs::rename(part, path, ec);
    return out && !ec;
}

constexpr const char* kJournal = "recording.part";

} // namespace

void TitanTrainer::LoadTakes() {
    std::vector<Saved> found;
    std::error_code ec;
    fs::create_directories(takesDir_, ec);
    for (const auto& e : fs::directory_iterator(takesDir_, ec)) {
        if (e.path().extension() != ".ttr") continue;
        Saved s;
        std::string data;
        s.path = e.path();
        if (ReadFile(s.path, data, 8 + Rec::kMaxHeader) && Rec::Decode(data, s.info, true)) {
            s.bytes = static_cast<size_t>(e.file_size(ec));
            s.film = fs::exists(FilmPath(s.path), ec);
            found.push_back(std::move(s));
        }
        else cvarManager->log("TitanTrainer: cannot read " + Text::Utf8(e.path().filename()));
    }
    for (const auto& e : fs::directory_iterator(FilmPath("x").parent_path(), ec)) { // previews whose recording is gone
        std::error_code gone;
        const bool there = fs::exists(takesDir_ / e.path().filename().replace_extension(".ttr"), gone);
        if (!there && !gone && e.path().extension() == ".mp4") fs::remove(e.path(), gone);
    }
    std::sort(found.begin(), found.end(), [](const Saved& a, const Saved& b) { return a.path > b.path; }); // the latest first
    std::lock_guard<std::mutex> lock(uiMutex_);
    takes_ = std::move(found);
}

void TitanTrainer::ToggleRecording() {
    if (recording_) { StopRecording(); return; }
    if (!inFreeplay_ || running_ || playing_) return;
    menuVisible_ = listOpen_ = false;
    StartFile();
    recBegan_ = Now();
    recording_ = true;
}

void TitanTrainer::StartFile() {
    take_ = {};
    take_.reserve(Rec::kMaxTicks); // never moved while the player drives
    takeTries_ = 1;
    takeTryAt_ = 0;
    std::error_code ec;
    fs::remove(takesDir_ / kJournal, ec);
}

// While recording, everything also goes to the disk, a few seconds at a time: small recordings one after the other,
// each after its length. If the game closes at once, the next start makes a recording of them.
void TitanTrainer::WriteJournal() {
    Rec::Take t;
    t.samples.assign(take_.end() - kBlock, take_.end());
    t.to = static_cast<int>(kBlock);
    Describe(t);
    const std::string data = Rec::Encode(t);
    std::string size;
    for (int i = 0; i < 4; ++i) size += static_cast<char>(data.size() >> (8 * i));
    std::ofstream out(takesDir_ / kJournal, std::ios::binary | std::ios::app);
    out << size << data;
}

void TitanTrainer::RecoverTake() {
    const fs::path path = takesDir_ / kJournal;
    std::string all;
    Rec::Take whole;
    if (!ReadFile(path, all, Rec::kMaxFile * 2)) return;
    for (size_t at = 0; at + 4 <= all.size();) {
        size_t size = 0;
        for (int i = 0; i < 4; ++i) size |= static_cast<size_t>(static_cast<unsigned char>(all[at + i])) << (8 * i);
        at += 4;
        Rec::Take t;
        if (size > all.size() - at || !Rec::Decode(all.substr(at, size), t) || whole.samples.size() + t.samples.size() > static_cast<size_t>(Rec::kMaxTicks)) break; // cut short by the crash
        at += size;
        std::vector<Sample> samples = std::move(whole.samples);
        samples.insert(samples.end(), t.samples.begin(), t.samples.end());
        whole = std::move(t);
        whole.samples = std::move(samples);
    }
    bool ok = true;
    if (whole.samples.size() >= static_cast<size_t>(kShortest)) {
        whole.to = static_cast<int>(whole.samples.size());
        ok = AddTake(whole, Str::RecName);
        cvarManager->log("TitanTrainer: recovered a recording of " + std::to_string(whole.samples.size() / Rec::kRate) + " s");
    }
    std::error_code ec;
    if (ok) fs::remove(path, ec);
}

void TitanTrainer::StopRecording() {
    if (!recording_.exchange(false)) return;
    SaveTake(take_);
    take_ = {};
}

// The last seconds, played before anybody thought of recording.
void TitanTrainer::KeepLast() {
    std::vector<Sample> last(kept_.begin() + keptAt_, kept_.end());
    last.insert(last.end(), kept_.begin(), kept_.begin() + keptAt_);
    SaveTake(last);
}

bool TitanTrainer::SaveTake(const std::vector<Sample>& samples) {
    Rec::Take t;
    std::error_code ec;
    bool ok = true;
    if (samples.size() >= static_cast<size_t>(kShortest)) { // else a double press
        t.samples = samples;
        t.to = static_cast<int>(samples.size());
        Describe(t);
        ok = AddTake(t, Str::RecName);
    }
    if (ok && recording_ == false) fs::remove(takesDir_ / kJournal, ec);
    return ok;
}

void TitanTrainer::Describe(Rec::Take& t) {
    t.map = gameWrapper->GetCurrentMap();
    t.plugin = TITAN_TRAINER_VERSION;
    t.game = gameWrapper->GetPsyBuildID();
    t.device = usingPad_ ? "controller" : "keyboard";
    if (CarWrapper car = gameWrapper->GetLocalCar(); !car.IsNull()) t.body = car.GetLoadoutBody();
    const GamepadSettings g = gameWrapper->GetSettings().GetGamepadSettings();
    t.deadzone = g.ControllerDeadzone; t.dodgeDeadzone = g.DodgeInputThreshold; t.steering = g.SteeringSensitivity; t.airSteering = g.AirControlSensitivity;
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
    t.created = text;
}

// Names it, writes it and shows it at the top of the list.
bool TitanTrainer::AddTake(Rec::Take& t, Str name) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    char text[32];
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &local);
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        auto taken = [&](const std::string& n) { return std::any_of(takes_.begin(), takes_.end(), [&](const Saved& s) { return s.info.name == n; }); };
        for (int i = 1 + static_cast<int>(std::count_if(takes_.begin(), takes_.end(), [&](const Saved& s) { return s.info.clip == t.clip; })); t.name.empty() || taken(t.name); ++i) t.name = Tr(name, std::to_string(i));
    }
    fs::path path;
    std::error_code ec;
    for (int i = 0; path.empty() || fs::exists(path, ec); ++i) path = takesDir_ / (text + (i ? "-" + std::to_string(i) : std::string()) + ".ttr");
    const std::string data = Rec::Encode(t);
    const bool ok = WriteFile(path, data);
    cvarManager->log(ok ? "TitanTrainer: recorded " + std::to_string(t.samples.size()) + " ticks, " + std::to_string(data.size()) + " bytes" : "TitanTrainer: cannot write " + Text::Utf8(path.filename()));
    LoadTakes();
    std::lock_guard<std::mutex> lock(uiMutex_);
    takeSelected_ = 0;
    recNote_ = Tr(ok ? Str::RecSaved : Str::RecFailed, t.name);
    recNoteUntil_ = Now() + 3.5;
    recNoteBad_ = !ok;
    openTakes_ = ok;
    return ok;
}

bool TitanTrainer::LoadTake(const fs::path& path, Rec::Take& out) {
    std::string data;
    return ReadFile(path, data) && Rec::Decode(data, out);
}

void TitanTrainer::RenameTake(const fs::path& path, const std::string& name) {
    Rec::Take t;
    const std::string clean = Text::Clean(name, Rec::kNameLetters);
    if (clean.empty() || !LoadTake(path, t) || t.name == clean) return;
    t.name = clean;
    WriteFile(path, Rec::Encode(t));
    LoadTakes();
}

void TitanTrainer::DeleteTake(const fs::path& path) {
    std::error_code ec;
    fs::remove(path, ec);
    fs::remove(FilmPath(path), ec);
    UnshareTake(path);
    LoadTakes();
}

// After the menu and the lessons have had their say, so that it holds what the car really got.
void TitanTrainer::RecordTick(CarWrapper car, const ControllerInput& in) {
    const bool newCar = recCar_ && recCar_ != car.memory_address;
    recCar_ = car.memory_address;
    Sample s;
    int state = newCar ? Rec::NewCar : 0;
    Put(s, Rec::X, RBActorWrapper(car.memory_address));
    ServerWrapper game = gameWrapper->GetCurrentGameState();
    BallWrapper ball = game.IsNull() ? BallWrapper(0) : game.GetBall();
    if (!ball.IsNull()) Put(s, Rec::BallX, RBActorWrapper(ball.memory_address));
    else {
        state |= Rec::NoBall;
        const std::vector<Sample>& before = recording_ && !take_.empty() ? take_ : kept_;
        if (!before.empty()) std::copy_n(before[recording_ && !take_.empty() ? before.size() - 1 : (keptAt_ + before.size() - 1) % before.size()].v.begin() + Rec::BallX, 12, s.v.begin() + Rec::BallX);
    }
    const float sticks[] = { in.Throttle, in.Steer, in.Pitch, in.Yaw, in.Roll, in.DodgeForward, in.DodgeStrafe };
    for (int i = 0; i < 7; ++i) s.set(static_cast<Rec::Col>(Rec::Throttle + i), sticks[i]);
    s.v[Rec::Buttons] = (in.Jump ? Rec::Jump : 0) | (in.Handbrake ? Rec::Handbrake : 0) | (in.ActivateBoost ? Rec::ActivateBoost : 0) | (in.HoldingBoost ? Rec::HoldingBoost : 0) | (in.Jumped ? Rec::Jumped : 0);
    if (BoostWrapper boost = car.GetBoostComponent(); !boost.IsNull()) s.set(Rec::Boost, boost.GetCurrentBoostAmount());
    state |= (car.GetbOnGround() ? Rec::OnGround : 0) | (car.GetbJumped() ? Rec::HasJumped : 0) | (car.GetbDoubleJumped() ? Rec::DoubleJumped : 0) | (car.IsDodging() ? Rec::Dodging : 0);
    if (const int cam = BallCam(car); cam >= 0) state |= cam ? Rec::BallCam : Rec::CarCam;
    s.v[Rec::State] = state;
    s.v[Rec::Contacts] = car.GetNumWheelContacts();

    if (kept_.size() < kKept) kept_.push_back(s);
    else { kept_[keptAt_] = s; keptAt_ = (keptAt_ + 1) % kKept; }
    keptTicks_ = static_cast<int>(kept_.size());
    if (!recording_) return;
    if (!take_.empty() && Rec::Reset(take_.back(), s)) { // same rule as Rec::Tries
        if (take_.size() - takeTryAt_ >= static_cast<size_t>(kShortest)) ++takeTries_;
        takeTryAt_ = take_.size();
    }
    take_.push_back(s);
    if (take_.size() % kBlock == 0) WriteJournal();
    if (take_.size() >= static_cast<size_t>(Rec::kMaxTicks) && SaveTake(take_)) StartFile(); // goes on in another one
    else if (take_.size() >= static_cast<size_t>(Rec::kMaxTicks)) StopRecording();
}

void TitanTrainer::ForgetLast() {
    kept_.clear();
    keptAt_ = 0;
    keptTicks_ = 0;
    recCar_ = 0;
}

// ---------------------------------------------------------------------------
// Playing one back: the car and the ball are put where they were on every tick, with the player's own commands, so
// that the engine, the boost and the wheels sound and look as they did.
// ---------------------------------------------------------------------------

int TitanTrainer::BallCam(CarWrapper car) {
    PriWrapper pri = car.GetPRI();
    if (pri.IsNull()) return -1;
    CameraSettingsActorWrapper cam = pri.GetPersistentCamera();
    return cam ? (cam.GetUsingSecondaryCamera() ? 1 : 0) : -1;
}

void TitanTrainer::SetBallCam(CarWrapper car, int on) {
    if (on < 0 || BallCam(car) == on || BallCam(car) < 0) return;
    car.GetPRI().GetPersistentCamera().SetUsingSecondaryCamera(on == 1);
}

void TitanTrainer::PlayTake(const fs::path& path, int from) {
    Rec::Take t;
    if (!inFreeplay_) return;
    if (!LoadTake(path, t)) { // deleted or damaged since the list was made
        LoadTakes();
        std::lock_guard<std::mutex> lock(uiMutex_);
        takeSelected_ = -1; // back to the list
        recNote_ = Tr(Str::RecMissing);
        recNoteUntil_ = Now() + 6.0;
        recNoteBad_ = true;
        return;
    }
    if (running_) Stop();
    StopRecording();
    shown_ = std::move(t);
    shownPath_ = path;
    tries_ = std::make_shared<const std::vector<int>>(Rec::Tries(shown_.samples));
    // A long one opens on its last try: players stop once they have made it.
    const int count = static_cast<int>(shown_.samples.size());
    if (from >= 0) shown_.from = from;
    else if (count > Rec::kZoomSeconds * Rec::kRate)
        for (int start : *tries_) if (start <= count - Rec::kRate) shown_.from = start; // not a reset at the very end: nothing to see after it
    Rec::SetStart(shown_.from, count, shown_.from, shown_.to);
    playAt_ = shown_.from;
    playRate_ = 1.0f;
    playMoving_ = true;
    playerHidden_ = playerMoving_ = false;
    seekSince_ = 0.0;
    seekMoving_ = false;
    heldBall_.set = heldCar_.set = false; // where they were before the menu does not matter any more
    TakeNav();
    playing_ = true;
    menuVisible_ = listOpen_ = false;
}

void TitanTrainer::StopPlaying(bool backToMenu) {
    if (!playing_.exchange(false)) return;
    shown_ = {};
    tries_.reset();
    ForgetLast();
    holdButtons_ = 7; // all of them
    if (backToMenu) { TakeNav(); keepPage_ = true; menuKeyArmed_ = false; menuOpenedAt_ = Now(); menuVisible_ = true; }
}

void TitanTrainer::PlayTick(CarWrapper car, ControllerInput& input) {
    ReadStick(StickSide(input), input.DodgeForward);
    const int last = static_cast<int>(shown_.samples.size()) - 1, end = export_ != Export::None ? std::min(shown_.to, last + 1) - 1 : last;
    const float rate = playMoving_ ? playRate_ : 0.0f;
    if (heldBallCam_ < 0) heldBallCam_ = BallCam(car); // given back afterwards
    Show(car, shown_, playAt_, rate, input);
    if (!playMoving_) return;
    playAt_ += rate;
    if (playAt_ >= end) { playAt_ = end; playMoving_ = false; }
}

// One moment of a recording in the game, with the player's commands if it is moving.
void TitanTrainer::Show(CarWrapper car, const Rec::Take& t, double at, float rate, ControllerInput& input) {
    const int last = static_cast<int>(t.samples.size()) - 1, i = std::clamp(static_cast<int>(at), 0, last);
    const Sample s = Rec::Blend(t.samples[i], t.samples[std::min(i + 1, last)], static_cast<float>(at - i));
    Pose(s, Rec::X, ActorWrapper(car.memory_address), rate);
    if (ServerWrapper game = gameWrapper->GetCurrentGameState(); !game.IsNull())
        if (BallWrapper ball = game.GetBall(); !ball.IsNull()) {
            CloseGoals(game);
            if (!(s.v[Rec::State] & Rec::NoBall)) Pose(s, Rec::BallX, ActorWrapper(ball.memory_address), rate);
            leftBall_ = ball.GetLocation();
        }
    if (const int state = s.v[Rec::State]; state & (Rec::BallCam | Rec::CarCam)) SetBallCam(car, state & Rec::BallCam ? 1 : 0);
    input = ControllerInput{};
    if (rate <= 0.0f) return;
    float* const sticks[] = { &input.Throttle, &input.Steer, &input.Pitch, &input.Yaw, &input.Roll, &input.DodgeForward, &input.DodgeStrafe };
    for (int k = 0; k < 7; ++k) *sticks[k] = s.get(static_cast<Rec::Col>(Rec::Throttle + k));
    const int b = s.v[Rec::Buttons];
    input.Jump = (b & Rec::Jump) != 0; input.Handbrake = (b & Rec::Handbrake) != 0; input.ActivateBoost = (b & Rec::ActivateBoost) != 0;
    input.HoldingBoost = (b & Rec::HoldingBoost) != 0; input.Jumped = (b & Rec::Jumped) != 0;
    if (BoostWrapper boost = car.GetBoostComponent(); !boost.IsNull()) boost.SetCurrentBoostAmount(s.get(Rec::Boost));
}

constexpr float kGoalLine = 5030.0f; // the centre of a ball against the back wall

// While a recording moves the ball, the goals of the arena are off: a shot seen again would be scored again, with the
// game's own replay in the middle. Only the goals of the running game are written to, never an address kept from before.
void TitanTrainer::CloseGoals(ServerWrapper game) {
    ArrayWrapper<GoalWrapper> goals = game.GetGoals();
    for (int i = 0; i < goals.Count(); ++i) {
        const uintptr_t goal = goals.Get(i).memory_address;
        if (Reflect::SetFlag(*gameWrapper, goal, "bEnabled", false)) closedGoals_.insert(goal);
    }
}

// Physics tick, once the player drives again. A ball that the recording left in the net does not count: it has to come out first.
void TitanTrainer::OpenGoals(bool now) {
    if (closedGoals_.empty()) return;
    ServerWrapper game = gameWrapper->GetCurrentGameState();
    if (game.IsNull()) return;
    if (BallWrapper ball = game.GetBall(); !now && !ball.IsNull()) {
        const Vector at = ball.GetLocation(), moved = at - leftBall_;
        if (std::fabs(at.Y) > kGoalLine || moved.magnitude() < 600.0f) return; // the second one also for hoops, inside the field
    }
    ArrayWrapper<GoalWrapper> goals = game.GetGoals();
    for (int i = 0; i < goals.Count(); ++i)
        if (const uintptr_t goal = goals.Get(i).memory_address; closedGoals_.count(goal)) Reflect::SetFlag(*gameWrapper, goal, "bEnabled", true);
    closedGoals_.clear();
}

// Physics tick, menu open. True: the car is in the clip being filmed.
bool TitanTrainer::FilmTick(CarWrapper car, ControllerInput& input) {
    if (!film_.on || film_.cancelled || (film_.started && !film_.moving && film_.at > film_.take.from)) return false; // the end is saved: back to where the player was
    Show(car, film_.take, film_.at, film_.moving ? 1.0f : 0.0f, input);
    if (film_.moving) filmClock_ = (film_.at + 1 - film_.take.from) / Rec::kRate;
    if (film_.moving && ++film_.at >= film_.take.to - 1) { film_.moving = false; FilmSpeed(0.0f); VideoExport::Stop(); }
    return true;
}

// Game thread, every frame.
void TitanTrainer::FilmFrame() {
    fs::path wanted;
    const double now = Now();
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        if (now - filmAsked_ < 0.5) wanted = filmWanted_;
        filmDone_ = film_.on && film_.started ? static_cast<float>((film_.at - film_.take.from) / std::max(1, film_.take.to - film_.take.from)) : 0.0f;
    }
    const bool may = menuVisible_ && inFreeplay_ && !running_ && !playing_ && !recording_ && export_ == Export::None && !gameWrapper->IsPaused();
    if (!film_.on) {
        if (!may || wanted.empty()) return;
        film_ = {};
        const bool ok = LoadTake(wanted, film_.take) && !film_.take.samples.empty();
        film_.path = wanted;
        if (!ok) { EndFilm(false); return; }
        film_.on = true;
        film_.at = film_.take.from;
        film_.since = now;
        std::lock_guard<std::mutex> lock(uiMutex_);
        filmNow_ = wanted;
        return;
    }
    if (!film_.started) {
        if (!may) { film_ = {}; std::lock_guard<std::mutex> lock(uiMutex_); filmNow_.clear(); return; }
        if (now - film_.since < 0.4) return; // the camera needs a moment to get there
        VideoExport::Settings to;
        to.file = FilmPath(film_.path);
        to.height = 360;
        to.fps = 24;
        to.bitrate = 1'500'000;
        to.sound = false;
        to.clock = &filmClock_;
        filmClock_ = 0.0;
        std::error_code ec;
        fs::create_directories(to.file.parent_path(), ec);
        std::string error;
        if (!VideoExport::Start(to, error)) { cvarManager->log("Preview: " + error); EndFilm(false); return; }
        film_.started = filming_ = true;
        return;
    }
    // The whole game runs faster meanwhile, as much as the pictures it draws allow for a preview at 24 fps.
    if (film_.last > 0.0) film_.step += (std::min(now - film_.last, 0.1) - film_.step) * 0.1;
    film_.last = now;
    if (film_.moving) if (const float speed = static_cast<float>(std::clamp(1.0 / film_.step / 25.0, 1.5, 8.0)); std::fabs(speed - film_.speed) > 0.2f) FilmSpeed(film_.speed = speed);
    const VideoExport::Info v = VideoExport::Status();
    if (v.state == VideoExport::State::Done || v.state == VideoExport::State::Failed) {
        if (v.state == VideoExport::State::Failed && !film_.cancelled) cvarManager->log("Preview: " + v.error);
        EndFilm(v.state == VideoExport::State::Done && !film_.cancelled);
    } else if (!may && !film_.cancelled && v.state != VideoExport::State::Finishing) { // the player has something better to do
        film_.cancelled = true;
        film_.moving = false;
        FilmSpeed(0.0f);
        VideoExport::Stop();
    } else if (v.state == VideoExport::State::Recording && !film_.moving && film_.at == film_.take.from) film_.moving = true;
}

// Straight in the game: the BakkesMod setting would be written in the player's file. 0: back to that setting.
void TitanTrainer::FilmSpeed(float speed) {
    if (!gameWrapper->IsInFreeplay()) return;
    if (speed <= 0.0f) {
        CVarWrapper usual = cvarManager->getCvar("sv_soccar_gamespeed");
        speed = usual.IsNull() || usual.getFloatValue() <= 0.0f ? 1.0f : usual.getFloatValue();
    }
    if (ServerWrapper game = gameWrapper->GetCurrentGameState(); !game.IsNull()) game.SetGameSpeed(speed);
}

void TitanTrainer::EndFilm(bool keep) {
    if (film_.started) FilmSpeed(0.0f);
    const fs::path path = film_.path, file = FilmPath(path);
    const bool cancelled = film_.cancelled;
    film_ = {};
    filming_ = false;
    std::error_code ec;
    std::lock_guard<std::mutex> lock(uiMutex_);
    filmNow_.clear();
    const auto it = std::find_if(takes_.begin(), takes_.end(), [&](const Saved& s) { return s.path == path; });
    if (!keep || it == takes_.end()) fs::remove(file, ec); // or deleted meanwhile
    else it->film = true;
    if (!keep && !cancelled) filmFailed_.insert(path); // not again until the plugin is loaded again
}

void TitanTrainer::PlayerKey(Nav n) {
    if (!playing_) return;
    if (export_ != Export::None) { if (n == Nav::Back) exportCancelled_ = true; return; }
    const int count = static_cast<int>(shown_.samples.size());
    int rate = 0;
    for (int i = 0; i < static_cast<int>(std::size(kRates)); ++i) if (kRates[i] <= playRate_ + 0.01f) rate = i;
    switch (n) {
    case Nav::Accept:
        if (!playMoving_ && playAt_ >= count - 1.5) playAt_ = shown_.from;
        playMoving_ = !playMoving_;
        break;
    // One press: a single tick, or a second with the fast key. Held: SeekFrame.
    case Nav::Left: case Nav::Right: SeekTake(std::floor(playAt_) + (n == Nav::Left ? -1 : 1) * (padFast_ || keyFast_ ? Rec::kRate : playMoving_ ? Rec::kRate / 2 : 1)); break;
    case Nav::Usual: playRate_ = kRates[rate ? rate - 1 : static_cast<int>(std::size(kRates)) - 1]; break;
    case Nav::PrevTab: MoveEdge(false, static_cast<int>(playAt_)); break;
    case Nav::NextTab: MoveEdge(true, static_cast<int>(playAt_) + 1); break;
    case Nav::Up: case Nav::Down: { // another try, from its start
        const std::vector<int>& at = *tries_;
        int i = static_cast<int>(std::upper_bound(at.begin(), at.end(), static_cast<int>(playAt_)) - at.begin()) - 1;
        if (n == Nav::Down) ++i;
        else if (i >= 0 && playAt_ - at[i] < Rec::kRate) --i; // else back to the start of this one
        if (i >= static_cast<int>(at.size())) break;
        i = std::max(i, 0);
        shown_.to = i + 1 < static_cast<int>(at.size()) ? at[i + 1] : count;
        Rec::SetStart(at[i], count, shown_.from, shown_.to);
        playAt_ = shown_.from;
        playMoving_ = true;
        break;
    }
    case Nav::Hide: MakeClip(); break;
    case Nav::Back: StopPlaying(true); break;
    default: break;
    }
}

void TitanTrainer::MoveEdge(bool end, int tick) {
    if (!playing_ || export_ != Export::None) return;
    (end ? Rec::SetEnd : Rec::SetStart)(tick, static_cast<int>(shown_.samples.size()), shown_.from, shown_.to);
}

// Every frame: left or right held.
void TitanTrainer::SeekFrame() {
    const bool may = playing_ && export_ == Export::None && !playerMoving_;
    int dir = may ? keySeek_.load() : 0;
    if (may && !dir) {
        const auto held = [this](Nav n) { return padHeld_[static_cast<int>(n)] || stickNav_ == static_cast<int>(n); };
        dir = (held(Nav::Right) ? 1 : 0) - (held(Nav::Left) ? 1 : 0);
    }
    const double now = Now();
    if (!dir) {
        if (seekMoving_ && seekResume_ && playing_) playMoving_ = true;
        seekMoving_ = false;
        seekSince_ = 0.0;
        return;
    }
    if (seekSince_ == 0.0) seekSince_ = now;
    if (!seekMoving_) {
        if (now - seekSince_ < kSeekDelay) return;
        seekMoving_ = true;
        seekResume_ = playMoving_;
        seekLast_ = now;
        playMoving_ = false;
    }
    const float speed = padFast_ || keyFast_ ? kSeekFast : padFine_ || keyFine_ ? kSeekFine : kSeekSpeed;
    SeekTake(playAt_ + dir * speed * Rec::kRate * std::min(0.1, now - seekLast_));
    seekLast_ = now;
}

// Every frame. The key that records may have to be held, and may be the one of the menu: held it records, and pressed
// it opens the menu, but only once it is up. Nothing opens while the player holds it.
void TitanTrainer::RecordButton() {
    const double now = Now();
    if (!MenuKeyDown() && now - menuOpenedAt_ > 0.15) ignoreMenuKey_ = false; // the shortcut may come before its key
    if (recPress_.on) {
        recHold_ = static_cast<float>(std::clamp((now - recPress_.since) / kHoldSeconds, 0.0, 1.0));
        if (recPress_.shared) recUsed_ = now;
        if (UiOpen() || !inFreeplay_ || running_ || gameWrapper->IsPaused()) recPress_.on = false;
        else if (!RecordKeyDown(recPress_.pad)) {
            recPress_.on = false;
            if (recPress_.shared) ToggleMenu();
        } else if (recHold_ >= 1.0f) {
            recPress_.on = false;
            recWait_ = recPress_.shared;
            ToggleRecording();
        }
    }
    if (!recPress_.on) recHold_ = 0.0f;
    if (recWait_) {
        if (RecordKeyDown(recPress_.pad)) recUsed_ = now;
        else recWait_ = false;
    }
    if (menuAsked_ == 0.0) return;
    if (recPress_.on || now - recUsed_ < 0.15) menuAsked_ = 0.0; // the same press
    else if (now - menuAsked_ > 0.1) { menuAsked_ = 0.0; ToggleMenu(); } // asked for in another way
}

// The chosen part becomes a recording of its own; the long one stays as it is.
void TitanTrainer::MakeClip() {
    if (export_ != Export::None) return;
    Rec::Take t = shown_;
    t.samples.assign(shown_.samples.begin() + shown_.from, shown_.samples.begin() + shown_.to);
    t.to = shown_.to - shown_.from;
    t.from = 0;
    t.clip = true;
    t.name.clear();
    const fs::path source = shownPath_;
    const int after = shown_.to;
    if (!AddTake(t, Str::RecClipName)) return;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        openTakes_ = false;
        clipPath_ = takes_.empty() ? fs::path() : takes_[0].path;
        clipSource_ = source;
        clipSourceAt_ = after;
        page_ = Page::Take; // the clip, ready to be shared
    }
    StopPlaying(true);
}

// Render thread.
void TitanTrainer::FilmPicture() {
    ID3D11Device* device = nullptr;
    if (auto* font = static_cast<ID3D11ShaderResourceView*>(ImGui::GetIO().Fonts->TexID)) font->GetDevice(&device);
    if (!device) return;
    VideoExport::Frame(device);
    device->Release();
}

// Anywhere in the recording, also outside the chosen part.
void TitanTrainer::SeekTake(double tick) {
    if (!playing_) return;
    const double last = static_cast<double>(shown_.samples.size()) - 1;
    playAt_ = std::clamp(tick, 0.0, last);
    if (playAt_ >= last) playMoving_ = false;
}
