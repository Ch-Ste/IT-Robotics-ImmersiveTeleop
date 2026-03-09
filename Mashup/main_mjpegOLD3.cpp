// --- VR TELEPRESENCE SERVER (MJPEG VERSION - OPTIMIZED) ---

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
#include <sstream>

#define PORT 2600
#define CAM_ID_LEFT 0
#define CAM_ID_RIGHT 1
#define VIDEO_WIDTH 1280
#define VIDEO_HEIGHT 720
#define VIDEO_FPS 30
#define JPEG_QUALITY 80

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

struct StreamStats {
    int frame_count = 0;
    std::chrono::high_resolution_clock::time_point start_time;
    
    void reset() {
        frame_count = 0;
        start_time = std::chrono::high_resolution_clock::now();
    }
    
    double getFPS() {
        auto elapsed = std::chrono::high_resolution_clock::now() - start_time;
        double sec = std::chrono::duration<double>(elapsed).count();
        if (sec > 0) return frame_count / sec;
        return 0;
    }
};

void stream_mjpeg(int client_socket, const std::string& stream_type) {
    // Send HTTP headers for MJPEG stream
    std::string header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: multipart/x-mixed-replace; boundary=BOUNDARY\r\n"
                        "Cache-Control: no-cache\r\n"
                        "Connection: close\r\n"
                        "Access-Control-Allow-Origin: *\r\n"
                        "\r\n";
    
    ssize_t sent = send(client_socket, header.c_str(), header.length(), 0);
    if (sent < 0) {
        std::cerr << "✗ Failed to send header" << std::endl;
        close(client_socket);
        return;
    }

    std::cout << "✓ MJPEG Stream started: " << stream_type << std::endl;

    StreamStats stats;
    stats.reset();

    std::vector<int> jpeg_params = {cv::IMWRITE_JPEG_QUALITY, JPEG_QUALITY};
    
    // Stream frames
    while (true) {
        cv::Mat frame;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (stream_type == "left" && !frame_left.empty()) {
                frame = frame_left.clone();
            } else if (stream_type == "right" && !frame_right.empty()) {
                frame = frame_right.clone();
            }
        }

        if (!frame.empty()) {
            // Encode frame to JPEG
            std::vector<uchar> jpeg_buffer;
            bool encode_success = cv::imencode(".jpg", frame, jpeg_buffer, jpeg_params);
            
            if (!encode_success) {
                std::cerr << "✗ Failed to encode JPEG" << std::endl;
                break;
            }

            // Create MJPEG frame
            std::ostringstream oss;
            oss << "--BOUNDARY\r\n"
                << "Content-Type: image/jpeg\r\n"
                << "Content-Length: " << jpeg_buffer.size() << "\r\n"
                << "Content-Type: image/jpeg\r\n"
                << "\r\n";

            std::string frame_header = oss.str();

            // Send frame header
            sent = send(client_socket, frame_header.c_str(), frame_header.length(), 0);
            if (sent < 0) {
                std::cout << "  Client disconnected: " << stream_type << std::endl;
                break;
            }

            // Send JPEG data
            sent = send(client_socket, (char*)jpeg_buffer.data(), jpeg_buffer.size(), 0);
            if (sent < 0) {
                std::cout << "  Client disconnected: " << stream_type << std::endl;
                break;
            }

            // Send boundary
            sent = send(client_socket, "\r\n", 2, 0);
            if (sent < 0) {
                std::cout << "  Client disconnected: " << stream_type << std::endl;
                break;
            }

            stats.frame_count++;

            // Print stats every 30 frames
            if (stats.frame_count % 30 == 0) {
                std::cout << "  " << stream_type << " | Frames: " << stats.frame_count 
                         << " | FPS: " << (int)stats.getFPS() << std::endl;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(33)); // ~30 FPS
    }

    close(client_socket);
    std::cout << "  Stream ended: " << stream_type << " (" << stats.frame_count << " frames)" << std::endl;
}

void handle_http_request(int client_socket) {
    char buffer[1024] = {0};
    ssize_t bytes_received = recv(client_socket, buffer, sizeof(buffer) - 1, 0);
    
    if (bytes_received <= 0) {
        close(client_socket);
        return;
    }

    buffer[bytes_received] = '\0';
    std::string request(buffer);

    std::cout << "✓ Request received" << std::endl;

    // Parse request
    if (request.find("GET /video_left") != std::string::npos) {
        stream_mjpeg(client_socket, "left");
    } else if (request.find("GET /video_right") != std::string::npos) {
        stream_mjpeg(client_socket, "right");
    } else if (request.find("GET /") != std::string::npos) {
        // Send status page
        std::string response = "HTTP/1.1 200 OK\r\n"
                              "Content-Type: text/html\r\n"
                              "Access-Control-Allow-Origin: *\r\n"
                              "\r\n"
                              "<html>"
                              "<head><title>VR Telepresence</title></head>"
                              "<body style='background:#000;color:#0f0;font-family:Arial;padding:20px;'>"
                              "<h1>✓ MJPEG Server Running</h1>"
                              "<p>IP: 172.30.152.62:2600</p>"
                              "<p><a href='/video_left' style='color:#0f0;'>Left Camera Stream</a></p>"
                              "<p><a href='/video_right' style='color:#0f0;'>Right Camera Stream</a></p>"
                              "</body>"
                              "</html>";
        send(client_socket, response.c_str(), response.length(), 0);
        close(client_socket);
    } else {
        const char* error = "HTTP/1.1 400 Bad Request\r\n\r\n";
        send(client_socket, error, strlen(error), 0);
        close(client_socket);
    }
}

