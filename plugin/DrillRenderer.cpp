#include "TitanTrainer.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace {

Vector RotateLocal(float lx, float ly, float lz, float pitch, float yaw, float roll) {
    float cp = std::cos(pitch), sp = std::sin(pitch);
    float cy = std::cos(yaw), sy = std::sin(yaw);
    float cr = std::cos(roll), sr = std::sin(roll);

    // Apply roll (X), pitch (Y), yaw (Z)
    float y1 = ly * cr - lz * sr;
    float z1 = ly * sr + lz * cr;
    float x1 = lx;

    float x2 = x1 * cp + z1 * sp;
    float z2 = -x1 * sp + z1 * cp;
    float y2 = y1;

    float x3 = x2 * cy - y2 * sy;
    float y3 = x2 * sy + y2 * cy;
    float z3 = z2;

    return Vector{ x3, y3, z3 };
}

void DrawBoxFilled(CanvasWrapper& canvas, int x, int y, int w, int h, LinearColor color) {
    canvas.SetColor(color);
    canvas.SetPosition(Vector2{ x, y });
    canvas.FillBox(Vector2{ w, h });
}

void DrawLine2D(CanvasWrapper& canvas, Vector2F a, Vector2F b, float width, LinearColor color) {
    canvas.SetColor(color);
    canvas.DrawLine(a, b, width);
}

std::string FormatFloat(float v, int precision = 2) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(precision) << v;
    return oss.str();
}

} // namespace

void TitanTrainer::RenderCanvas(CanvasWrapper canvas) {
    if (!isRunning_ || drills_.empty()) return;

    UpdateDrillTick();
    if (!isRunning_) return;

    const auto& drill = drills_[selectedDrillIndex_];
    if (drill.frames.empty()) return;

    float ghostTime = std::min(drill.duration, drillTime_ + ghostLeadSeconds_);
    auto ghostFrame = TitanTrainerData::SampleDrillFrame(drill, ghostTime);
    auto targetFrame = TitanTrainerData::SampleDrillFrame(drill, drillTime_);

    if (showTrajectory_) {
        DrawTrajectory(canvas, drill, drillTime_);
    }

    if (showGhost_) {
        LinearColor ghostColor = ghostFrame.boosting
                                     ? LinearColor{ 255.0f, 190.0f, 40.0f, 235.0f }
                                     : LinearColor{ 40.0f, 220.0f, 255.0f, 220.0f };
        DrawGhostWireframe(canvas, ghostFrame, ghostColor);
    }

    DrawHud(canvas, drill, targetFrame, lastLiveInput_, hasLiveInput_);
}

void TitanTrainer::DrawGhostWireframe(
    CanvasWrapper& canvas,
    const TitanTrainerData::DrillFrame& f,
    LinearColor color
) {
    // Approximate Octane/standard hitbox dimensions in Unreal units
    constexpr float HX = 59.0f;
    constexpr float HY = 42.0f;
    constexpr float HZ = 18.0f;

    const Vector localCorners[8] = {
        { -HX, -HY, -HZ }, { HX, -HY, -HZ }, { HX, HY, -HZ }, { -HX, HY, -HZ },
        { -HX, -HY,  HZ }, { HX, -HY,  HZ }, { HX, HY,  HZ }, { -HX, HY,  HZ }
    };

    Vector2F proj[8];
    bool valid[8];
    for (int i = 0; i < 8; ++i) {
        Vector r = RotateLocal(
            localCorners[i].X, localCorners[i].Y, localCorners[i].Z,
            f.pitch, f.yaw, f.roll
        );
        Vector world{ f.x + r.X, f.y + r.Y, f.z + r.Z };
        Vector2F p = canvas.ProjectF(world);
        proj[i] = p;
        valid[i] = (p.X >= -200.0f && p.Y >= -200.0f);
    }

    const int edges[12][2] = {
        {0, 1}, {1, 2}, {2, 3}, {3, 0},
        {4, 5}, {5, 6}, {6, 7}, {7, 4},
        {0, 4}, {1, 5}, {2, 6}, {3, 7}
    };

    for (const auto& e : edges) {
        if (valid[e[0]] && valid[e[1]]) {
            DrawLine2D(canvas, proj[e[0]], proj[e[1]], 2.2f, color);
        }
    }

    // Velocity/nose arrow for clear forward readability
    Vector center{ f.x, f.y, f.z + 8.0f };
    Vector forward = RotateLocal(115.0f, 0.0f, 0.0f, f.pitch, f.yaw, f.roll);
    Vector tip{ center.X + forward.X, center.Y + forward.Y, center.Z + forward.Z };
    Vector2F pCenter = canvas.ProjectF(center);
    Vector2F pTip = canvas.ProjectF(tip);
    DrawLine2D(canvas, pCenter, pTip, 3.0f, LinearColor{ 255.0f, 255.0f, 255.0f, 230.0f });

    // Floating [T] badge above ghost
    Vector2F badgePos = canvas.ProjectF(Vector{ f.x, f.y, f.z + 65.0f });
    canvas.SetColor(color);
    canvas.SetPosition(Vector2F{ badgePos.X - 10.0f, badgePos.Y });
    canvas.DrawString("[T]", 1.1f, 1.1f, true);
}

