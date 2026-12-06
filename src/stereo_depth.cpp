#include "stereo_depth.hpp"

#include <iostream>

void StereoDepth::loop() {
    // Same parameters as the version we tested.
    const int block = 11;
    cv::Ptr<cv::StereoSGBM> sgbm = cv::StereoSGBM::create(
        0,                    // minDisparity
        64,                   // numDisparities, must be divisible by 16
        block,
        8 * block * block,    // P1
        32 * block * block);  // P2

    std::cout << "Depth thread started (experimental, frames not rectified)\n";

    uint64_t last_l = 0, last_r = 0;
    while (running_) {
        // Nobody is looking: do not burn CPU the motors can use.
        if (out_.viewers() == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        cv::Mat l, r;
        uint64_t id_l = 0, id_r = 0;
        if (!left_.latest_frame(l, id_l) || !right_.latest_frame(r, id_r) ||
            (id_l == last_l && id_r == last_r)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        last_l = id_l;
        last_r = id_r;

        // Small grey images keep it around 15-20 fps
        cv::resize(l, l, cv::Size(320, 240));
        cv::resize(r, r, cv::Size(320, 240));
        cv::cvtColor(l, l, cv::COLOR_BGR2GRAY);
        cv::cvtColor(r, r, cv::COLOR_BGR2GRAY);

        cv::Mat disparity, shown;
        sgbm->compute(l, r, disparity);
        cv::normalize(disparity, shown, 0, 255, cv::NORM_MINMAX, CV_8U);

        std::vector<uchar> jpeg;
        cv::imencode(".jpg", shown, jpeg);
        out_.publish_jpeg(std::move(jpeg));

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}
