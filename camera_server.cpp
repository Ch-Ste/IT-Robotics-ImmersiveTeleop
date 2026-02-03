#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <vector>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <cstring>

// --- CONFIGURATION ---
// Change these indices if your cameras are different (e.g., 0 and 1, or 0 and 4)
#define CAM_ID_LEFT 0
#define CAM_ID_RIGHT 1
#define PORT 2600

// Globals to store the latest frames
cv::Mat frame_left, frame_right;
std::mutex mtx_left, mtx_right;

// Function to continuously capture frames from a camera
void capture_loop(int cam_id, cv::Mat* frame_ptr, std::mutex* mtx) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) {
        std::cerr << "Error: Could not open camera " << cam_id << std::endl;
        return;
    }
    std::cout << "Camera " << cam_id << " started." << std::endl;

    cv::Mat temp;
    while (true) {
        cap >> temp;
        if (temp.empty()) continue;

        // Optional: Resize to reduce lag over Wi-Fi
        // cv::resize(temp, temp, cv::Size(640, 480));

        // Safely update the global frame
        {
            std::lock_guard<std::mutex> lock(*mtx);
            *frame_ptr = temp.clone();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10)); // Prevent CPU overload
    }
}

// Function to send the HTTP Response and MJPEG Stream
void handle_client(int client_socket) {
    char buffer[1024];
    int bytes_read = read(client_socket, buffer, sizeof(buffer) - 1);
    if (bytes_read <= 0) {
        close(client_socket);
        return;
    }
    buffer[bytes_read] = '\0';

    // Parse the request to see which camera is wanted
    std::string request(buffer);
    bool is_left = (request.find("GET /video_left") != std::string::npos);
    bool is_right = (request.find("GET /video_right") != std::string::npos);

    if (!is_left && !is_right) {
        const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
                          "<h1>C++ Camera Server</h1>"
                          "<p><a href='/video_left'>Left Eye</a></p>"
                          "<p><a href='/video_right'>Right Eye</a></p>";
        write(client_socket, msg, strlen(msg));
        close(client_socket);
        return;
    }

    // Send MJPEG Header
    const char* header = "HTTP/1.1 200 OK\r\n"
                         "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
    write(client_socket, header, strlen(header));

    // Streaming Loop
    std::vector<uchar> buf;
    while (true) {
        cv::Mat img;
        
        // Grab the latest frame safely
        if (is_left) {
            std::lock_guard<std::mutex> lock(mtx_left);
            if (!frame_left.empty()) img = frame_left.clone();
        } else {
            std::lock_guard<std::mutex> lock(mtx_right);
            if (!frame_right.empty()) img = frame_right.clone();
        }

        if (!img.empty()) {
            // Encode to JPG
            cv::imencode(".jpg", img, buf);
            
            // Construct the boundary string
            std::string boundary = "--frame\r\nContent-Type: image/jpeg\r\n\r\n";
            std::string length_str = std::to_string(buf.size());
            
            // Send Boundary + Image Data
            if (write(client_socket, boundary.c_str(), boundary.size()) < 0) break;
            if (write(client_socket, buf.data(), buf.size()) < 0) break;
            if (write(client_socket, "\r\n", 2) < 0) break;
        }

        // Limit FPS to ~30 to save bandwidth
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
    close(client_socket);
}

int main() {
    // 1. Start Capture Threads
    std::thread t1(capture_loop, CAM_ID_LEFT, &frame_left, &mtx_left);
    std::thread t2(capture_loop, CAM_ID_RIGHT, &frame_right, &mtx_right);
    t1.detach();
    t2.detach();

    // 2. Setup Network Socket
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address;
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR | SO_REUSEPORT, &opt, sizeof(opt));

    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY; // Listen on 0.0.0.0 (All IPs)
    address.sin_port = htons(PORT);

    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        std::cerr << "Bind failed. Is port " << PORT << " already busy?" << std::endl;
        return 1;
    }
    listen(server_fd, 10);

    std::cout << "C++ Server running on port " << PORT << "..." << std::endl;

    // 3. Accept Connections Loop
    while (true) {
        int new_socket = accept(server_fd, nullptr, nullptr);
        if (new_socket >= 0) {
            // Handle each phone connection in a new thread
            std::thread(handle_client, new_socket).detach();
        }
    }

    return 0;
}