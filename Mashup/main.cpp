// --- 3-AXIS ROBOT SERVER ---

#if defined(_WIN32) || defined(_WIN64)
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  #pragma comment(lib, "ws2_32.lib")
  #define close closesocket
#endif

#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
#include <cstring>
#include "dynamixel_sdk.h"

// --- CONFIGURATION ---
#define PORT 2600
#define CAM_ID_LEFT 0
#define CAM_ID_RIGHT 1

// Motor IDs (Must match what you set in Wizard!)
#define ID_ALPHA 1  // Pan (Left/Right)
#define ID_BETA  2  // Tilt (Up/Down)
#define ID_GAMMA 3  // Roll (Head Tilt)

#define BAUDRATE 1000000
#define DEVICENAME "COM8"  // <--- CHECK YOUR COM PORT
#define PROTOCOL_VERSION 1.0

// Memory Addresses for AX-12A
#define ADDR_MX_TORQUE_ENABLE 24
#define ADDR_MX_GOAL_POSITION 30
#define LEN_MX_GOAL_POSITION  2   // 2 bytes for position

// --- GLOBALS ---
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

// Thread-safe targets for 3 motors (Default 512 = Center)
std::atomic<int> target_alpha(512);
std::atomic<int> target_beta(512);
std::atomic<int> target_gamma(512);

// --- MOTOR THREAD (SyncWrite Implementation) ---
void motor_thread_func() {
    dynamixel::PortHandler *portHandler = dynamixel::PortHandler::getPortHandler(DEVICENAME);
    dynamixel::PacketHandler *packetHandler = dynamixel::PacketHandler::getPacketHandler(PROTOCOL_VERSION);
    
    // Initialize SyncWrite Group
    dynamixel::GroupSyncWrite groupSyncWrite(portHandler, packetHandler, ADDR_MX_GOAL_POSITION, LEN_MX_GOAL_POSITION);

    if (!portHandler->openPort() || !portHandler->setBaudRate(BAUDRATE)) {
        std::cerr << "MOTOR ERROR: Could not open " << DEVICENAME << std::endl;
        return;
    }

    // Enable Torque for all 3 motors
    uint8_t dxl_error = 0;
    packetHandler->write1ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_BETA,  ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);

    std::cout << "3-Axis Motor Thread Started." << std::endl;

    while (true) {
        // 1. Get targets
        int p1 = target_alpha.load();
        int p2 = target_beta.load();
        int p3 = target_gamma.load();

        // 2. Prepare Data (Split int into Low Byte and High Byte)
        uint8_t param_1[2] = { DXL_LOBYTE(p1), DXL_HIBYTE(p1) };
        uint8_t param_2[2] = { DXL_LOBYTE(p2), DXL_HIBYTE(p2) };
        uint8_t param_3[2] = { DXL_LOBYTE(p3), DXL_HIBYTE(p3) };

        // 3. Add to SyncWrite Packet
        groupSyncWrite.clearParam();
        groupSyncWrite.addParam(ID_ALPHA, param_1);
        groupSyncWrite.addParam(ID_BETA,  param_2);
        groupSyncWrite.addParam(ID_GAMMA, param_3);

        // 4. BLAST DATA (Send everything at once!)
        groupSyncWrite.txPacket();

        std::this_thread::sleep_for(std::chrono::milliseconds(20)); // Update 50 times/sec
    }
}

// --- HTTP SERVER ---
void handle_client(int client_socket) {
    char buffer[1024];
    int bytes = recv(client_socket, buffer, 1023, 0);
    if (bytes <= 0) { close(client_socket); return; }
    buffer[bytes] = '\0';
    std::string request(buffer);

    // --- CASE 1: 3-AXIS COMMAND ---
    // Format: "GET /set_pose?a=512&b=512&c=512"
    if (request.find("GET /set_pose?") != std::string::npos) {
        
        // Parse A (Alpha)
        size_t idx_a = request.find("a=");
        if (idx_a != std::string::npos) target_alpha.store(std::stoi(request.substr(idx_a + 2)));

        // Parse B (Beta)
        size_t idx_b = request.find("b=");
        if (idx_b != std::string::npos) target_beta.store(std::stoi(request.substr(idx_b + 2)));

        // Parse C (Gamma)
        size_t idx_c = request.find("c=");
        if (idx_c != std::string::npos) target_gamma.store(std::stoi(request.substr(idx_c + 2)));

        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        close(client_socket);
        return;
    }

    // --- CASE 2: CAMERA STREAMS ---
    bool is_left = (request.find("/video_left") != std::string::npos);
    bool is_right = (request.find("/video_right") != std::string::npos);

    if (is_left || is_right) {
        const char* header = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
        send(client_socket, header, (int)strlen(header), 0);
        std::vector<uchar> buf;
        while (true) {
            cv::Mat img;
            {
                std::lock_guard<std::mutex> lock(mtx_frames);
                if (is_left && !frame_left.empty()) img = frame_left.clone();
                else if (is_right && !frame_right.empty()) img = frame_right.clone();
            }
            if (!img.empty()) {
                cv::imencode(".jpg", img, buf);
                std::string boundary = "--frame\r\nContent-Type: image/jpeg\r\n\r\n";
                if (send(client_socket, boundary.c_str(), (int)boundary.size(), 0) < 0) break;
                if (send(client_socket, (char*)buf.data(), (int)buf.size(), 0) < 0) break;
                if (send(client_socket, "\r\n", 2, 0) < 0) break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(33));
        }
        close(client_socket);
        return;
    }
    
    // Default Page
    const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<h1>3-Axis Robot Ready</h1>";
    send(client_socket, msg, (int)strlen(msg), 0);
    close(client_socket);
}

// --- CAMERA CAPTURE ---
void capture_loop(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) {
        std::cerr << "CAMERA ERROR: Could not open camera " << cam_id << std::endl;
        return;
    }
    cv::Mat temp;
    while(true) {
        cap >> temp;
        if(!temp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if(is_left) frame_left = temp.clone();
            else frame_right = temp.clone();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int main() {
    WSADATA wsaData; WSAStartup(MAKEWORD(2, 2), &wsaData);

    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    std::thread t3(motor_thread_func);
    t1.detach(); t2.detach(); t3.detach();

    int server_fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);
    bind(server_fd, (struct sockaddr*)&address, sizeof(address));
    listen(server_fd, 10);

    std::cout << "3-Axis Server running on Port " << PORT << std::endl;

    while (true) {
        int new_sock = (int)accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) std::thread(handle_client, new_sock).detach();
    }

    WSACleanup();
    return 0;
}