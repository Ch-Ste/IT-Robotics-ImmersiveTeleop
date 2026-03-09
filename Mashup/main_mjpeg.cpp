// --- 3-AXIS ROBOT SERVER (MJPEG VERSION - CAMERA ONLY) ---

#include <sys/types.h>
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

// --- CONFIGURATION ---
#define PORT 2600
#define CAM_ID_LEFT 0
#define CAM_ID_RIGHT 1

// --- GLOBALS ---
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

// --- HTTP SERVER ---
void handle_client(int client_socket) {
    char buffer[1024];
    ssize_t bytes = recv(client_socket, buffer, 1023, 0);
    if (bytes <= 0) { close(client_socket); return; }
    buffer[bytes] = '\0';
    std::string request(buffer);

    // --- CAMERA STREAMS (MJPEG) ---
    bool is_left = (request.find("/video_left") != std::string::npos);
    bool is_right = (request.find("/video_right") != std::string::npos);

    if (is_left || is_right) {
        const char* header = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
        send(client_socket, header, (int)strlen(header), 0);
        
        std::vector<uchar> buf;
        int frame_count = 0;
        
        while (true) {
            cv::Mat img;
            {
                std::lock_guard<std::mutex> lock(mtx_frames);
                if (is_left && !frame_left.empty()) {
                    img = frame_left.clone();
                } else if (is_right && !frame_right.empty()) {
                    img = frame_right.clone();
                }
            }
            
            if (!img.empty()) {
                cv::imencode(".jpg", img, buf);
                
                std::string boundary = "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " 
                                     + std::to_string(buf.size()) + "\r\n\r\n";
                
                if (send(client_socket, boundary.c_str(), (int)boundary.size(), 0) < 0) break;
                if (send(client_socket, (char*)buf.data(), (int)buf.size(), 0) < 0) break;
                if (send(client_socket, "\r\n", 2, 0) < 0) break;
                
                frame_count++;
                if (frame_count % 30 == 0) {
                    std::cout << "  " << (is_left ? "LEFT" : "RIGHT") << " camera: " 
                              << frame_count << " frames sent" << std::endl;
                }
            }
            
            std::this_thread::sleep_for(std::chrono::milliseconds(33));  // ~30 FPS
        }
        
        close(client_socket);
        std::cout << "  Client disconnected" << std::endl;
        return;
    }
    
    // --- DEFAULT PAGE ---
    const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
                     "<html><body>"
                     "<h1>VR Telepresence Server</h1>"
                     "<p><a href='/video_left'>Left Camera Stream</a></p>"
                     "<p><a href='/video_right'>Right Camera Stream</a></p>"
                     "</body></html>";
    send(client_socket, msg, (int)strlen(msg), 0);
    close(client_socket);
}

// --- CAMERA CAPTURE ---
void capture_loop(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) {
        std::cerr << "✗ Could not open camera " << cam_id << std::endl;
        return;
    }
    
    // Set resolution (adjust if needed)
    cap.set(cv::CAP_PROP_FRAME_WIDTH, 1280);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, 720);
    cap.set(cv::CAP_PROP_FPS, 30);
    
    int width = (int)cap.get(cv::CAP_PROP_FRAME_WIDTH);
    int height = (int)cap.get(cv::CAP_PROP_FRAME_HEIGHT);
    int fps = (int)cap.get(cv::CAP_PROP_FPS);
    
    std::cout << "✓ Camera " << cam_id << " opened: " << width << "x" << height << " @ " << fps << "fps" << std::endl;
    
    cv::Mat temp;
    int frame_count = 0;
    
    while (true) {
        cap >> temp;
        
        if (!temp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) {
                frame_left = temp.clone();
            } else {
                frame_right = temp.clone();
            }
            frame_count++;
        }
        
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);

    std::cout << "\n╔═══════════════════════════════════╗" << std::endl;
    std::cout << "║  VR TELEPRESENCE - CAMERA ONLY    ║" << std::endl;
    std::cout << "╚═══════════════════════════════════╝\n" << std::endl;

    // Start camera capture threads
    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    t1.detach();
    t2.detach();

    // Create server socket
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);
    
    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        std::cerr << "✗ BIND ERROR" << std::endl;
        return 1;
    }
    
    listen(server_fd, 10);

    std::cout << "✓ MJPEG Server running on port " << PORT << std::endl;
    std::cout << "  http://localhost:" << PORT << "/video_left" << std::endl;
    std::cout << "  http://localhost:" << PORT << "/video_right" << std::endl;
    std::cout << "  http://<your-ip>:" << PORT << "/video_left" << std::endl;
    std::cout << "  http://<your-ip>:" << PORT << "/video_right\n" << std::endl;

    while (true) {
        int new_sock = accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) {
            std::thread(handle_client, new_sock).detach();
        }
    }

    close(server_fd);
    return 0;
}