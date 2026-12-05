#include "camera_capture.hpp"

#include <iostream>

bool CameraCapture::start() {
    cap_.open(index_);
    if (!cap_.isOpened()) {
        std::cerr << "CAMERA ERROR: could not open camera " << index_ << "\n";
        return false;
    }
    if (cfg_.cam_width > 0 && cfg_.cam_height > 0) {
        cap_.set(cv::CAP_PROP_FRAME_WIDTH, cfg_.cam_width);
        cap_.set(cv::CAP_PROP_FRAME_HEIGHT, cfg_.cam_height);
    }
    std::cout << "Camera " << index_ << " started ("
              << cap_.get(cv::CAP_PROP_FRAME_WIDTH) << "x" << cap_.get(cv::CAP_PROP_FRAME_HEIGHT)
              << ")\n";
    thread_ = std::thread(&CameraCapture::loop, this);
    return true;
}

void CameraCapture::stop() {
    if (thread_.joinable()) thread_.join();
    if (cap_.isOpened()) cap_.release();
}

void CameraCapture::loop() {
    cv::Mat frame;
    while (running_) {
        if (!cap_.read(frame) || frame.empty()) continue;
        slot_.publish(frame, cfg_.jpeg_quality);
    }
}
