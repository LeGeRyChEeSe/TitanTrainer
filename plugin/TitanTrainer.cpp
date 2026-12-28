#include "TitanTrainer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <sstream>

namespace fs = std::filesystem;

BAKKESMOD_PLUGIN(
    TitanTrainer,
    "TitanTrainer",
    TITAN_TRAINER_VERSION,
    PLUGINTYPE_FREEPLAY | PLUGINTYPE_CUSTOM_TRAINING
)

namespace {

uint64_t NowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count()
    );
}

Rotator RadiansToRotator(float pitch, float yaw, float roll) {
    constexpr float RAD_TO_UNREAL = 32768.0f / 3.14159265358979f;
    return Rotator{
        static_cast<int>(pitch * RAD_TO_UNREAL),
        static_cast<int>(yaw * RAD_TO_UNREAL),
        static_cast<int>(roll * RAD_TO_UNREAL)
    };
}

float ComputeAngleDiffRad(float a, float b) {
    constexpr float PI = 3.14159265358979f;
    float d = a - b;
    while (d > PI) d -= 2.0f * PI;
    while (d < -PI) d += 2.0f * PI;
    return std::fabs(d);
}

} // namespace

void TitanTrainer::onLoad() {
    drillsDir_ = gameWrapper->GetDataFolder().string() + "\\TitanTrainer\\drills";
    LoadDrillsFromDisk();
    RegisterCommandsAndCvars();

    gameWrapper->RegisterDrawable(
        std::bind(&TitanTrainer::RenderCanvas, this, std::placeholders::_1)
    );

    // Keep state clean if user leaves Free Play
    gameWrapper->HookEvent(
        "Function TAGame.GameEvent_Soccar_TA.Destroyed",
        [this](std::string) {
            if (isRunning_) {
                StopDrill();
            }
        }
    );

    cvarManager->log(
        std::string("TitanTrainer v") + TITAN_TRAINER_VERSION +
        " loaded (" + std::to_string(drills_.size()) + " drills found)."
    );
}

void TitanTrainer::onUnload() {
    if (isRunning_) {
        ApplyGameSpeed(1.0f);
    }
    isRunning_ = false;
    isPaused_ = false;
}

void TitanTrainer::RegisterCommandsAndCvars() {
    cvarManager->registerNotifier(
        "tt_restart",
        [this](std::vector<std::string>) { RestartCurrentDrill(); },
        "Restart current TitanTrainer drill",
        PERMISSION_ALL
    );
    cvarManager->registerNotifier(
        "tt_next",
        [this](std::vector<std::string>) { NextDrill(); },
        "Switch to next TitanTrainer drill",
        PERMISSION_ALL
    );
    cvarManager->registerNotifier(
        "tt_prev",
        [this](std::vector<std::string>) { PrevDrill(); },
        "Switch to previous TitanTrainer drill",
        PERMISSION_ALL
    );
    cvarManager->registerNotifier(
        "tt_pause",
        [this](std::vector<std::string>) { TogglePause(); },
        "Toggle pause / resume on current TitanTrainer step",
        PERMISSION_ALL
    );
    cvarManager->registerNotifier(
        "tt_slower",
        [this](std::vector<std::string>) { AdjustSpeed(-0.10f); },
        "Decrease TitanTrainer playback speed by 0.10x",
        PERMISSION_ALL
    );
    cvarManager->registerNotifier(
        "tt_faster",
        [this](std::vector<std::string>) { AdjustSpeed(+0.10f); },
        "Increase TitanTrainer playback speed by 0.10x",
        PERMISSION_ALL
    );
    cvarManager->registerNotifier(
        "tt_stop",
        [this](std::vector<std::string>) { StopDrill(); },
        "Stop active TitanTrainer drill and restore 1.0x speed",
        PERMISSION_ALL
    );
    cvarManager->registerNotifier(
        "tt_reload",
        [this](std::vector<std::string>) { LoadDrillsFromDisk(); },
        "Reload TitanTrainer drill JSON files from disk",
        PERMISSION_ALL
    );
}

void TitanTrainer::LoadDrillsFromDisk() {
    drills_.clear();
    std::error_code ec;
    if (!fs::exists(drillsDir_, ec)) {
        statusBanner_ = "Drill folder missing: " + drillsDir_;
        return;
    }

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(drillsDir_, ec)) {
        if (!entry.is_regular_file()) continue;
        const auto& p = entry.path();
        if (p.extension() == ".json" && p.filename() != "index.json") {
            files.push_back(p);
        }
    }
    std::sort(files.begin(), files.end());

    for (const auto& p : files) {
        TitanTrainerData::Drill d;
        if (TitanTrainerData::LoadDrillFromFile(p.string(), d)) {
            drills_.push_back(std::move(d));
        }
    }

    if (selectedDrillIndex_ >= static_cast<int>(drills_.size())) {
        selectedDrillIndex_ = 0;
    }

    statusBanner_ = "Loaded " + std::to_string(drills_.size()) + " drills.";
}

