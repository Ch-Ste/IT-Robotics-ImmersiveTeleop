#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
#include <vector>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <csignal>
#include <cstring>

// --- CONFIGURATION ---
constexpr int CAM_ID_LEFT    = 0;
constexpr int CAM_ID_RIGHT   = 1;
constexpr int PORT           = 2600;
constexpr int JPEG_QUALITY   = 80;         // 0-100, lower = smaller/faster
constexpr int CAPTURE_WIDTH  = 640;
constexpr int CAPTURE_HEIGHT = 480;
constexpr int STREAM_FPS     = 30;
constexpr int BACKLOG        = 10;

// --- Graceful shutdown flag ---
std::atomic<bool> g_running{true};

void signal_handler(int) {
    g_running.store(false);
}

// --- Thread-safe frame buffer ---
// Stores a pre-encoded JPEG to avoid re-encoding per client.
struct FrameBuffer {
    std::mutex mtx;
    std::vector<uchar> jpeg_data;

    void update(const cv::Mat& frame, const std::vector<int>& encode_params) {
        std::vector<uchar> buf;
        cv::imencode(".jpg", frame, buf, encode_params);
        std::lock_guard<std::mutex> lock(mtx);
        jpeg_data.swap(buf);
    }

    // Returns a snapshot copy of the current JPEG data
    std::vector<uchar> get() {
        std::lock_guard<std::mutex> lock(mtx);
        return jpeg_data;  // copy
    }
};

FrameBuffer g_buf_left, g_buf_right;

// --- Capture loop ---
// Opens a camera, continuously grabs frames, encodes to JPEG, and stores them.
void capture_loop(int cam_id, FrameBuffer& buffer) {
    cv::VideoCapture cap;

#ifdef __APPLE__
    // macOS: AVFoundation is the native (and only real) camera backend
    cap.open(cam_id, cv::CAP_AVFOUNDATION);
#else
    // Linux: prefer V4L2 for lower latency
    cap.open(cam_id, cv::CAP_V4L2);
#endif

    if (!cap.isOpened()) {
        // Fallback to auto-detect
        cap.open(cam_id);
    }
    if (!cap.isOpened()) {
        std::cerr << "[ERROR] Could not open camera " << cam_id << std::endl;
        return;
    }

    // Set capture resolution at the driver level (reduces USB bandwidth)
    cap.set(cv::CAP_PROP_FRAME_WIDTH, CAPTURE_WIDTH);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, CAPTURE_HEIGHT);
    cap.set(cv::CAP_PROP_FPS, STREAM_FPS);

    std::cout << "[INFO] Camera " << cam_id << " started ("
              << cap.get(cv::CAP_PROP_FRAME_WIDTH) << "x"
              << cap.get(cv::CAP_PROP_FRAME_HEIGHT) << " @ "
              << cap.get(cv::CAP_PROP_FPS) << " fps)" << std::endl;

    const std::vector<int> encode_params = {cv::IMWRITE_JPEG_QUALITY, JPEG_QUALITY};
    cv::Mat frame;
    const auto interval = std::chrono::milliseconds(1000 / STREAM_FPS);

    while (g_running.load()) {
        auto t0 = std::chrono::steady_clock::now();

        if (!cap.read(frame) || frame.empty()) {
            std::cerr << "[WARN] Camera " << cam_id << " returned empty frame" << std::endl;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        // Encode to JPEG once; all clients read the same buffer
        buffer.update(frame, encode_params);

        // Sleep only the remaining time to hit target FPS
        auto elapsed = std::chrono::steady_clock::now() - t0;
        if (elapsed < interval) {
            std::this_thread::sleep_for(interval - elapsed);
        }
    }

    cap.release();
    std::cout << "[INFO] Camera " << cam_id << " stopped." << std::endl;
}

