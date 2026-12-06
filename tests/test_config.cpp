#undef NDEBUG   // keep asserts in Release builds
#include <cassert>
#include <iostream>
#include <vector>

#include "config.hpp"

static bool run(std::vector<const char*> args, Config& cfg, std::string& msg) {
    args.insert(args.begin(), "robot_server");
    return parse_args(static_cast<int>(args.size()), const_cast<char**>(args.data()), cfg, msg);
}

int main() {
    Config c; std::string m;

    assert(run({}, c, m));
    assert(c.http_port == 2609 && c.safety_margin_deg == 15 && !c.serial_port.empty());

    c = Config();
    assert(run({"--http-port", "8080", "--ids", "4,5,6", "--cam-size", "1920x1080", "--no-motors",
                "--speed", "150", "--pid-gains", "1,2,3"}, c, m));
    assert(c.http_port == 8080 && c.id_alpha == 4 && c.id_gamma == 6);
    assert(c.cam_width == 1920 && c.cam_height == 1080 && c.no_motors && c.moving_speed == 150);
    assert(c.kp == 1.0f && c.ki == 2.0f && c.kd == 3.0f);

    c = Config();
    assert(!run({"--bogus"}, c, m) && !m.empty());
    assert(!run({"--http-port"}, c, m) && !m.empty());
    assert(!run({"--ids", "1,2"}, c, m) && !m.empty());
    assert(!run({"--jpeg-quality", "500"}, c, m) && !m.empty());
    assert(!run({"--http-port", "abc"}, c, m) && !m.empty());
    assert(!run({"--help"}, c, m) && m.empty());   // help: no error message

    std::cout << "test_config: OK\n";
    return 0;
}
