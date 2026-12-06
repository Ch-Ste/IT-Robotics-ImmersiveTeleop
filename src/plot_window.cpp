#include "plot_window.hpp"

#include <algorithm>

#include <opencv2/opencv.hpp>

namespace {

void draw_axis(cv::Mat& img, const std::vector<PlotSample>& s, int axis, int y0, int panel_h,
               const char* label) {
    const int W = img.cols;
    auto map_y = [&](float deg) {
        float norm = std::max(0.f, std::min(300.f, deg)) / 300.f;
        return y0 + static_cast<int>((panel_h - 20) * (1.0f - norm));
    };
    const int n = static_cast<int>(s.size());
    for (int i = 1; i < n; ++i) {
        int x0 = (i - 1) * W / static_cast<int>(PlotBuffer::kMax);
        int x1 = i * W / static_cast<int>(PlotBuffer::kMax);
        cv::line(img, {x0, map_y(s[i - 1].cmd_deg[axis])}, {x1, map_y(s[i].cmd_deg[axis])},
                 cv::Scalar(0, 255, 0), 1);
        cv::line(img, {x0, map_y(s[i - 1].act_deg[axis])}, {x1, map_y(s[i].act_deg[axis])},
                 cv::Scalar(0, 0, 255), 1);
    }
    cv::putText(img, label, {10, y0 + 20}, cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255, 255, 255), 1);
}

}  // namespace

void run_plot_loop(PlotBuffer& buffer, std::atomic<bool>& running) {
    const int W = 800, H = 600, panel = H / 3;
    cv::namedWindow("Motor Tracking", cv::WINDOW_AUTOSIZE);

    while (running) {
        cv::Mat img(H, W, CV_8UC3, cv::Scalar(0, 0, 0));
        auto samples = buffer.snapshot();
        if (samples.size() >= 2) {
            draw_axis(img, samples, 0, 0 * panel + 10, panel, "ALPHA (motor 1)");
            draw_axis(img, samples, 1, 1 * panel + 10, panel, "BETA (motor 2)");
            draw_axis(img, samples, 2, 2 * panel + 10, panel, "GAMMA (motor 3)");
            cv::putText(img, "Green: commanded, Red: actual", {400, 20},
                        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255, 255, 255), 1);
        }
        cv::imshow("Motor Tracking", img);
        if (cv::waitKey(20) == 27) running = false;   // ESC
    }
    cv::destroyWindow("Motor Tracking");
}
