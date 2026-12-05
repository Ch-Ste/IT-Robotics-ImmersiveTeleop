#pragma once
#include <atomic>
#include <thread>

#include "config.hpp"
#include "frame_slot.hpp"

// One thread per camera. Blocks on the camera, so the loop runs at the camera frame rate.
class CameraCapture {
public:
    CameraCapture(int index, const Config& cfg, FrameSlot& slot, std::atomic<bool>& running)
        : index_(index), cfg_(cfg), slot_(slot), running_(running) {}
    ~CameraCapture() { stop(); }

    bool start();   // false if the camera could not be opened
    void stop();

private:
    void loop();

    int index_;
    const Config& cfg_;
    FrameSlot& slot_;
    std::atomic<bool>& running_;
    cv::VideoCapture cap_;
    std::thread thread_;
};
