#pragma once
#include <atomic>

#include "pose.hpp"

// Shared between the HTTP threads (write targets) and the motor thread (writes actual).
// Index 0/1/2 = alpha/beta/gamma = motor ID 1/2/3.
struct PoseState {
    std::atomic<int> target[3];
    std::atomic<int> actual[3];
    std::atomic<long long> last_command_ms{0};   // 0 = nothing received yet

    PoseState() {
        for (int i = 0; i < 3; ++i) {
            target[i] = pose::kCenter;
            actual[i] = pose::kCenter;
        }
    }
};
