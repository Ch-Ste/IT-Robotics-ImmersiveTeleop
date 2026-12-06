// Lists the OpenCV camera indexes and shows each one so you can tell left from right.
// Press ESC in the window to go to the next camera.
#include <iostream>
#include <opencv2/opencv.hpp>

int main() {
    std::cout << "--- Scanning for cameras ---\n";

    for (int i = 0; i < 6; i++) {
        cv::VideoCapture cap(i);
        if (!cap.isOpened()) {
            std::cout << "Index " << i << ": no camera found.\n";
            continue;
        }

        cv::Mat frame;
        cap >> frame;
        if (frame.empty()) {
            std::cout << "Index " << i << ": camera found, but failed to grab a frame.\n";
            continue;
        }

        std::cout << "Index " << i << ": OK. Press ESC in the window to check the next one.\n";
        while (true) {
            cap >> frame;
            if (frame.empty()) break;

            cv::putText(frame, "Index: " + std::to_string(i), cv::Point(50, 50),
                        cv::FONT_HERSHEY_SIMPLEX, 1, cv::Scalar(0, 255, 0), 2);
            cv::imshow("Camera check", frame);
            if (cv::waitKey(30) == 27) break;
        }
        cap.release();
        cv::destroyAllWindows();
    }

    std::cout << "--- Scan complete ---\n";
    return 0;
}
