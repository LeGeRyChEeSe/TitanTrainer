#pragma once

#include "bakkesmod/plugin/bakkesmodplugin.h"
#include "bakkesmod/plugin/pluginwindow.h"
#include "bakkesmod/plugin/PluginSettingsWindow.h"

#include "DrillData.h"
#include "InputHelper.h"

#include <string>
#include <vector>

#define TITAN_TRAINER_VERSION "0.1.0"
#define TITAN_TRAINER_REPO "LeGeRyChEeSe/TitanTrainer"

enum class PedagogicalMode {
    StepByStep = 0,
    GuidedSlowMo = 1,
    AdaptiveProgression = 2
};

class TitanTrainer : public BakkesMod::Plugin::BakkesModPlugin,
                     public BakkesMod::Plugin::PluginWindow,
                     public BakkesMod::Plugin::PluginSettingsWindow {
public:
    void onLoad() override;
    void onUnload() override;

    // PluginWindow
    void Render() override;
    std::string GetMenuName() override;
    std::string GetMenuTitle() override;
    void SetImGuiContext(uintptr_t ctx) override;
    bool ShouldBlockInput() override;
    bool IsActiveOverlay() override;
    void OnOpen() override;
    void OnClose() override;

    // PluginSettingsWindow
    std::string GetPluginName() override;
    void RenderSettings() override;

private:
    // Lifecycle & drill management
    void RegisterCommandsAndCvars();
    void LoadDrillsFromDisk();
    void StartDrill(int index);
    void RestartCurrentDrill();
    void StopDrill();
    void NextDrill();
    void PrevDrill();
    void TogglePause();
    void AdjustSpeed(float delta);
    void ApplyGameSpeed(float speed);
    void UpdateDrillTick();
    void UpdateInputDeviceHeuristic(const ControllerInput& input);

    // Rendering helpers (DrillRenderer.cpp)
    void RenderCanvas(CanvasWrapper canvas);
    void DrawGhostWireframe(CanvasWrapper& canvas, const TitanTrainerData::DrillFrame& f, LinearColor color);
    void DrawTrajectory(CanvasWrapper& canvas, const TitanTrainerData::Drill& drill, float currentTime);
    void DrawHud(CanvasWrapper& canvas, const TitanTrainerData::Drill& drill,
                 const TitanTrainerData::DrillFrame& target, const ControllerInput& liveInput,
                 bool hasLiveInput);

    // ImGui shared body (TitanTrainerGUI.cpp)
    void RenderControlPanel();

    // State
    std::vector<TitanTrainerData::Drill> drills_;
    std::string drillsDir_;
    int selectedDrillIndex_ = 0;

    bool isRunning_ = false;
    bool isPaused_ = false;
    bool isMenuOpen_ = false;

    PedagogicalMode mode_ = PedagogicalMode::StepByStep;
    TitanTrainerInput::DeviceMode inputMode_ = TitanTrainerInput::DeviceMode::Auto;
    TitanTrainerInput::DeviceMode detectedInputMode_ = TitanTrainerInput::DeviceMode::Controller;

    float playbackSpeed_ = 0.40f;
    float ghostLeadSeconds_ = 0.15f;
    float drillTime_ = 0.0f;
    int lastPausedStepIndex_ = -1;
    uint64_t lastTickMs_ = 0;

    // Feedback & progression
    float currentSyncScore_ = 100.0f;
    float runScoreAccum_ = 0.0f;
    int runScoreSamples_ = 0;
    int consecutivePasses_ = 0;
    std::string statusBanner_;

    // Visual toggles
    bool showGhost_ = true;
    bool showTrajectory_ = true;
    bool showStepMarkers_ = true;
    bool showInputHud_ = true;
    bool showLegend_ = true;

    // Live input cache for HUD
    ControllerInput lastLiveInput_{};
    bool hasLiveInput_ = false;
};
