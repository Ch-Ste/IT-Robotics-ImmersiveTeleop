#include "frame_slot.hpp"

void FrameSlot::publish(const cv::Mat& frame, int jpeg_quality) {
    cv::Mat copy = frame.clone();
    std::vector<uchar> buf;
    if (viewers_ > 0) {
        cv::imencode(".jpg", copy, buf, {cv::IMWRITE_JPEG_QUALITY, jpeg_quality});
    }
    {
        std::lock_guard<std::mutex> lock(m_);
        frame_ = std::move(copy);
        ++frame_id_;
        if (!buf.empty()) {
            jpeg_ = std::move(buf);
            jpeg_id_ = frame_id_;
        }
    }
    cv_.notify_all();
}

void FrameSlot::publish_jpeg(std::vector<uchar> jpeg) {
    {
        std::lock_guard<std::mutex> lock(m_);
        jpeg_ = std::move(jpeg);
        jpeg_id_ = ++frame_id_;
    }
    cv_.notify_all();
}

bool FrameSlot::latest_frame(cv::Mat& out, uint64_t& id) const {
    std::lock_guard<std::mutex> lock(m_);
    if (frame_.empty()) return false;
    out = frame_.clone();
    id = frame_id_;
    return true;
}

bool FrameSlot::wait_jpeg(uint64_t& last_id, std::vector<uchar>& out,
                          std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(m_);
    if (!cv_.wait_for(lock, timeout, [&] { return jpeg_id_ != last_id; })) return false;
    out = jpeg_;
    last_id = jpeg_id_;
    return true;
}
