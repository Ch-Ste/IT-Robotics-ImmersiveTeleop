#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <vector>
#include <string>

// --- WINDOWS SOCKET REPLACEMENT ---
#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    // Link with ws2_32.lib
    #pragma comment(lib, "ws2_32.lib")
    typedef int socklen_t;
    #define close closesocket
#else
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <unistd.h>
#endif

#include <cstring>

#define CAM_ID_LEFT 0
#define CAM_ID_RIGHT 1
#define PORT 2600

cv::Mat frame_left, frame_right;
std::mutex mtx_left, mtx_right;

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

        {
            std::lock_guard<std::mutex> lock(*mtx);
            *frame_ptr = temp.clone();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void handle_client(int client_socket) {
    char buffer[1024];
    // Use recv instead of read for Windows compatibility
    int bytes_read = recv(client_socket, buffer, sizeof(buffer) - 1, 0);
    if (bytes_read <= 0) {
        close(client_socket);
        return;
    }
    buffer[bytes_read] = '\0';

    std::string request(buffer);
    bool is_left = (request.find("GET /video_left") != std::string::npos);
    bool is_right = (request.find("GET /video_right") != std::string::npos);

    if (!is_left && !is_right) {
        const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
                          "<h1>C++ Camera Server (Windows/MinGW)</h1>"
                          "<p><a href='/video_left'>Left Eye</a></p>"
                          "<p><a href='/video_right'>Right Eye</a></p>";
        send(client_socket, msg, strlen(msg), 0);
        close(client_socket);
        return;
    }

    const char* header = "HTTP/1.1 200 OK\r\n"
                         "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
    send(client_socket, header, strlen(header), 0);

    std::vector<uchar> buf;
    while (true) {
        cv::Mat img;
        if (is_left) {
            std::lock_guard<std::mutex> lock(mtx_left);
            if (!frame_left.empty()) img = frame_left.clone();
        } else {
            std::lock_guard<std::mutex> lock(mtx_right);
            if (!frame_right.empty()) img = frame_right.clone();
        }

        if (!img.empty()) {
            cv::imencode(".jpg", img, buf);
            std::string boundary = "--frame\r\nContent-Type: image/jpeg\r\n\r\n";
            
            // Use send instead of write for Windows compatibility
            if (send(client_socket, boundary.c_str(), boundary.size(), 0) < 0) break;
            if (send(client_socket, (const char*)buf.data(), buf.size(), 0) < 0) break;
            if (send(client_socket, "\r\n", 2, 0) < 0) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
    close(client_socket);
}

int main() {
#ifdef _WIN32
    // Start Winsock
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        std::cerr << "WSAStartup failed." << std::endl;
        return 1;
    }
#endif

    std::thread t1(capture_loop, CAM_ID_LEFT, &frame_left, &mtx_left);
    std::thread t2(capture_loop, CAM_ID_RIGHT, &frame_right, &mtx_right);
    t1.detach();
    t2.detach();

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd == -1) {
        std::cerr << "Socket creation failed." << std::endl;
        return 1;
    }

    sockaddr_in address;
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);

    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        std::cerr << "Bind failed." << std::endl;
        return 1;
    }

    listen(server_fd, 10);
    std::cout << "Server running on port " << PORT << "..." << std::endl;

    while (true) {
        int new_socket = accept(server_fd, nullptr, nullptr);
        if (new_socket != -1) {
            std::thread(handle_client, new_socket).detach();
        }
    }

#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}