void TitanTrainer::DrawTrajectory(
    CanvasWrapper& canvas,
    const TitanTrainerData::Drill& drill,
    float currentTime
) {
    // Draw lookahead trajectory segments
    constexpr float STEP = 0.05f;
    float tEnd = std::min(drill.duration, currentTime + 2.4f);

    Vector2F prevProj{};
    bool hasPrev = false;

    for (float t = currentTime; t <= tEnd; t += STEP) {
        auto f = TitanTrainerData::SampleDrillFrame(drill, t);
        Vector2F p = canvas.ProjectF(Vector{ f.x, f.y, f.z });
        if (hasPrev) {
            float progress = (t - currentTime) / std::max(tEnd - currentTime, 0.01f);
            LinearColor col = f.boosting
                                  ? LinearColor{ 255.0f, 180.0f, 50.0f, 220.0f * (1.0f - progress * 0.6f) }
                                  : LinearColor{ 60.0f, 210.0f, 255.0f, 210.0f * (1.0f - progress * 0.6f) };
            DrawLine2D(canvas, prevProj, p, 2.5f, col);
        }
        prevProj = p;
        hasPrev = true;
    }

    // Numbered pedagogical step markers in 3D space
    if (showStepMarkers_) {
        for (size_t i = 0; i < drill.steps.size(); ++i) {
            const auto& st = drill.steps[i];
            if (st.time < currentTime - 0.15f) continue;
            auto f = TitanTrainerData::SampleDrillFrame(drill, st.time);
            Vector2F p = canvas.ProjectF(Vector{ f.x, f.y, f.z + 32.0f });

            LinearColor markerCol{ 255.0f, 230.0f, 80.0f, 240.0f };
            if (st.action == "jump") markerCol = LinearColor{ 120.0f, 255.0f, 120.0f, 240.0f };
            else if (st.action == "handbrake") markerCol = LinearColor{ 255.0f, 120.0f, 220.0f, 240.0f };
            else if (st.action == "boost") markerCol = LinearColor{ 255.0f, 180.0f, 50.0f, 240.0f };

            canvas.SetColor(markerCol);
            canvas.SetPosition(Vector2F{ p.X - 8.0f, p.Y - 10.0f });
            std::string tag = "(" + std::to_string(i + 1) + ") " + st.label;
            canvas.DrawString(tag, 0.95f, 0.95f, true);
        }
    }
}