void capture_camera_thread(int camera_id, bool is_left) {
    cv::VideoCapture cap(camera_id);
    
    if (!cap.isOpened()) {
        std::cerr << "✗ Failed to open camera " << camera_id << std::endl;
        return;
    }

    // Set camera properties
    cap.set(cv::CAP_PROP_FRAME_WIDTH, VIDEO_WIDTH);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, VIDEO_HEIGHT);
    cap.set(cv::CAP_PROP_FPS, VIDEO_FPS);
    
    // Get actual resolution
    int actual_width = (int)cap.get(cv::CAP_PROP_FRAME_WIDTH);
    int actual_height = (int)cap.get(cv::CAP_PROP_FRAME_HEIGHT);
    double actual_fps = cap.get(cv::CAP_PROP_FPS);
    
    std::cout << "✓ Camera " << camera_id << " opened: " 
              << actual_width << "x" << actual_height << " @ " << (int)actual_fps << "fps" << std::endl;

    cv::Mat frame;
    int frame_count = 0;
    
    while (true) {
        cap >> frame;
        
        if (!frame.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            
            if (frame.cols != VIDEO_WIDTH || frame.rows != VIDEO_HEIGHT) {
                cv::resize(frame, frame, cv::Size(VIDEO_WIDTH, VIDEO_HEIGHT));
            }
            
            if (is_left) {
                frame_left = frame.clone();
            } else {
                frame_right = frame.clone();
            }
            
            frame_count++;
        }
        
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void accept_connections_thread(int server_socket) {
    while (true) {
        sockaddr_in client_addr;
        socklen_t client_addr_len = sizeof(client_addr);
        
        int client_socket = accept(server_socket, (struct sockaddr*)&client_addr, &client_addr_len);
        
        if (client_socket < 0) {
            std::cerr << "✗ Accept failed" << std::endl;
            continue;
        }

        std::cout << "✓ Client connected" << std::endl;
        
        // Handle each client in a separate thread
        std::thread(&handle_http_request, client_socket).detach();
    }
}

int main() {
    // Ignore broken pipe signals
    signal(SIGPIPE, SIG_IGN);

    std::cout << "\n╔════════════════════════════════════╗" << std::endl;
    std::cout << "║  VR TELEPRESENCE - MJPEG SERVER   ║" << std::endl;
    std::cout << "║  172.30.152.62:2600                ║" << std::endl;
    std::cout << "╚════════════════════════════════════╝\n" << std::endl;

    // Start camera capture threads
    std::cout << "Starting cameras..." << std::endl;
    std::thread camera_left(capture_camera_thread, CAM_ID_LEFT, true);
    std::thread camera_right(capture_camera_thread, CAM_ID_RIGHT, false);
    camera_left.detach();
    camera_right.detach();

    // Give cameras time to initialize
    std::this_thread::sleep_for(std::chrono::seconds(2));

    // Create server socket
    int server_socket = socket(AF_INET, SOCK_STREAM, 0);
    if (server_socket < 0) {
        std::cerr << "✗ Failed to create socket" << std::endl;
        return 1;
    }

    // Set socket options
    int opt = 1;
    if (setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        std::cerr << "✗ Failed to set socket option" << std::endl;
        return 1;
    }

    // Bind socket
    sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(PORT);

    if (bind(server_socket, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        std::cerr << "✗ Failed to bind socket to port " << PORT << std::endl;
        return 1;
    }

    // Listen for connections
    if (listen(server_socket, 10) < 0) {
        std::cerr << "✗ Failed to listen on socket" << std::endl;
        return 1;
    }

    std::cout << "✓ Server listening on port " << PORT << std::endl;
    std::cout << "✓ Access at: http://172.30.152.62:" << PORT << "/video_left" << std::endl;
    std::cout << "✓ Access at: http://172.30.152.62:" << PORT << "/video_right" << std::endl;
    std::cout << "\nWaiting for clients...\n" << std::endl;

    // Accept connections
    accept_connections_thread(server_socket);

    close(server_socket);
    return 0;
}