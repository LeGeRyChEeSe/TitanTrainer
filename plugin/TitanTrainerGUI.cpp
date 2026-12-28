#include "TitanTrainer.h"
#include "imgui.h"

std::string TitanTrainer::GetMenuName() {
    return "titantrainer";
}

std::string TitanTrainer::GetMenuTitle() {
    return "TitanTrainer v" TITAN_TRAINER_VERSION;
}

void TitanTrainer::SetImGuiContext(uintptr_t ctx) {
    ImGui::SetCurrentContext(reinterpret_cast<ImGuiContext*>(ctx));
}

bool TitanTrainer::ShouldBlockInput() {
    return ImGui::GetIO().WantCaptureMouse || ImGui::GetIO().WantCaptureKeyboard;
}

bool TitanTrainer::IsActiveOverlay() {
    return true;
}

void TitanTrainer::OnOpen() {
    isMenuOpen_ = true;
}

void TitanTrainer::OnClose() {
    isMenuOpen_ = false;
}

std::string TitanTrainer::GetPluginName() {
    return "TitanTrainer";
}

void TitanTrainer::Render() {
    if (!ImGui::Begin(GetMenuTitle().c_str(), &isMenuOpen_, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    RenderControlPanel();
    ImGui::End();
}

void TitanTrainer::RenderSettings() {
    RenderControlPanel();
}

void TitanTrainer::RenderControlPanel() {
    ImGui::Text("TitanTrainer v%s  (%s)", TITAN_TRAINER_VERSION, TITAN_TRAINER_REPO);
    ImGui::TextDisabled("Offline Free Play mode (Epic & Steam via -noeac)");
    ImGui::Separator();

    // 1. Drill selector
    ImGui::Text("1. Situation (%d loaded)", static_cast<int>(drills_.size()));
    if (drills_.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "No drills found in data/TitanTrainer/drills");
    } else {
        if (ImGui::BeginCombo("Drill", drills_[selectedDrillIndex_].name.c_str())) {
            for (int i = 0; i < static_cast<int>(drills_.size()); ++i) {
                const auto& d = drills_[i];
                std::string label = "[" + d.category + " | " + d.difficulty + "] " + d.name;
                bool selected = (i == selectedDrillIndex_);
                if (ImGui::Selectable(label.c_str(), selected)) {
                    selectedDrillIndex_ = i;
                }
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        const auto& cur = drills_[selectedDrillIndex_];
        ImGui::TextDisabled(
            "Source: %s | Duration: %.2fs | Steps: %d",
            cur.sourceReplay.c_str(),
            cur.duration,
            static_cast<int>(cur.steps.size())
        );
    }

    if (ImGui::Button("Start Drill")) StartDrill(selectedDrillIndex_);
    ImGui::SameLine();
    if (ImGui::Button("Restart")) RestartCurrentDrill();
    ImGui::SameLine();
    if (ImGui::Button(isPaused_ ? "Resume" : "Pause")) TogglePause();
    ImGui::SameLine();
    if (ImGui::Button("Stop")) StopDrill();
    ImGui::SameLine();
    if (ImGui::Button("Reload Drills")) LoadDrillsFromDisk();

    ImGui::Separator();

    // 2. Pedagogical mode
    ImGui::Text("2. Pedagogical Mode");
    int modeInt = static_cast<int>(mode_);
    if (ImGui::RadioButton("Step-by-Step (auto-pause at key actions)", &modeInt, 0)) mode_ = PedagogicalMode::StepByStep;
    if (ImGui::RadioButton("Guided Slow-Mo (smooth ghost follow)", &modeInt, 1)) mode_ = PedagogicalMode::GuidedSlowMo;
    if (ImGui::RadioButton("Adaptive Progression (+0.10x after 2x >=80%)", &modeInt, 2)) mode_ = PedagogicalMode::AdaptiveProgression;

    ImGui::Separator();

    // 3. Speed & display settings
    ImGui::Text("3. Training & Display");
    if (ImGui::SliderFloat("Playback Speed", &playbackSpeed_, 0.20f, 1.00f, "%.2fx")) {
        if (isRunning_ && !isPaused_) ApplyGameSpeed(playbackSpeed_);
    }
    ImGui::SliderFloat("Ghost Lead Offset", &ghostLeadSeconds_, 0.00f, 0.50f, "%.2fs");

    int devInt = static_cast<int>(inputMode_);
    const char* devLabels[] = { "Auto-Detect", "Controller (PAD)", "Keyboard / Mouse (KBM)" };
    if (ImGui::Combo("Input Display", &devInt, devLabels, 3)) {
        inputMode_ = static_cast<TitanTrainerInput::DeviceMode>(devInt);
    }

    ImGui::Checkbox("3D Wireframe Ghost", &showGhost_);
    ImGui::SameLine();
    ImGui::Checkbox("Trajectory Line", &showTrajectory_);
    ImGui::Checkbox("Step Markers", &showStepMarkers_);
    ImGui::SameLine();
    ImGui::Checkbox("Input Comparator", &showInputHud_);
    ImGui::SameLine();
    ImGui::Checkbox("Command Legend", &showLegend_);

    ImGui::Separator();
    ImGui::TextDisabled("Status: %s", statusBanner_.c_str());
    ImGui::TextDisabled("Update: run scripts/update.ps1 or check GitHub Releases");
}