void TitanTrainer::DrawHud(
    CanvasWrapper& canvas,
    const TitanTrainerData::Drill& drill,
    const TitanTrainerData::DrillFrame& target,
    const ControllerInput& liveInput,
    bool hasLiveInput
) {
    Vector2 screen = canvas.GetSize();

    // Find current active step
    int activeStepIdx = 0;
    for (int i = 0; i < static_cast<int>(drill.steps.size()); ++i) {
        if (drillTime_ >= drill.steps[i].time) {
            activeStepIdx = i;
        }
    }

    // --- Top-left pedagogical card ---
    DrawBoxFilled(canvas, 24, 24, 520, 108, LinearColor{ 10.0f, 14.0f, 22.0f, 200.0f });
    DrawBoxFilled(canvas, 24, 24, 5, 108, LinearColor{ 40.0f, 220.0f, 255.0f, 245.0f });

    canvas.SetColor(LinearColor{ 40.0f, 220.0f, 255.0f, 255.0f });
    canvas.SetPosition(Vector2{ 40, 32 });
    std::string header = "TITAN TRAINER  |  " + drill.name + "  |  " +
                         FormatFloat(playbackSpeed_, 2) + "x" + (isPaused_ ? " [PAUSED]" : "");
    canvas.DrawString(header, 1.05f, 1.05f, true);

    canvas.SetColor(LinearColor{ 240.0f, 244.0f, 250.0f, 255.0f });
    canvas.SetPosition(Vector2{ 40, 56 });
    if (!drill.steps.empty()) {
        const auto& st = drill.steps[activeStepIdx];
        std::string stepLine = "Step " + std::to_string(activeStepIdx + 1) + "/" +
                               std::to_string(drill.steps.size()) + ": " + st.label +
                               " - " + st.hint;
        canvas.DrawString(stepLine, 0.9f, 0.9f, true);
    }

    // Sync progress bar
    int syncPct = std::clamp(static_cast<int>(std::lround(currentSyncScore_)), 0, 100);
    DrawBoxFilled(canvas, 40, 84, 240, 12, LinearColor{ 40.0f, 48.0f, 62.0f, 220.0f });
    LinearColor barCol = syncPct >= 80
                             ? LinearColor{ 60.0f, 230.0f, 120.0f, 255.0f }
                             : (syncPct >= 55 ? LinearColor{ 255.0f, 200.0f, 50.0f, 255.0f }
                                              : LinearColor{ 255.0f, 95.0f, 95.0f, 255.0f });
    DrawBoxFilled(canvas, 40, 84, static_cast<int>(2.4f * syncPct), 12, barCol);

    canvas.SetColor(LinearColor{ 230.0f, 235.0f, 242.0f, 255.0f });
    canvas.SetPosition(Vector2{ 292, 82 });
    std::string stats = "Sync: " + std::to_string(syncPct) + "%  |  Time: " +
                        FormatFloat(drillTime_, 2) + "/" + FormatFloat(drill.duration, 2) + "s";
    if (mode_ == PedagogicalMode::AdaptiveProgression) {
        stats += "  |  Streak: " + std::to_string(consecutivePasses_) + "/2";
    }
    canvas.DrawString(stats, 0.9f, 0.9f, true);

    canvas.SetColor(LinearColor{ 170.0f, 190.0f, 210.0f, 255.0f });
    canvas.SetPosition(Vector2{ 40, 106 });
    canvas.DrawString(statusBanner_, 0.85f, 0.85f, true);

    // --- Bottom-left dual input comparator (Controller / KBM) ---
    if (showInputHud_) {
        auto effectiveMode = inputMode_ == TitanTrainerInput::DeviceMode::Auto
                                 ? detectedInputMode_
                                 : inputMode_;
        auto lbl = TitanTrainerInput::GetLabels(effectiveMode);

        int yBase = screen.Y - 118;
        DrawBoxFilled(canvas, 24, yBase, 390, 92, LinearColor{ 10.0f, 14.0f, 22.0f, 200.0f });

        auto buildRow = [&lbl](float thr, float str, bool boost, bool jump, bool hb) {
            std::string row = TitanTrainerInput::FormatDirection(thr, str, lbl);
            if (boost) row += "  [" + lbl.boost + "]";
            if (jump) row += "  [" + lbl.jump + "]";
            if (hb) row += "  [" + lbl.handbrake + "]";
            return row;
        };

        canvas.SetColor(LinearColor{ 40.0f, 220.0f, 255.0f, 255.0f });
        canvas.SetPosition(Vector2{ 38, yBase + 10 });
        canvas.DrawString("INPUTS (" + lbl.deviceName + ")  TARGET vs YOU", 0.9f, 0.9f, true);

        canvas.SetColor(LinearColor{ 255.0f, 210.0f, 70.0f, 255.0f });
        canvas.SetPosition(Vector2{ 38, yBase + 34 });
        canvas.DrawString(
            "TITAN : " + buildRow(target.throttle, target.steer, target.boosting, target.jump, target.handbrake),
            0.95f, 0.95f, true
        );

        canvas.SetColor(LinearColor{ 130.0f, 255.0f, 150.0f, 255.0f });
        canvas.SetPosition(Vector2{ 38, yBase + 58 });
        if (hasLiveInput) {
            bool liveBoost = liveInput.ActivateBoost != 0;
            bool liveJump = liveInput.Jump != 0;
            bool liveHb = liveInput.Handbrake != 0;
            canvas.DrawString(
                "YOU   : " + buildRow(liveInput.Throttle, liveInput.Steer, liveBoost, liveJump, liveHb),
                0.95f, 0.95f, true
            );
        } else {
            canvas.DrawString("YOU   : (waiting for car input)", 0.95f, 0.95f, true);
        }
    }

    // --- Bottom-right quick hotkey legend ---
    if (showLegend_) {
        int xLeg = screen.X - 315;
        int yLeg = screen.Y - 118;
        DrawBoxFilled(canvas, xLeg, yLeg, 290, 92, LinearColor{ 10.0f, 14.0f, 22.0f, 190.0f });
        canvas.SetColor(LinearColor{ 210.0f, 222.0f, 236.0f, 255.0f });
        canvas.SetPosition(Vector2{ xLeg + 14, yLeg + 10 });
        canvas.DrawString("COMMANDS (F6 or bind)", 0.9f, 0.9f, true);
        canvas.SetPosition(Vector2{ xLeg + 14, yLeg + 32 });
        canvas.DrawString("tt_restart  |  tt_pause", 0.88f, 0.88f, true);
        canvas.SetPosition(Vector2{ xLeg + 14, yLeg + 52 });
        canvas.DrawString("tt_slower   |  tt_faster", 0.88f, 0.88f, true);
        canvas.SetPosition(Vector2{ xLeg + 14, yLeg + 72 });
        canvas.DrawString("tt_next     |  tt_stop", 0.88f, 0.88f, true);
    }
}
