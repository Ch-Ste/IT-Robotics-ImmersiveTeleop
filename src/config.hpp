#pragma once
#include <string>

struct Config {
    // --- network ---
    int http_port = 2609;

    // --- cameras (OpenCV indexes, use tools/find_cameras to check yours) ---
    int cam_left  = 1;
    int cam_right = 0;
    int cam_width  = 0;        // 0 = keep the camera default
    int cam_height = 0;
    int jpeg_quality = 95;     // OpenCV default

    // --- motors (AX-12A, Dynamixel protocol 1.0) ---
    std::string serial_port;   // filled with a per-OS default if empty
    int baudrate = 1000000;
    int id_alpha = 1;          // motor 1 (base)
    int id_beta  = 2;          // motor 2
    int id_gamma = 3;          // motor 3 (camera side)
    int moving_speed = 0;      // AX-12A units, 0.111 RPM each. 0 = keep what is stored in the servo
    int safety_margin_deg = 15;
    int watchdog_ms = 0;       // 0 = off. Otherwise go back to center if no command arrives in time

    // --- optional features ---
    bool no_motors  = false;   // simulate the motors (target = actual), for web/camera work
    bool no_cameras = false;
    bool depth = false;        // experimental SGBM depth stream
    bool plot  = false;        // OpenCV window, commanded vs actual angle
    bool use_pid = false;      // experimental
    float kp = 0.1f, ki = 0.2f, kd = 0.1f;

    // --- files ---
    std::string log_path = "positions_log.csv";
    std::string web_dir  = "web";
};

// Returns true if the server should start. On false, print `message` (empty message = --help).
bool parse_args(int argc, char** argv, Config& cfg, std::string& message);
std::string usage();
