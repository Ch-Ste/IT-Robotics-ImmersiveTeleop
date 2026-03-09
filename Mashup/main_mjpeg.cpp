// --- VR TELEPRESENCE SERVER (LOW-LATENCY MJPEG + BLUETOOTH) ---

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
#include <atomic>

#define PORT 2600
#define CAM_ID_LEFT 0
#define CAM_ID_RIGHT 1

// Resolution presets
enum Resolution {
    RES_360P = 0,  // 640x360   - Ultra-low latency
    RES_480P = 1,  // 854x480   - Low latency
    RES_720P = 2,  // 1280x720  - Balanced
    RES_1080P = 3  // 1920x1080 - High quality
};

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

std::atomic<Resolution> current_resolution{RES_480P};
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;
std::atomic<int> active_streams{0};

struct StreamStats {
    int frame_count = 0;
    int bytes_sent = 0;
    std::chrono::high_resolution_clock::time_point start_time;
    
    void reset() {
        frame_count = 0;
        bytes_sent = 0;
        start_time = std::chrono::high_resolution_clock::now();
    }
    
    double getFPS() {
        auto elapsed = std::chrono::high_resolution_clock::now() - start_time;
        double sec = std::chrono::duration<double>(elapsed).count();
        if (sec > 0) return frame_count / sec;
        return 0;
    }
    
    double getMbps() {
        auto elapsed = std::chrono::high_resolution_clock::now() - start_time;
        double sec = std::chrono::duration<double>(elapsed).count();
        if (sec > 0) return (bytes_sent * 8) / (sec * 1000000.0);
        return 0;
    }
};

void stream_mjpeg(int client_socket, const std::string& stream_type, Resolution res) {
    active_streams++;
    
    ResolutionConfig cfg = RESOLUTIONS[res];
    
    // Send HTTP headers for MJPEG stream
    std::string header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: multipart/x-mixed-replace; boundary=BOUNDARY\r\n"
                        "Cache-Control: no-cache\r\n"
                        "Connection: close\r\n"
                        "Access-Control-Allow-Origin: *\r\n"
                        "X-Content-Type-Options: nosniff\r\n"
                        "\r\n";
    
    ssize_t sent = send(client_socket, header.c_str(), header.length(), 0);
    if (sent < 0) {
        std::cerr << "✗ Failed to send header" << std::endl;
        close(client_socket);
        active_streams--;
        return;
    }

    std::cout << "✓ MJPEG Stream (" << cfg.name << "): " << stream_type << std::endl;

    StreamStats stats;
    stats.reset();

    std::vector<int> jpeg_params = {cv::IMWRITE_JPEG_QUALITY, cfg.jpeg_quality};
    
    // Stream frames with minimal latency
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
            // Resize if needed (happens only if resolution changed)
            if (frame.cols != cfg.width || frame.rows != cfg.height) {
                cv::resize(frame, frame, cv::Size(cfg.width, cfg.height), 0, 0, cv::INTER_LINEAR);
            }

            // Encode frame to JPEG
            std::vector<uchar> jpeg_buffer;
            bool encode_success = cv::imencode(".jpg", frame, jpeg_buffer, jpeg_params);
            
            if (!encode_success) {
                std::cerr << "✗ Failed to encode JPEG" << std::endl;
                break;
            }

            // Create MJPEG frame header
            std::ostringstream oss;
            oss << "--BOUNDARY\r\n"
                << "Content-Type: image/jpeg\r\n"
                << "Content-Length: " << jpeg_buffer.size() << "\r\n"
                << "\r\n";

            std::string frame_header = oss.str();

            // Send frame header
            sent = send(client_socket, frame_header.c_str(), frame_header.length(), 0);
            if (sent < 0) break;
            stats.bytes_sent += sent;

            // Send JPEG data
            sent = send(client_socket, (char*)jpeg_buffer.data(), jpeg_buffer.size(), 0);
            if (sent < 0) break;
            stats.bytes_sent += sent;

            // Send boundary
            sent = send(client_socket, "\r\n", 2, 0);
            if (sent < 0) break;
            stats.bytes_sent += 2;

            stats.frame_count++;

            // Print stats every 30 frames
            if (stats.frame_count % 30 == 0) {
                std::cout << "  " << stream_type << " | FPS: " << (int)stats.getFPS() 
                         << " | Mbps: " << (int)(stats.getMbps() * 10) / 10.0 << std::endl;
            }
        }

        // Ultra-low latency: skip frames if buffer is full
        std::this_thread::sleep_for(std::chrono::milliseconds(16)); // ~60 FPS max
    }

    close(client_socket);
    active_streams--;
    std::cout << "  Stream ended: " << stream_type << " (" << stats.frame_count << " frames, " 
             << (int)stats.getMbps() << " Mbps avg)" << std::endl;
}

