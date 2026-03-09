// --- VR TELEPRESENCE SERVER (LOW-LATENCY MJPEG) ---
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h> // Required for TCP_NODELAY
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
    int width; int height; int jpeg_quality; const char* name;
};

const ResolutionConfig RESOLUTIONS[] = {
    {640, 360, 85, "360P"},
    {854, 480, 80, "480P"},
    {1280, 720, 75, "720P"},
    {1920, 1080, 70, "1080P"}
};

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;
std::atomic<int> active_streams{0};

void stream_mjpeg(int client_socket, std::string side, int res_idx) {
    active_streams++;
    ResolutionConfig cfg = RESOLUTIONS[res_idx];
    
    // Disable Nagle's algorithm for instant packet transmission (Ultra-low latency)
    int flag = 1;
    setsockopt(client_socket, IPPROTO_TCP, TCP_NODELAY, (char *) &flag, sizeof(int));

    std::string header = "HTTP/1.1 200 OK\r\n"
                         "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
                         "Cache-Control: no-cache\r\n"
                         "Connection: close\r\n\r\n";
    
    if (send(client_socket, header.c_str(), header.length(), 0) < 0) {
        close(client_socket); active_streams--; return;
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
            if (display_frame.cols != cfg.width) {
                cv::resize(display_frame, display_frame, cv::Size(cfg.width, cfg.height));
            }

            std::vector<uchar> buf;
            cv::imencode(".jpg", display_frame, buf, params);

            std::string part = "--frame\r\n"
                               "Content-Type: image/jpeg\r\n"
                               "Content-Length: " + std::to_string(buf.size()) + "\r\n\r\n";
            
            if (send(client_socket, part.c_str(), part.length(), 0) < 0) break;
            if (send(client_socket, (char*)buf.data(), buf.size(), 0) < 0) break;
            if (send(client_socket, "\r\n", 2, 0) < 0) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    close(client_socket);
    active_streams--;
    std::cout << "[-] Client disconnected from " << side << " eye." << std::endl;
}

void capture_thread(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) {
        std::cerr << "Failed to open camera " << cam_id << std::endl;
        return;
    }

    // FORCE hardware MJPEG format to prevent USB bandwidth crash at 1080p
    cap.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
    cap.set(cv::CAP_PROP_FRAME_WIDTH, 1920);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, 1080);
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
    } else if (req.find("/set_pose") != std::string::npos) {
        // Acknowledge motor position updates instantly so the browser fetch doesn't hang
        std::string ok = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send(client_socket, ok.c_str(), ok.length(), 0);
        close(client_socket);
        // Add your actual motor control logic here (e.g., passing values to Arduino)
    } else {
        close(client_socket);
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);

    std::cout << "Starting hardware capture threads..." << std::endl;
    std::thread(capture_thread, CAM_ID_LEFT, true).detach();
    std::thread(capture_thread, CAM_ID_RIGHT, false).detach();

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{}; // Zero-initializes the struct safely
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORT);
    addr.sin_addr.s_addr = INADDR_ANY;
    bind(server_fd, (struct sockaddr*)&addr, sizeof(addr));
    listen(server_fd, 10);

    std::cout << "Server Live at http://172.30.152.62:" << PORT << std::endl;

    while (true) {
        int client = accept(server_fd, NULL, NULL);
        if (client >= 0) std::thread(handle_request, client).detach();
    }
    return 0;
}