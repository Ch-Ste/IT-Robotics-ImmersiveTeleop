// --- VR TELEPRESENCE SERVER (H.264 - PROPER MP4 FILES) ---

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <signal.h>
#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <cstring>
#include <chrono>
#include <fstream>
#include <cstdlib>

#define PORT 2600
#define VIDEO_WIDTH 1280
#define VIDEO_HEIGHT 720
#define VIDEO_FPS 30

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

// Use FFmpeg CLI to create MP4 files
void create_mp4_stream(const std::string& side) {
    std::string fifo_path = "/tmp/stream_" + side + ".h264";
    std::string mp4_path = "/tmp/stream_" + side + ".mp4";

    // Create named pipe
    system(("mkfifo " + fifo_path + " 2>/dev/null").c_str());

    // FFmpeg process to convert H.264 to MP4
    std::string cmd = "ffmpeg -f h264 -i " + fifo_path + " -c:v libx264 -preset ultrafast "
                     "-tune zerolatency -f mp4 -movflags empty_moov+" + mp4_path + " 2>/dev/null &";
    system(cmd.c_str());
}

void encode_and_write_h264(int client_socket, const std::string& side) {
    // Use FFmpeg command line to encode video and send as MP4
    std::string url = "pipe:1";
    
    std::string cmd = "ffmpeg "
        "-f rawvideo "
        "-pixel_format bgr24 "
        "-video_size " + std::to_string(VIDEO_WIDTH) + "x" + std::to_string(VIDEO_HEIGHT) + " "
        "-framerate " + std::to_string(VIDEO_FPS) + " "
        "-i /dev/stdin "
        "-c:v libx264 "
        "-preset ultrafast "
        "-tune zerolatency "
        "-f mp4 "
        "-movflags empty_moov "
        "pipe:1 "
        "2>/dev/null";

    FILE* ffmpeg_pipe = popen(cmd.c_str(), "w");
    if (!ffmpeg_pipe) {
        std::cerr << "Failed to start FFmpeg" << std::endl;
        close(client_socket);
        return;
    }

    // Send HTTP headers
    std::string header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: video/mp4\r\n"
                        "Cache-Control: no-cache\r\n"
                        "Connection: close\r\n"
                        "Access-Control-Allow-Origin: *\r\n"
                        "\r\n";
    send(client_socket, header.c_str(), header.length(), 0);

    std::cout << "✓ MP4 Stream started: " << side << std::endl;

    auto start = std::chrono::high_resolution_clock::now();
    int frames = 0;

    while (frames < 3000) { // ~100 seconds
        cv::Mat img;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            img = (side == "left") ? frame_left.clone() : frame_right.clone();
        }

        if (!img.empty()) {
            // Ensure correct size
            if (img.cols != VIDEO_WIDTH || img.rows != VIDEO_HEIGHT) {
                cv::resize(img, img, cv::Size(VIDEO_WIDTH, VIDEO_HEIGHT));
            }

            // Write BGR frame to FFmpeg stdin
            size_t written = fwrite(img.data, 1, img.total() * img.channels(), ffmpeg_pipe);
            if (written == 0) {
                std::cout << "  FFmpeg pipe closed" << std::endl;
                break;
            }
            fflush(ffmpeg_pipe);

            frames++;
            if (frames % 30 == 0) {
                auto elapsed = std::chrono::high_resolution_clock::now() - start;
                double sec = std::chrono::duration<double>(elapsed).count();
                std::cout << "  " << side << ": " << (int)(frames / sec) << " fps" << std::endl;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    pclose(ffmpeg_pipe);
    close(client_socket);
    std::cout << "  Stream ended: " << side << std::endl;
}

void handle_request(int sock) {
    char buf[512];
    int n = recv(sock, buf, 511, 0);
    if (n <= 0) { close(sock); return; }
    buf[n] = '\0';

    std::string req(buf);
    std::cout << "Request: " << req.substr(0, 50) << "..." << std::endl;

    if (req.find("/video_left") != std::string::npos) {
        std::thread(encode_and_write_h264, sock, "left").detach();
    } else if (req.find("/video_right") != std::string::npos) {
        std::thread(encode_and_write_h264, sock, "right").detach();
    } else {
        const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
                         "<html><body style='background:#000;color:#0f0;'>"
                         "<h1>✓ H.264 MP4 Server Running</h1>"
                         "<p>IP: 172.30.152.62:" PORT "</p>"
                         "</body></html>";
        send(sock, msg, strlen(msg), 0);
        close(sock);
    }
}

void capture(int cam, bool is_left) {
    cv::VideoCapture cap(cam);
    if (!cap.isOpened()) {
        std::cerr << "✗ Camera " << cam << " failed" << std::endl;
        return;
    }

    cap.set(cv::CAP_PROP_FRAME_WIDTH, VIDEO_WIDTH);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, VIDEO_HEIGHT);
    cap.set(cv::CAP_PROP_FPS, VIDEO_FPS);

    std::cout << "✓ Camera " << cam << " opened" << std::endl;

    cv::Mat tmp;
    while (true) {
        cap >> tmp;
        if (!tmp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) frame_left = tmp.clone();
            else frame_right = tmp.clone();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);

    std::cout << "\n╔════════════════════════════════════╗" << std::endl;
    std::cout << "║  H.264 MP4 STREAMING SERVER        ║" << std::endl;
    std::cout << "║  172.30.152.62:2600                ║" << std::endl;
    std::cout << "╚════════════════════════════════════╝\n" << std::endl;

    // Start camera capture
    std::thread(capture, 0, true).detach();
    std::thread(capture, 1, false).detach();
    std::this_thread::sleep_for(std::chrono::seconds(1));

    // Create server
    int server = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(server, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        std::cerr << "✗ Bind failed" << std::endl;
        return 1;
    }

    listen(server, 5);
    std::cout << "✓ Server listening on port " << PORT << std::endl;

    while (true) {
        int sock = accept(server, nullptr, nullptr);
        if (sock > 0) {
            std::thread(handle_request, sock).detach();
        }
    }

    return 0;
}