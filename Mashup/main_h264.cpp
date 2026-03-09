// --- VR TELEPRESENCE SERVER (CLEAN MJPEG) ---
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <signal.h>
#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
#include <vector>
#include <chrono>

#define PORT 2600
#define CAM_ID_LEFT 0
#define CAM_ID_RIGHT 1

struct ResolutionConfig {
    int width;
    int height;
    int jpeg_quality;
    const char* name;
};

const ResolutionConfig RESOLUTIONS[] = {
    {640, 360, 85, "360P (Ultra-Low Latency)"},
    {854, 480, 80, "480P (Low Latency)"},
    {1280, 720, 75, "720P (Balanced)"},
    {1920, 1080, 70, "1080P (High Quality)"}
};

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;
std::atomic<int> active_streams{0};

// Stream MJPEG to a specific client
void stream_mjpeg(int client_socket, std::string side, int res_idx) {
    active_streams++;
    ResolutionConfig cfg = RESOLUTIONS[res_idx];
    
    // HTTP MJPEG Header 
    std::string header = "HTTP/1.1 200 OK\r\n"
                         "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
                         "Cache-Control: no-cache\r\n"
                         "Connection: close\r\n\r\n";
    
    if (send(client_socket, header.c_str(), header.length(), 0) < 0) {
        close(client_socket);
        active_streams--;
        return;
    }

    std::vector<int> params = {cv::IMWRITE_JPEG_QUALITY, cfg.jpeg_quality};
    std::cout << "[+] Started " << side << " stream at " << cfg.name << std::endl;

    while (true) {
        cv::Mat display_frame;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            cv::Mat source = (side == "left") ? frame_left : frame_right;
            if (!source.empty()) source.copyTo(display_frame);
        }

        if (!display_frame.empty()) {
            // Resize to requested resolution 
            if (display_frame.cols != cfg.width) {
                cv::resize(display_frame, display_frame, cv::Size(cfg.width, cfg.height));
            }

            std::vector<uchar> buf;
            cv::imencode(".jpg", display_frame, buf, params);

            // Part header 
            std::string part = "--frame\r\n"
                               "Content-Type: image/jpeg\r\n"
                               "Content-Length: " + std::to_string(buf.size()) + "\r\n\r\n";
            
            // Send and Check for Disconnect (Cleanup implementation)
            if (send(client_socket, part.c_str(), part.length(), 0) < 0) break;
            if (send(client_socket, (char*)buf.data(), buf.size(), 0) < 0) break;
            if (send(client_socket, "\r\n", 2, 0) < 0) break;
        }
        
        // Sync to ~60 FPS to save CPU 
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    close(client_socket);
    active_streams--;
    std::cout << "[-] Client disconnected from " << side << " eye." << std::endl;
}

void capture_thread(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) return;

    // Lowest latency settings 
    cap.set(cv::CAP_PROP_BUFFERSIZE, 1); 
    cap.set(cv::CAP_PROP_FPS, 60);

    while (true) {
        cv::Mat tmp;
        if (cap.read(tmp)) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) frame_left = tmp; 
            else frame_right = tmp;
        }
    }
}

void handle_request(int client_socket) {
    char buffer[1024] = {0};
    recv(client_socket, buffer, 1024, 0);
    std::string req(buffer);

    int res = 1; // Default 480p
    if (req.find("res=360") != std::string::npos) res = 0;
    else if (req.find("res=720") != std::string::npos) res = 2;
    else if (req.find("res=1080") != std::string::npos) res = 3;

    if (req.find("/video_left") != std::string::npos) {
        stream_mjpeg(client_socket, "left", res);
    } else if (req.find("/video_right") != std::string::npos) {
        stream_mjpeg(client_socket, "right", res);
    } else {
        close(client_socket);
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN); // Prevent crash on sudden disconnects 

    std::thread(capture_thread, CAM_ID_LEFT, true).detach();
    std::thread(capture_thread, CAM_ID_RIGHT, false).detach();

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr = {AF_INET, htons(PORT), INADDR_ANY};
    bind(server_fd, (struct sockaddr*)&addr, sizeof(addr));
    listen(server_fd, 5);

    std::cout << "Server Live at http://172.30.152.62:2600" << std::endl;

    while (true) {
        int client = accept(server_fd, NULL, NULL);
        if (client >= 0) std::thread(handle_request, client).detach();
    }

    return 0;
}