// Simpler approach using OpenCV's VideoWriter with H.264
// This saves to MP4 file which can be streamed

#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

void stream_h264_file() {
    // Using OpenCV's VideoWriter with H.264 (requires ffmpeg)
    int fourcc = cv::VideoWriter::fourcc('H', '2', '6', '4');
    
    cv::VideoWriter writer_left("output_left.mp4", fourcc, 30.0, cv::Size(1920, 1080));
    cv::VideoWriter writer_right("output_right.mp4", fourcc, 30.0, cv::Size(1920, 1080));

    if (!writer_left.isOpened() || !writer_right.isOpened()) {
        std::cerr << "Could not open VideoWriter (check H.264 codec)" << std::endl;
        return;
    }

    while (true) {
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (!frame_left.empty()) writer_left.write(frame_left);
            if (!frame_right.empty()) writer_right.write(frame_right);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    writer_left.release();
    writer_right.release();
}