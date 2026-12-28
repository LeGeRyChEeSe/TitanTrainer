#pragma once

#include <cmath>
#include <string>

namespace TitanTrainerInput {

enum class DeviceMode {
    Auto = 0,
    Controller = 1,
    KeyboardMouse = 2
};

struct InputLabels {
    std::string deviceName;
    std::string boost;
    std::string jump;
    std::string handbrake;
    std::string throttleFwd;
    std::string throttleRev;
    std::string steerLeft;
    std::string steerRight;
    std::string neutral;
};

inline InputLabels GetLabels(DeviceMode effectiveMode) {
    if (effectiveMode == DeviceMode::KeyboardMouse) {
        return {
            "KBM",
            "LMB",
            "RMB",
            "SHIFT",
            "W",
            "S",
            "A",
            "D",
            "-"
        };
    }
    return {
        "PAD",
        "BOOST",
        "JUMP",
        "DRIFT",
        "RT",
        "LT",
        "L<",
        "L>",
        "-"
    };
}

inline std::string FormatDirection(float throttle, float steer, const InputLabels& lbl) {
    std::string out;
    if (throttle > 0.25f) out += lbl.throttleFwd;
    else if (throttle < -0.25f) out += lbl.throttleRev;

    if (steer < -0.25f) {
        if (!out.empty()) out += "+";
        out += lbl.steerLeft;
    } else if (steer > 0.25f) {
        if (!out.empty()) out += "+";
        out += lbl.steerRight;
    }
    return out.empty() ? lbl.neutral : out;
}

} // namespace TitanTrainerInput
