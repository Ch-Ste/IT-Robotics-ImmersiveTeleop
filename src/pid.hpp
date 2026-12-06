#pragma once
#include <algorithm>

// Small PID with a clamped integral term.
//
// Experimental: in our tests (see docs/results.md) it added too much latency to be
// usable, so the motor loop only uses it with --pid.
class PidController {
public:
    PidController(float kp, float ki, float kd, float i_term_limit = 200.0f)
        : kp_(kp), ki_(ki), kd_(kd), i_limit_(i_term_limit) {}

    // error in servo units, dt in seconds. Returns the correction to add to the target.
    float update(float error, float dt) {
        if (dt <= 0.0f) return last_output_;

        integral_ += error * dt;
        if (ki_ > 0.0f) {
            float max_integral = i_limit_ / ki_;
            integral_ = std::clamp(integral_, -max_integral, max_integral);
        }

        float derivative = has_prev_ ? (error - prev_error_) / dt : 0.0f;
        prev_error_ = error;
        has_prev_ = true;

        last_output_ = kp_ * error + ki_ * integral_ + kd_ * derivative;
        return last_output_;
    }

    void reset() {
        integral_ = 0.0f;
        prev_error_ = 0.0f;
        last_output_ = 0.0f;
        has_prev_ = false;
    }

private:
    float kp_, ki_, kd_, i_limit_;
    float integral_ = 0.0f;
    float prev_error_ = 0.0f;
    float last_output_ = 0.0f;
    bool  has_prev_ = false;
};
