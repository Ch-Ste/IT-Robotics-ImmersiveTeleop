// Immersive teleoperation server.
//
// Phone (IMU) --HTTP--> laptop --TTL--> 3x AX-12A gimbal, cameras --MJPEG--> phone.
// See README.md and docs/architecture.md.

#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>

#include "camera_capture.hpp"
#include "config.hpp"
#include "http_server.hpp"
#include "motor_controller.hpp"
#include "plot_window.hpp"
#include "pose_logger.hpp"
#include "pose_state.hpp"
#include "routes.hpp"
#include "stereo_depth.hpp"

namespace {
std::atomic<bool> g_running{true};
void on_sigint(int) { g_running = false; }
}  // namespace

int main(int argc, char** argv) {
    Config cfg;
    std::string message;
    if (!parse_args(argc, argv, cfg, message)) {
        if (!message.empty()) std::cerr << "Error: " << message << "\n\n";
        std::cout << usage();
        return message.empty() ? 0 : 1;
    }

#if !defined(_WIN32)
    std::signal(SIGPIPE, SIG_IGN);   // a phone that disconnects must not kill the server
#endif
    std::signal(SIGINT, on_sigint);

    PoseState pose;
    PoseLogger logger(cfg.log_path);
    PlotBuffer plot_buffer;
    FrameSlot left, right, depth_slot;

    logger.start();

    // A missing camera is only a warning, so the motors can still be tested.
    CameraCapture cam_left(cfg.cam_left, cfg, left, g_running);
    CameraCapture cam_right(cfg.cam_right, cfg, right, g_running);
    if (!cfg.no_cameras) {
        cam_left.start();
        cam_right.start();
    }

    StereoDepth stereo(left, right, depth_slot, g_running);
    if (cfg.depth) stereo.start();

    MotorController motors(cfg, pose, cfg.plot ? &plot_buffer : nullptr, g_running);
    if (!motors.start()) {
        g_running = false;
        return 1;
    }

    AppContext ctx{cfg, pose, logger, left, right, depth_slot, g_running};
    HttpServer server(cfg.http_port, [&ctx](socket_t s, const HttpRequest& r) { handle_request(ctx, s, r); });
    if (!server.start()) {
        g_running = false;
        return 1;
    }

    std::cout << "Server running on port " << cfg.http_port
              << ". Open http://<laptop-ip>:" << cfg.http_port << "/ on the phone.\n"
              << "Ctrl+C to stop.\n";

    if (cfg.plot) {
        run_plot_loop(plot_buffer, g_running);   // main thread, blocks until ESC / Ctrl+C
    } else {
        while (g_running) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cout << "Shutting down...\n";
    g_running = false;
    server.stop();
    stereo.stop();
    cam_left.stop();
    cam_right.stop();
    motors.stop();
    logger.stop();
    std::cout << "Done.\n";
    return 0;
}
