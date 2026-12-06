#undef NDEBUG   // keep asserts in Release builds
#include <cassert>
#include <cmath>
#include <iostream>

#include "pid.hpp"
#include "pose.hpp"

static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) < eps; }

int main() {
    {   // P only
        PidController pid(2.0f, 0.0f, 0.0f);
        assert(near(pid.update(10.0f, 0.02f), 20.0f));
    }
    {   // I accumulates with dt
        PidController pid(0.0f, 1.0f, 0.0f, 1000.0f);
        pid.update(10.0f, 0.5f);                       // integral = 5
        assert(near(pid.update(10.0f, 0.5f), 10.0f));  // integral = 10
    }
    {   // I term is clamped (anti windup)
        PidController pid(0.0f, 1.0f, 0.0f, 50.0f);
        float out = 0;
        for (int i = 0; i < 1000; ++i) out = pid.update(100.0f, 0.1f);
        assert(near(out, 50.0f));
    }
    {   // D: nothing on the first sample, then the slope
        PidController pid(0.0f, 0.0f, 1.0f);
        assert(near(pid.update(10.0f, 0.1f), 0.0f));
        assert(near(pid.update(20.0f, 0.1f), 100.0f));
    }
    {   // dt <= 0 must not blow up
        PidController pid(1.0f, 1.0f, 1.0f);
        assert(std::isfinite(pid.update(5.0f, 0.0f)));
    }
    {   // reset
        PidController pid(0.0f, 1.0f, 0.0f, 1000.0f);
        pid.update(10.0f, 1.0f);
        pid.reset();
        assert(near(pid.update(0.0f, 1.0f), 0.0f));
    }

    // pose helpers
    assert(near(pose::units_to_centered_deg(512), 0.0f));
    assert(near(pose::units_to_centered_deg(1023), 150.0f, 0.2f));
    assert(near(pose::units_to_abs_deg(1023), 300.0f));
    assert(pose::clamp_units(0, 15) == 51);       // 15 deg = ~51 units
    assert(pose::clamp_units(1023, 15) == 972);
    assert(pose::clamp_units(512, 15) == 512);
    assert(pose::clamp_units(-40, 0) == 0);

    std::cout << "test_pid: OK\n";
    return 0;
}
