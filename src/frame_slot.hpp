#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

#include <opencv2/opencv.hpp>

// Latest frame of one stream + its JPEG.
//
// The capture thread publishes. Each client thread waits for a new JPEG and sends it.
// The JPEG is encoded once per frame (not once per client) and only while somebody is watching.
class FrameSlot {
public:
    void publish(const cv::Mat& frame, int jpeg_quality);
    void publish_jpeg(std::vector<uchar> jpeg);                    // used by the depth stream

    bool latest_frame(cv::Mat& out, uint64_t& id) const;           // false until the first frame
    bool wait_jpeg(uint64_t& last_id, std::vector<uchar>& out,
                   std::chrono::milliseconds timeout);

    void add_viewer()    { ++viewers_; }
    void remove_viewer() { --viewers_; }
    int  viewers() const { return viewers_; }

private:
    mutable std::mutex m_;
    std::condition_variable cv_;
    cv::Mat frame_;
    std::vector<uchar> jpeg_;
    uint64_t frame_id_ = 0;
    uint64_t jpeg_id_ = 0;
    std::atomic<int> viewers_{0};
};

// Counts a viewer for as long as the object lives.
class ViewerGuard {
public:
    explicit ViewerGuard(FrameSlot& s) : slot_(s) { slot_.add_viewer(); }
    ~ViewerGuard() { slot_.remove_viewer(); }
    ViewerGuard(const ViewerGuard&) = delete;
    ViewerGuard& operator=(const ViewerGuard&) = delete;

private:
    FrameSlot& slot_;
};
