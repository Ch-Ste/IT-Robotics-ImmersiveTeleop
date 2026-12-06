#pragma once
#include <atomic>
#include <thread>

#include "frame_slot.hpp"

// EXPERIMENTAL. StereoSGBM on the two camera streams, normalized to a grey image.
// The frames are not calibrated nor rectified, so this is only good for a qualitative look.
// Real depth needs cv::stereoCalibrate + cv::stereoRectify first (see README, roadmap).
class StereoDepth {
public:
    StereoDepth(FrameSlot& left, FrameSlot& right, FrameSlot& out, std::atomic<bool>& running)
        : left_(left), right_(right), out_(out), running_(running) {}
    ~StereoDepth() { stop(); }

    void start() { thread_ = std::thread(&StereoDepth::loop, this); }
    void stop() { if (thread_.joinable()) thread_.join(); }

private:
    void loop();

    FrameSlot& left_;
    FrameSlot& right_;
    FrameSlot& out_;
    std::atomic<bool>& running_;
    std::thread thread_;
};