void handle_http_request(int client_socket) {
    char buffer[512] = {0};
    ssize_t bytes_received = recv(client_socket, buffer, sizeof(buffer) - 1, 0);
    
    if (bytes_received <= 0) {
        close(client_socket);
        return;
    }

    buffer[bytes_received] = '\0';
    std::string request(buffer);

    // Parse resolution from query string
    Resolution res = RES_480P;
    
    if (request.find("?res=360") != std::string::npos) res = RES_360P;
    else if (request.find("?res=480") != std::string::npos) res = RES_480P;
    else if (request.find("?res=720") != std::string::npos) res = RES_720P;
    else if (request.find("?res=1080") != std::string::npos) res = RES_1080P;

    current_resolution.store(res);

    // Route requests
    if (request.find("GET /video_left") != std::string::npos) {
        stream_mjpeg(client_socket, "left", res);
    } else if (request.find("GET /video_right") != std::string::npos) {
        stream_mjpeg(client_socket, "right", res);
    } else if (request.find("GET /status") != std::string::npos) {
        std::string status = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n"
                           "{\"streams\":" + std::to_string(active_streams) + 
                           ",\"resolution\":\"" + RESOLUTIONS[res].name + "\"}";
        send(client_socket, status.c_str(), status.length(), 0);
        close(client_socket);
    } else {
        // Send control page with resolution selector
        std::string response = "HTTP/1.1 200 OK\r\n"
                              "Content-Type: text/html\r\n"
                              "Access-Control-Allow-Origin: *\r\n"
                              "\r\n"
                              "<!DOCTYPE html>"
                              "<html><head><title>VR Stream</title>"
                              "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                              "<style>"
                              "body{background:#000;color:#0f0;font-family:Arial;padding:20px;margin:0;}"
                              "h1{color:#00ff00;text-shadow:0 0 10px #00ff00;}"
                              ".control{margin:20px 0;padding:15px;background:#111;border-radius:8px;}"
                              "button{padding:10px 20px;margin:5px;background:#00ff00;color:#000;border:none;border-radius:5px;cursor:pointer;font-weight:bold;}"
                              "button:hover{background:#00cc00;}"
                              ".status{color:#888;margin:10px 0;}"
                              "</style></head>"
                              "<body>"
                              "<h1>VR Telepresence</h1>"
                              "<p>IP: 172.30.152.62:2600</p>"
                              "<div class='control'>"
                              "<h2>Resolution:</h2>"
                              "<button onclick=\"location.href='/video_left?res=360'\">360P</button>"
                              "<button onclick=\"location.href='/video_left?res=480'\">480P</button>"
                              "<button onclick=\"location.href='/video_left?res=720'\">720P</button>"
                              "<button onclick=\"location.href='/video_left?res=1080'\">1080P</button>"
                              "</div>"
                              "<div class='control'>"
                              "<button onclick=\"location.href='/video_left'\">Left Camera</button>"
                              "<button onclick=\"location.href='/video_right'\">Right Camera</button>"
                              "</div>"
                              "<div class='status' id='status'>Status: Ready</div>"
                              "<script>"
                              "setInterval(() => {"
                              "fetch('/status').then(r=>r.json()).then(d=>{"
                              "document.getElementById('status').innerText='Streams: '+d.streams+' | '+d.resolution;"
                              "}).catch(e=>console.log(e));"
                              "}, 1000);"
                              "</script>"
                              "</body></html>";
        send(client_socket, response.c_str(), response.length(), 0);
        close(client_socket);
    }
}

void capture_camera_thread(int camera_id, bool is_left) {
    cv::VideoCapture cap(camera_id);
    
    if (!cap.isOpened()) {
        std::cerr << "✗ Failed to open camera " << camera_id << std::endl;
        return;
    }

    // Optimize camera settings for low latency
    cap.set(cv::CAP_PROP_BUFFERSIZE, 1);  // Single buffer - lowest latency
    cap.set(cv::CAP_PROP_FPS, 60);        // High FPS capture
    
    std::cout << "✓ Camera " << camera_id << " opened (low-latency mode)" << std::endl;

    cv::Mat frame;
    
    while (true) {
        if (!cap.read(frame)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        
        if (!frame.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            
            if (is_left) {
                frame_left = frame.clone();
            } else {
                frame_right = frame.clone();
            }
        }
        
        // No sleep - capture as fast as possible
    }
}

void accept_connections_thread(int server_socket) {
    while (true) {
        sockaddr_in client_addr;
        socklen_t client_addr_len = sizeof(client_addr);
        
        int client_socket = accept(server_socket, (struct sockaddr*)&client_addr, &client_addr_len);
        
        if (client_socket < 0) continue;

        std::thread(&handle_http_request, client_socket).detach();
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);

    std::cout << "\n╔════════════════════════════════════╗" << std::endl;
    std::cout << "║  LOW-LATENCY MJPEG SERVER          ║" << std::endl;
    std::cout << "║  172.30.152.62:2600                ║" << std::endl;
    std::cout << "║  Resolution: Selectable (360-1080) ║" << std::endl;
    std::cout << "╚════════════════════════════════════╝\n" << std::endl;

    std::cout << "Starting cameras (low-latency mode)..." << std::endl;
    std::thread camera_left(capture_camera_thread, CAM_ID_LEFT, true);
    std::thread camera_right(capture_camera_thread, CAM_ID_RIGHT, false);
    camera_left.detach();
    camera_right.detach();

    std::this_thread::sleep_for(std::chrono::seconds(1));

    int server_socket = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(PORT);

    bind(server_socket, (struct sockaddr*)&server_addr, sizeof(server_addr));
    listen(server_socket, 10);

    std::cout << "✓ Server listening on port " << PORT << std::endl;
    std::cout << "✓ Available resolutions:" << std::endl;
    for (int i = 0; i < 4; i++) {
        std::cout << "  - " << RESOLUTIONS[i].name << " (Quality: " << RESOLUTIONS[i].jpeg_quality << ")" << std::endl;
    }
    std::cout << "\n✓ Open: http://172.30.152.62:" << PORT << "\n" << std::endl;

    accept_connections_thread(server_socket);

    close(server_socket);
    return 0;
}