void TitanTrainer::ApplyGameSpeed(float speed) {
    float clamped = std::clamp(speed, 0.0f, 1.5f);
    CVarWrapper cvar = cvarManager->getCvar("sv_soccar_gamespeed");
    if (!cvar.IsNull()) {
        cvar.setValue(clamped);
    }
}

void TitanTrainer::StartDrill(int index) {
    if (drills_.empty()) {
        statusBanner_ = "No drills loaded.";
        return;
    }
    if (!gameWrapper->IsInFreeplay()) {
        statusBanner_ = "Enter Free Play first (offline mode with -noeac).";
        return;
    }

    selectedDrillIndex_ = std::clamp(index, 0, static_cast<int>(drills_.size()) - 1);
    const auto& drill = drills_[selectedDrillIndex_];
    if (drill.frames.empty()) return;

    ServerWrapper server = gameWrapper->GetCurrentGameState();
    if (server.IsNull()) return;

    CarWrapper car = gameWrapper->GetLocalCar();
    if (!car.IsNull()) {
        const auto& f0 = drill.frames.front();
        car.SetLocation(Vector{ f0.x, f0.y, f0.z + 5.0f });
        car.SetRotation(RadiansToRotator(f0.pitch, f0.yaw, f0.roll));
        car.SetVelocity(Vector{ f0.vx, f0.vy, f0.vz });
        car.SetAngularVelocity(Vector{ 0.0f, 0.0f, 0.0f }, false);

        BoostWrapper boost = car.GetBoostComponent();
        if (!boost.IsNull()) {
            boost.SetBoostAmount(std::clamp(static_cast<float>(f0.boost) / 100.0f, 0.0f, 1.0f));
        }
    }

    BallWrapper ball = server.GetBall();
    if (!ball.IsNull()) {
        ball.SetLocation(Vector{ drill.ballStart.x, drill.ballStart.y, drill.ballStart.z });
        ball.SetVelocity(Vector{ 0.0f, 0.0f, 0.0f });
        ball.SetAngularVelocity(Vector{ 0.0f, 0.0f, 0.0f }, false);
    }

    drillTime_ = 0.0f;
    lastPausedStepIndex_ = -1;
    runScoreAccum_ = 0.0f;
    runScoreSamples_ = 0;
    currentSyncScore_ = 100.0f;
    isRunning_ = true;
    isPaused_ = false;
    lastTickMs_ = NowMs();

    ApplyGameSpeed(playbackSpeed_);
    statusBanner_ = "Running: " + drill.name;
}

void TitanTrainer::RestartCurrentDrill() {
    if (!drills_.empty()) {
        StartDrill(selectedDrillIndex_);
    }
}

void TitanTrainer::StopDrill() {
    isRunning_ = false;
    isPaused_ = false;
    ApplyGameSpeed(1.0f);
    statusBanner_ = "Drill stopped (speed restored to 1.00x).";
}

void TitanTrainer::NextDrill() {
    if (drills_.empty()) return;
    int next = (selectedDrillIndex_ + 1) % static_cast<int>(drills_.size());
    StartDrill(next);
}

void TitanTrainer::PrevDrill() {
    if (drills_.empty()) return;
    int prev = (selectedDrillIndex_ - 1 + static_cast<int>(drills_.size())) %
               static_cast<int>(drills_.size());
    StartDrill(prev);
}

void TitanTrainer::TogglePause() {
    if (!isRunning_) return;
    isPaused_ = !isPaused_;
    lastTickMs_ = NowMs();
    ApplyGameSpeed(isPaused_ ? 0.001f : playbackSpeed_);
    statusBanner_ = isPaused_ ? "Paused (tt_pause to resume)" : "Resumed";
}

void TitanTrainer::AdjustSpeed(float delta) {
    playbackSpeed_ = std::clamp(playbackSpeed_ + delta, 0.20f, 1.00f);
    if (isRunning_ && !isPaused_) {
        ApplyGameSpeed(playbackSpeed_);
    }
}

