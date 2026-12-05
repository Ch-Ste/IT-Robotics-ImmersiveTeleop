#pragma once
#include <atomic>
#include <thread>

#include "config.hpp"
#include "plot_window.hpp"
#include "pose_state.hpp"

namespace dynamixel {
class PortHandler;
class PacketHandler;
class GroupSyncWrite;
}  // namespace dynamixel

// Talks to the three AX-12A through the U2D2 (Dynamixel protocol 1.0).
// Every 20 ms (50 Hz): read present positions, compute the command, SyncWrite the three goal
// positions in one packet so the axes move together.
class MotorController {
public:
    MotorController(const Config& cfg, PoseState& state, PlotBuffer* plot, std::atomic<bool>& running)
        : cfg_(cfg), state_(state), plot_(plot), running_(running) {}
    ~MotorController() { stop(); }

    bool start();   // opens the port and enables torque. false = could not talk to the motors
    void stop();    // waits for the thread, which disables torque and closes the port

private:
    void loop();
    void simulate_loop();

    const Config& cfg_;
    PoseState& state_;
    PlotBuffer* plot_;
    std::atomic<bool>& running_;

    dynamixel::PortHandler* port_ = nullptr;
    dynamixel::PacketHandler* packet_ = nullptr;
    dynamixel::GroupSyncWrite* sync_write_ = nullptr;
    std::thread thread_;
};
