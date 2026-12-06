#include "config.hpp"

#include <exception>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace {

std::string default_serial_port() {
#if defined(_WIN32)
    return "COM8";                    // check yours in the Device Manager
#elif defined(__APPLE__)
    return "/dev/cu.usbserial-XXXX";  // ls /dev/cu.usbserial-*
#else
    return "/dev/ttyUSB0";
#endif
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, sep)) out.push_back(item);
    return out;
}

}  // namespace

std::string usage() {
    return R"(Usage: robot_server [options]

Network
  --http-port N        HTTP port (default 2609)
Cameras
  --cam-left N         OpenCV index of the left camera (default 1)
  --cam-right N        OpenCV index of the right camera (default 0)
  --cam-size WxH       capture size, e.g. 1920x1080 (default: camera default)
  --jpeg-quality N     1..100 (default 95)
  --no-cameras         do not open any camera
Motors
  --serial DEVICE      serial port of the U2D2 (COM8 / /dev/ttyUSB0 / /dev/cu.usbserial-*)
  --baud N             baud rate (default 1000000)
  --ids A,B,C          Dynamixel IDs, base to camera (default 1,2,3)
  --speed N            moving speed, 0.111 RPM per unit: 10 = 1.11, 150 = 16.67, 300 = 33.3 RPM
  --margin-deg N       stay N degrees away from the end stops (default 15)
  --watchdog-ms N      go back to center when no command arrives for N ms (default off)
  --no-motors          simulate the motors
Experimental
  --depth              serve /video_depth (StereoSGBM, frames are NOT rectified)
  --pid                PID correction on top of the target position
  --pid-gains P,I,D    default 0.1,0.2,0.1
Misc
  --plot               live plot window, commanded vs actual angle (ESC to quit)
  --log FILE           CSV log (default positions_log.csv)
  --web-dir DIR        folder with the html pages (default ./web)
  -h, --help
)";
}

bool parse_args(int argc, char** argv, Config& cfg, std::string& message) {
    message.clear();
    try {
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("missing value for " + a);
                return argv[++i];
            };

            if (a == "-h" || a == "--help")        return false;
            else if (a == "--http-port")           cfg.http_port = std::stoi(next());
            else if (a == "--cam-left")            cfg.cam_left = std::stoi(next());
            else if (a == "--cam-right")           cfg.cam_right = std::stoi(next());
            else if (a == "--jpeg-quality")        cfg.jpeg_quality = std::stoi(next());
            else if (a == "--no-cameras")          cfg.no_cameras = true;
            else if (a == "--serial")              cfg.serial_port = next();
            else if (a == "--baud")                cfg.baudrate = std::stoi(next());
            else if (a == "--speed")               cfg.moving_speed = std::stoi(next());
            else if (a == "--margin-deg")          cfg.safety_margin_deg = std::stoi(next());
            else if (a == "--watchdog-ms")         cfg.watchdog_ms = std::stoi(next());
            else if (a == "--no-motors")           cfg.no_motors = true;
            else if (a == "--depth")               cfg.depth = true;
            else if (a == "--pid")                 cfg.use_pid = true;
            else if (a == "--plot")                cfg.plot = true;
            else if (a == "--log")                 cfg.log_path = next();
            else if (a == "--web-dir")             cfg.web_dir = next();
            else if (a == "--cam-size") {
                auto p = split(next(), 'x');
                if (p.size() != 2) throw std::runtime_error("--cam-size expects WxH");
                cfg.cam_width = std::stoi(p[0]);
                cfg.cam_height = std::stoi(p[1]);
            } else if (a == "--ids") {
                auto p = split(next(), ',');
                if (p.size() != 3) throw std::runtime_error("--ids expects A,B,C");
                cfg.id_alpha = std::stoi(p[0]);
                cfg.id_beta = std::stoi(p[1]);
                cfg.id_gamma = std::stoi(p[2]);
            } else if (a == "--pid-gains") {
                auto p = split(next(), ',');
                if (p.size() != 3) throw std::runtime_error("--pid-gains expects P,I,D");
                cfg.kp = std::stof(p[0]);
                cfg.ki = std::stof(p[1]);
                cfg.kd = std::stof(p[2]);
            } else {
                throw std::runtime_error("unknown option " + a);
            }
        }
    } catch (const std::exception& e) {
        message = e.what();
        return false;
    }

    if (cfg.serial_port.empty()) cfg.serial_port = default_serial_port();
    if (cfg.jpeg_quality < 1 || cfg.jpeg_quality > 100) {
        message = "--jpeg-quality must be between 1 and 100";
        return false;
    }
    if (cfg.safety_margin_deg < 0 || cfg.safety_margin_deg > 100) {
        message = "--margin-deg must be between 0 and 100";
        return false;
    }
    return true;
}
