#include <opencv2/opencv.hpp>
#include <iostream>

using namespace std;
using namespace cv;

int main() {
    cout << "--- Scanning for Cameras ---" << endl;
    
    // Scan indices 0 to 5
    for (int i = 0; i < 6; i++) {
        VideoCapture cap(i);
        
        // Try to open the camera
        if (!cap.isOpened()) {
            cout << "Index " << i << ": No camera found." << endl;
            cap.release();
            continue;
        }

        // Try to read a frame
        Mat frame;
        cap >> frame;
        if (frame.empty()) {
            cout << "Index " << i << ": Camera found, but failed to grab frame." << endl;
            cap.release();
            continue;
        }

        cout << "Index " << i << ": SUCCESS! Press 'ESC' in the window to check the next one..." << endl;
        
        // Show the window so you can visually identify it
        while (true) {
            cap >> frame;
            if (frame.empty()) break;
            
            putText(frame, "Index: " + to_string(i), Point(50, 50), 
                    FONT_HERSHEY_SIMPLEX, 1, Scalar(0, 255, 0), 2);
            
            imshow("Camera Check", frame);
            
            // Wait for ESC key (ASCII 27) to move to next camera
            if (waitKey(30) == 27) break; 
        }
        
        cap.release();
        destroyAllWindows();
    }
    
    cout << "--- Scan Complete ---" << endl;
    return 0;
}