void TitanTrainer::UpdateInputDeviceHeuristic(const ControllerInput& input) {
    if (inputMode_ != TitanTrainerInput::DeviceMode::Auto) return;
    // Analog fractional stick/throttle strongly indicates a controller
    auto isAnalog = [](float v) {
        float av = std::fabs(v);
        return av > 0.05f && av < 0.95f;
    };
    if (isAnalog(input.Steer) || isAnalog(input.Throttle) || isAnalog(input.Pitch)) {
        detectedInputMode_ = TitanTrainerInput::DeviceMode::Controller;
    }
}

void TitanTrainer::UpdateDrillTick() {
    if (!isRunning_ || drills_.empty()) return;
    if (!gameWrapper->IsInFreeplay()) {
        StopDrill();
        return;
    }

    uint64_t now = NowMs();
    float realDt = std::clamp(static_cast<float>(now - lastTickMs_) / 1000.0f, 0.0f, 0.1f);
    lastTickMs_ = now;

    const auto& drill = drills_[selectedDrillIndex_];

    if (!isPaused_) {
        drillTime_ += realDt * playbackSpeed_;

        // Step-by-step automatic pause at each key pedagogical checkpoint
        if (mode_ == PedagogicalMode::StepByStep) {
            for (int i = 0; i < static_cast<int>(drill.steps.size()); ++i) {
                if (i <= lastPausedStepIndex_) continue;
                float st = drill.steps[i].time;
                if (st > 0.15f && drillTime_ >= st) {
                    lastPausedStepIndex_ = i;
                    isPaused_ = true;
                    ApplyGameSpeed(0.001f);
                    statusBanner_ = "Step: " + drill.steps[i].label + " (tt_pause to continue)";
                    break;
                }
            }
        }
    }

    // Update live sync score vs. target frame
    CarWrapper car = gameWrapper->GetLocalCar();
    if (!car.IsNull()) {
        hasLiveInput_ = true;
        lastLiveInput_ = car.GetInput();
        UpdateInputDeviceHeuristic(lastLiveInput_);

        if (!isPaused_) {
            auto target = TitanTrainerData::SampleDrillFrame(drill, drillTime_);
            Vector loc = car.GetLocation();
            float dx = loc.X - target.x;
            float dy = loc.Y - target.y;
            float dz = loc.Z - target.z;
            float posErr = std::sqrt(dx * dx + dy * dy + dz * dz);

            Rotator rot = car.GetRotation();
            constexpr float UNREAL_TO_RAD = 3.14159265358979f / 32768.0f;
            float yawErr = ComputeAngleDiffRad(rot.Yaw * UNREAL_TO_RAD, target.yaw);

            float posScore = std::clamp(1.0f - (posErr / 450.0f), 0.0f, 1.0f);
            float yawScore = std::clamp(1.0f - (yawErr / 1.57f), 0.0f, 1.0f);
            float frameScore = (posScore * 0.65f + yawScore * 0.35f) * 100.0f;

            currentSyncScore_ = currentSyncScore_ * 0.85f + frameScore * 0.15f;
            runScoreAccum_ += frameScore;
            ++runScoreSamples_;
        }
    }

    // Handle drill completion
    if (drillTime_ >= drill.duration) {
        float avgRunScore = runScoreSamples_ > 0
                                ? (runScoreAccum_ / static_cast<float>(runScoreSamples_))
                                : currentSyncScore_;

        if (mode_ == PedagogicalMode::AdaptiveProgression) {
            if (avgRunScore >= 80.0f) {
                ++consecutivePasses_;
                if (consecutivePasses_ >= 2 && playbackSpeed_ < 1.0f) {
                    playbackSpeed_ = std::min(1.0f, playbackSpeed_ + 0.10f);
                    consecutivePasses_ = 0;
                    std::ostringstream oss;
                    oss << std::fixed << std::setprecision(2)
                        << "Great! Avg " << static_cast<int>(avgRunScore)
                        << "% -> Speed up to " << playbackSpeed_ << "x";
                    statusBanner_ = oss.str();
                } else {
                    statusBanner_ = "Run passed (" + std::to_string(static_cast<int>(avgRunScore)) +
                                    "%) - Streak " + std::to_string(consecutivePasses_) + "/2";
                }
            } else {
                consecutivePasses_ = 0;
                statusBanner_ = "Run finished (" + std::to_string(static_cast<int>(avgRunScore)) +
                                "%) - Try again to hit 80%!";
            }
        } else {
            statusBanner_ = "Completed (" + std::to_string(static_cast<int>(avgRunScore)) +
                            "% sync). Restarting...";
        }

        StartDrill(selectedDrillIndex_);
    }
}