// --- Helper: write all bytes or fail ---
static bool write_all(int fd, const void* data, size_t len) {
    const char* p = static_cast<const char*>(data);
    while (len > 0) {
        ssize_t n = ::write(fd, p, len);
        if (n <= 0) return false;
        p   += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

// --- Serve the MJPEG stream to one client ---
void handle_client(int client_socket) {
    // Set a send timeout so broken connections don't block forever
    struct timeval tv{5, 0};  // 5 seconds
    setsockopt(client_socket, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char request_buf[2048];
    int bytes_read = read(client_socket, request_buf, sizeof(request_buf) - 1);
    if (bytes_read <= 0) {
        close(client_socket);
        return;
    }
    request_buf[bytes_read] = '\0';
    std::string request(request_buf);

    // --- Route ---
    bool is_left  = (request.find("GET /video_left")  != std::string::npos);
    bool is_right = (request.find("GET /video_right") != std::string::npos);

    if (!is_left && !is_right) {
        // Serve a simple index page
        const char* html =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/html; charset=utf-8\r\n"
            "Connection: close\r\n\r\n"
            "<!DOCTYPE html><html><head><title>Camera Server</title></head><body>"
            "<h1>C++ Dual-Camera Server</h1>"
            "<h2>Left Eye</h2><img src='/video_left' width='640'>"
            "<h2>Right Eye</h2><img src='/video_right' width='640'>"
            "</body></html>";
        write_all(client_socket, html, strlen(html));
        close(client_socket);
        return;
    }

    FrameBuffer& buffer = is_left ? g_buf_left : g_buf_right;

    // MJPEG response header
    const char* header =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
        "Cache-Control: no-cache, no-store, must-revalidate\r\n"
        "Pragma: no-cache\r\n"
        "Connection: close\r\n\r\n";
    if (!write_all(client_socket, header, strlen(header))) {
        close(client_socket);
        return;
    }

    const auto interval = std::chrono::milliseconds(1000 / STREAM_FPS);

    while (g_running.load()) {
        auto t0 = std::chrono::steady_clock::now();

        std::vector<uchar> jpeg = buffer.get();
        if (jpeg.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        // Build MJPEG part header with Content-Length for robustness
        std::string part_header =
            "--frame\r\n"
            "Content-Type: image/jpeg\r\n"
            "Content-Length: " + std::to_string(jpeg.size()) + "\r\n\r\n";

        if (!write_all(client_socket, part_header.c_str(), part_header.size())) break;
        if (!write_all(client_socket, jpeg.data(), jpeg.size()))               break;
        if (!write_all(client_socket, "\r\n", 2))                             break;

        auto elapsed = std::chrono::steady_clock::now() - t0;
        if (elapsed < interval) {
            std::this_thread::sleep_for(interval - elapsed);
        }
    }

    close(client_socket);
}

// --- Main ---
int main() {
    // Register signals for graceful shutdown
    std::signal(SIGINT,  signal_handler);
    std::signal(SIGTERM, signal_handler);
    std::signal(SIGPIPE, SIG_IGN);  // Ignore broken-pipe; we handle write errors

    // 1. Start capture threads
    std::thread t_left(capture_loop,  CAM_ID_LEFT,  std::ref(g_buf_left));
    std::thread t_right(capture_loop, CAM_ID_RIGHT, std::ref(g_buf_right));

    // 2. Setup listening socket
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        std::cerr << "[ERROR] socket() failed" << std::endl;
        return 1;
    }

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in address{};
    address.sin_family      = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port        = htons(PORT);

    if (bind(server_fd, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) < 0) {
        std::cerr << "[ERROR] bind() failed — is port " << PORT << " already in use?" << std::endl;
        close(server_fd);
        return 1;
    }

    if (listen(server_fd, BACKLOG) < 0) {
        std::cerr << "[ERROR] listen() failed" << std::endl;
        close(server_fd);
        return 1;
    }

    std::cout << "[INFO] Server listening on http://0.0.0.0:" << PORT << std::endl;

    // 3. Accept loop (with timeout so we can check g_running)
    while (g_running.load()) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(server_fd, &read_fds);

        struct timeval tv{1, 0};  // 1-second timeout
        int sel = select(server_fd + 1, &read_fds, nullptr, nullptr, &tv);
        if (sel > 0 && FD_ISSET(server_fd, &read_fds)) {
            int client = accept(server_fd, nullptr, nullptr);
            if (client >= 0) {
                std::thread(handle_client, client).detach();
            }
        }
    }

    // 4. Cleanup
    std::cout << "\n[INFO] Shutting down..." << std::endl;
    close(server_fd);
    t_left.join();
    t_right.join();

    return 0;
}