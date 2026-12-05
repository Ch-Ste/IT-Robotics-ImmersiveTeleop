#include "motor_controller.hpp"

#include <chrono>
#include <cstdint>
#include <iostream>

#include "dynamixel_sdk.h"
#include "pid.hpp"
#include "pose.hpp"
#include "timeutil.hpp"

namespace {

// AX-12A control table (protocol 1.0)
constexpr int kAddrTorqueEnable    = 24;
constexpr int kAddrGoalPosition    = 30;
constexpr int kAddrMovingSpeed     = 32;
constexpr int kAddrPresentPosition = 36;
constexpr int kLenGoalPosition     = 2;   // 2 bytes
constexpr float kProtocolVersion   = 1.0f;

constexpr auto kPeriod = std::chrono::milliseconds(20);   // 50 Hz

}  // namespace

bool MotorController::start() {
    if (cfg_.no_motors) {
        std::cout << "Motors: simulated (--no-motors)\n";
        thread_ = std::thread(&MotorController::simulate_loop, this);
        return true;
    }

    port_ = dynamixel::PortHandler::getPortHandler(cfg_.serial_port.c_str());
    packet_ = dynamixel::PacketHandler::getPacketHandler(kProtocolVersion);

    if (!port_->openPort()) {
        std::cerr << "MOTOR ERROR: could not open " << cfg_.serial_port
                  << " (check --serial, cable and permissions)\n";
        return false;
    }

    bool baud_ok = true;
#if defined(__APPLE__)
    // On macOS the SDK may route setBaudRate(1000000) through a custom baud rate call that is
    // not supported, so we keep the SDK default for 1 Mbps.
    if (cfg_.baudrate != 1000000) baud_ok = port_->setBaudRate(cfg_.baudrate);
#else
    baud_ok = port_->setBaudRate(cfg_.baudrate);
#endif
    if (!baud_ok) {
        std::cerr << "MOTOR ERROR: could not set baud rate " << cfg_.baudrate << "\n";
        port_->closePort();
        return false;
    }

    const int ids[3] = {cfg_.id_alpha, cfg_.id_beta, cfg_.id_gamma};
    for (int id : ids) {
        uint8_t err = 0;
        if (cfg_.moving_speed > 0) {
            packet_->write2ByteTxRx(port_, id, kAddrMovingSpeed,
                                    static_cast<uint16_t>(cfg_.moving_speed), &err);
        }
        int res = packet_->write1ByteTxRx(port_, id, kAddrTorqueEnable, 1, &err);
        if (res != COMM_SUCCESS) {
            std::cerr << "MOTOR ERROR: no answer from motor ID " << id << " ("
                      << packet_->getTxRxResult(res) << ")\n";
            port_->closePort();
            return false;
        }
    }

    sync_write_ = new dynamixel::GroupSyncWrite(port_, packet_, kAddrGoalPosition, kLenGoalPosition);
    std::cout << "Motors: IDs " << ids[0] << "," << ids[1] << "," << ids[2] << " on "
              << cfg_.serial_port << " @ " << cfg_.baudrate << " bps\n";
    thread_ = std::thread(&MotorController::loop, this);
    return true;
}

void MotorController::stop() {
    if (thread_.joinable()) thread_.join();   // loop() ends when running_ is false and cleans up
}

void MotorController::loop() {
    using clock = std::chrono::steady_clock;
    const int ids[3] = {cfg_.id_alpha, cfg_.id_beta, cfg_.id_gamma};

    PidController pid[3] = {{cfg_.kp, cfg_.ki, cfg_.kd},
                            {cfg_.kp, cfg_.ki, cfg_.kd},
                            {cfg_.kp, cfg_.ki, cfg_.kd}};

    auto next_tick = clock::now();
    auto prev_tick = next_tick;
    long long read_errors = 0, write_errors = 0;
    auto last_report = clock::now();

    while (running_) {
        auto now = clock::now();
        float dt = std::chrono::duration<float>(now - prev_tick).count();
        prev_tick = now;

        int goal[3];
        for (int i = 0; i < 3; ++i) goal[i] = state_.target[i];

        // Watchdog: phone gone -> go back to center instead of staying wherever we were
        long long last_cmd = state_.last_command_ms;
        if (cfg_.watchdog_ms > 0 && last_cmd > 0 && unix_ms() - last_cmd > cfg_.watchdog_ms) {
            for (int i = 0; i < 3; ++i) goal[i] = pose::kCenter;
        }

        // 1. present positions
        for (int i = 0; i < 3; ++i) {
            uint16_t present = 0;
            uint8_t err = 0;
            if (packet_->read2ByteTxRx(port_, ids[i], kAddrPresentPosition, &present, &err) == COMM_SUCCESS)
                state_.actual[i] = present;
            else
                ++read_errors;
        }

        // 2. command (the servo's own position loop does the rest)
        int cmd[3];
        for (int i = 0; i < 3; ++i) {
            float c = static_cast<float>(goal[i]);
            if (cfg_.use_pid) c += pid[i].update(static_cast<float>(goal[i] - state_.actual[i]), dt);
            cmd[i] = pose::clamp_units(static_cast<int>(c), cfg_.safety_margin_deg);
        }

        // 3. one SyncWrite packet for the 3 motors
        sync_write_->clearParam();
        for (int i = 0; i < 3; ++i) {
            uint8_t data[2] = {static_cast<uint8_t>(cmd[i] & 0xFF), static_cast<uint8_t>((cmd[i] >> 8) & 0xFF)};
            sync_write_->addParam(static_cast<uint8_t>(ids[i]), data);
        }
        if (sync_write_->txPacket() != COMM_SUCCESS) ++write_errors;

        if (plot_) {
            PlotSample s;
            for (int i = 0; i < 3; ++i) {
                s.cmd_deg[i] = pose::units_to_abs_deg(cmd[i]);
                s.act_deg[i] = pose::units_to_abs_deg(state_.actual[i]);
            }
            plot_->push(s);
        }

        if (clock::now() - last_report > std::chrono::seconds(10)) {
            if (read_errors || write_errors)
                std::cerr << "MOTOR WARNING: " << read_errors << " read / " << write_errors
                          << " write errors so far\n";
            last_report = clock::now();
        }

        next_tick += kPeriod;
        if (next_tick < clock::now()) next_tick = clock::now();   // we are late, do not try to catch up
        std::this_thread::sleep_until(next_tick);
    }

    // Release the motors
    for (int id : ids) {
        uint8_t err = 0;
        packet_->write1ByteTxRx(port_, id, kAddrTorqueEnable, 0, &err);
    }
    port_->closePort();
    delete sync_write_;
    sync_write_ = nullptr;
    std::cout << "Motor thread stopped.\n";
}

void MotorController::simulate_loop() {
    while (running_) {
        PlotSample s;
        for (int i = 0; i < 3; ++i) {
            int v = pose::clamp_units(state_.target[i], cfg_.safety_margin_deg);
            state_.actual[i] = v;
            s.cmd_deg[i] = s.act_deg[i] = pose::units_to_abs_deg(v);
        }
        if (plot_) plot_->push(s);
        std::this_thread::sleep_for(kPeriod);
    }
}
