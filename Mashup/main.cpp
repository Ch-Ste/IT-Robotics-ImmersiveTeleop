/*// --- 3-AXIS ROBOT SERVER ---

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
#define PORT 2609
#define CAM_ID_LEFT 1
#define CAM_ID_RIGHT 0

// Motor IDs (Must match what you set in Wizard!)
#define ID_ALPHA 1  // Pan (Left/Right)
#define ID_BETA  2  // Tilt (Up/Down)
#define ID_GAMMA 3  // Roll (Head Tilt)

#define BAUDRATE 1000000
#define DEVICENAME "COM8"  // <--- CHECK COM PORT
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
}*/

// --- 3-AXIS ROBOT SERVER WITH VISION CONTROL ---

// --- 3-AXIS ROBOT SERVER ---

/* ====================CHARLEEEES===============================

#if defined(_WIN32) || defined(_WIN64)
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  #pragma comment(lib, "ws2_32.lib")
  #define CLOSE_SOCKET closesocket  // FIXED: Safer macro
#else
  // macOS / Linux POSIX socket headers
  #include <sys/socket.h>   
  #include <netinet/in.h>  
  #include <arpa/inet.h>    
  #include <unistd.h>       
  #define CLOSE_SOCKET close        // FIXED: Safer macro
#endif

#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
#include <cstring>
#include <string>
#include <cstdio>
#include <vector>
#include <deque>
#include <condition_variable>
#include <csignal>
#include <fstream>
#include <chrono>
#include "dynamixel_sdk.h"

// --- CONFIGURATION ---
#define PORT 2609
#define CAM_ID_LEFT 1
#define CAM_ID_RIGHT 0

// Motor IDs (Must match what you set in Wizard!)
#define ID_ALPHA 1  // Pan (Left/Right)
#define ID_BETA  2  // Tilt (Up/Down)
#define ID_GAMMA 3  // Roll (Head Tilt)

#define BAUDRATE 1000000
#define DEVICENAME "COM8"  // RESTORED TO COM8 FOR WINDOWS
#define PROTOCOL_VERSION 1.0

// Memory Addresses for AX-12A
#define ADDR_MX_TORQUE_ENABLE 24
#define ADDR_MX_GOAL_POSITION 30
#define LEN_MX_GOAL_POSITION  2   // 2 bytes for position


// --- SERVER & LOGGING GLOBALS ---
std::atomic<bool> server_running(true);
int global_server_fd = -1;              

struct PositionLog {
    long long timestamp_ms; // Server-side receive time
    long long latency_ms;   // Time in flight (Server time - Client time)
    int alpha;
    int beta;
    int gamma;
};

std::deque<PositionLog>  log_queue;
std::mutex               mtx_log;
std::condition_variable  cv_log;
std::atomic<bool>        log_running(true);


// --- VISION & MOTOR GLOBALS ---
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

std::atomic<int> target_alpha(512);
std::atomic<int> target_beta(512);
std::atomic<int> target_gamma(512);

std::atomic<int> v_lx(0);
std::atomic<int> v_ly(0);
std::atomic<int> v_rx(0);
std::atomic<int> v_ry(0);
std::atomic<int> v_crop(0);
std::atomic<float> v_zoom(1.0f);


// --- SIGNAL HANDLER (For Cmd+C Graceful Shutdown) ---
void handle_sigint(int sig) {
    std::cout << "\n[INFO] Caught signal " << sig << " (Cmd+C). Shutting down gracefully..." << std::endl;
    server_running.store(false);
    
    // Wake up the logging thread to flush remaining data
    log_running.store(false);
    cv_log.notify_all();
    
    // Interrupt the blocking accept() call in main()
    if (global_server_fd != -1) {
        CLOSE_SOCKET(global_server_fd); // FIXED
    }
}

// --- LOGGING THREAD ---
void logging_thread_func() {
    std::ofstream log_file("positions_log.csv", std::ios::app);
    if (!log_file.is_open()) {
        std::cerr << "LOG ERROR: Could not open positions_log.csv" << std::endl;
        return;
    }
    
    // Write CSV header if the file is new
    log_file.seekp(0, std::ios::end);
    if (log_file.tellp() == 0) {
        log_file << "timestamp_ms,latency_ms,alpha,beta,gamma\n";
    }

    while (log_running.load() || !log_queue.empty()) {
        PositionLog entry;
        bool has_data = false;

        {
            std::unique_lock<std::mutex> lock(mtx_log);
            cv_log.wait_for(lock, std::chrono::milliseconds(500), [] {
                return !log_queue.empty() || !log_running.load();
            });

            if (!log_queue.empty()) {
                entry = log_queue.front();
                log_queue.pop_front();
                has_data = true;
            }
        }

        if (has_data) {
            log_file << entry.timestamp_ms << ","
                     << entry.latency_ms << ","
                     << entry.alpha << ","
                     << entry.beta << ","
                     << entry.gamma << "\n";
            log_file.flush();
        }
    }
    log_file.close(); // THIS NOW WORKS PERFECTLY
}


// --- MOTOR THREAD ---
void motor_thread_func() {
    dynamixel::PortHandler *portHandler = dynamixel::PortHandler::getPortHandler(DEVICENAME);
    dynamixel::PacketHandler *packetHandler = dynamixel::PacketHandler::getPacketHandler(PROTOCOL_VERSION);
    
    dynamixel::GroupSyncWrite groupSyncWrite(portHandler, packetHandler, ADDR_MX_GOAL_POSITION, LEN_MX_GOAL_POSITION);

    if (!portHandler->openPort() || !portHandler->setBaudRate(BAUDRATE)) {
        std::cerr << "MOTOR ERROR: Could not open " << DEVICENAME << std::endl;
        return;
    }

    uint8_t dxl_error = 0;
    packetHandler->write1ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_BETA,  ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);

    std::cout << "3-Axis Motor Thread Started." << std::endl;

    // Graceful Shutdown loop
    while (server_running.load()) {
        int p1 = target_alpha.load();
        int p2 = target_beta.load();
        int p3 = target_gamma.load();

        uint8_t param_1[2] = { DXL_LOBYTE(p1), DXL_HIBYTE(p1) };
        uint8_t param_2[2] = { DXL_LOBYTE(p2), DXL_HIBYTE(p2) };
        uint8_t param_3[2] = { DXL_LOBYTE(p3), DXL_HIBYTE(p3) };

        groupSyncWrite.clearParam();
        groupSyncWrite.addParam(ID_ALPHA, param_1);
        groupSyncWrite.addParam(ID_BETA,  param_2);
        groupSyncWrite.addParam(ID_GAMMA, param_3);
        groupSyncWrite.txPacket();

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

// --- HTTP SERVER ---
void handle_client(int client_socket) {
    char buffer[1024];
    int bytes = recv(client_socket, buffer, 1023, 0);
    if (bytes <= 0) { CLOSE_SOCKET(client_socket); return; } // FIXED
    buffer[bytes] = '\0';
    std::string request(buffer);

    // --- CASE 1: 3-AXIS MOTOR COMMAND ---
    if (request.find("GET /set_pose?") != std::string::npos) {
        bool updated = false;
        long long client_timestamp = 0;

        try {
            size_t idx_a = request.find("a=");
            if (idx_a != std::string::npos) { target_alpha.store(std::stoi(request.substr(idx_a + 2))); updated = true; }

            size_t idx_b = request.find("b=");
            if (idx_b != std::string::npos) { target_beta.store(std::stoi(request.substr(idx_b + 2))); updated = true; }

            size_t idx_c = request.find("c=");
            if (idx_c != std::string::npos) { target_gamma.store(std::stoi(request.substr(idx_c + 2))); updated = true; }

            size_t idx_t = request.find("t=");
            if (idx_t != std::string::npos) {
                size_t end_idx = request.find_first_of(" &", idx_t);
                std::string t_str = request.substr(idx_t + 2, end_idx - (idx_t + 2));
                client_timestamp = std::stoll(t_str);
            }
        } catch (...) { }

        // LOGGING & LATENCY CALCULATION
        if (updated) {
            auto now = std::chrono::system_clock::now();
            auto duration = now.time_since_epoch();
            long long server_ms = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
            
            long long calculated_latency = (client_timestamp > 0) ? (server_ms - client_timestamp) : 0;

            PositionLog new_log = {
                server_ms, calculated_latency,
                target_alpha.load(), target_beta.load(), target_gamma.load()
            };

            {
                std::lock_guard<std::mutex> lock(mtx_log);
                log_queue.push_back(new_log);
            }
            cv_log.notify_one();
        }

        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket); // FIXED
        return;
    }

    // --- CASE 2: SET VISION DATA ---
    if (request.find("GET /set_vision?") != std::string::npos) {
        size_t q_pos = request.find('?');
        size_t space_pos = request.find(' ', q_pos);
        if (q_pos != std::string::npos && space_pos != std::string::npos) {
            std::string params = request.substr(q_pos + 1, space_pos - q_pos - 1);
            int tl_x = 0, tl_y = 0, tr_x = 0, tr_y = 0, t_crop = 0;
            float t_zoom = 1.0f;
            
            sscanf(params.c_str(), "lx=%d&ly=%d&rx=%d&ry=%d&z=%f&c=%d",
                   &tl_x, &tl_y, &tr_x, &tr_y, &t_zoom, &t_crop);
                   
            v_lx.store(tl_x); v_ly.store(tl_y); v_rx.store(tr_x); v_ry.store(tr_y);
            v_zoom.store(t_zoom); v_crop.store(t_crop);
        }
        
        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket); // FIXED
        return;
    }

    // --- CASE 3: GET VISION DATA ---
    if (request.find("GET /get_vision") != std::string::npos) {
        char json[256];
        snprintf(json, sizeof(json), "{\"lx\":%d,\"ly\":%d,\"rx\":%d,\"ry\":%d,\"zoom\":%f,\"crop\":%d}",
                 v_lx.load(), v_ly.load(), v_rx.load(), v_ry.load(), v_zoom.load(), v_crop.load());
                
        char resp[512];
        snprintf(resp, sizeof(resp), "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\nContent-Type: application/json\r\n\r\n%s", json);
        
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket); // FIXED
        return;
    }

    // --- CASE 4: CAMERA STREAMS ---
    bool is_left = (request.find("/video_left") != std::string::npos);
    bool is_right = (request.find("/video_right") != std::string::npos);

    if (is_left || is_right) {
        const char* header = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
        send(client_socket, header, (int)strlen(header), 0);
        std::vector<uchar> buf;
        
        // Graceful Shutdown Loop
        while (server_running.load()) {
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
        CLOSE_SOCKET(client_socket); // FIXED
        return;
    }
    
    // Default Page
    const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<h1>3-Axis Robot + Vision Server Ready</h1>";
    send(client_socket, msg, (int)strlen(msg), 0);
    CLOSE_SOCKET(client_socket); // FIXED
}

// --- CAMERA CAPTURE ---
void capture_loop(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) {
        std::cerr << "CAMERA ERROR: Could not open camera " << cam_id << std::endl;
        return;
    }
    cv::Mat temp;
    
    // Graceful Shutdown Loop
    while(server_running.load()) {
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
    #if defined(_WIN32) || defined(_WIN64)
        WSADATA wsaData;
        WSAStartup(MAKEWORD(2, 2), &wsaData);
    #endif

    // Register Cmd+C Signal
    signal(SIGINT, handle_sigint);

    // Start Threads
    std::thread t_log(logging_thread_func);
    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    std::thread t3(motor_thread_func);

    int server_fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    global_server_fd = server_fd; // Store globally for the signal handler

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);
    bind(server_fd, (struct sockaddr*)&address, sizeof(address));
    listen(server_fd, 10);

    std::cout << "3-Axis + Vision Server running on Port " << PORT << std::endl;
    std::cout << "Press Cmd + C to stop the server safely." << std::endl;

    // Graceful Shutdown Accept Loop
    while (server_running.load()) {
        int new_sock = (int)accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) std::thread(handle_client, new_sock).detach();
    }

    // --- GRACEFUL CLEANUP ---
    std::cout << "[INFO] Waiting for threads to finish..." << std::endl;

    // Safely join threads
    if (t1.joinable()) t1.join();
    if (t2.joinable()) t2.join();
    if (t3.joinable()) t3.join();

    // Kill logger and join it
    log_running.store(false);
    cv_log.notify_all();
    if (t_log.joinable()) t_log.join();

    std::cout << "[INFO] Server shutdown complete." << std::endl;

    #if defined(_WIN32) || defined(_WIN64)
        WSACleanup();
    #endif
    return 0;
}*/

/* BILLY BOIIIIIIIIIIIIII

// --- 3-AXIS ROBOT SERVER WITH LIVE PLOT ---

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
#include <vector>
#include <cstring>
#include "dynamixel_sdk.h"

// --- CONFIGURATION ---
#define PORT 2609
#define CAM_ID_LEFT 1
#define CAM_ID_RIGHT 0

// Motor IDs
#define ID_ALPHA 1  // Pan
#define ID_BETA  2  // Tilt
#define ID_GAMMA 3  // Roll

#define BAUDRATE 1000000
#define DEVICENAME "COM8"
#define PROTOCOL_VERSION 1.0

// AX-12A addresses
#define ADDR_MX_TORQUE_ENABLE     24
#define ADDR_MX_GOAL_POSITION     30
#define LEN_MX_GOAL_POSITION      2
#define ADDR_MX_PRESENT_POSITION  36

// --- GLOBALS ---
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

std::atomic<int> target_alpha(512);
std::atomic<int> target_beta(512);
std::atomic<int> target_gamma(512);

// sample buffer for plotting
struct Sample {
    float a_cmd, a_act;
    float b_cmd, b_act;
    float g_cmd, g_act;
};

std::mutex mtx_samples;
std::vector<Sample> samples;
const int MAX_SAMPLES = 300; // last N points

// --- MOTOR THREAD ---
void motor_thread_func() {
    dynamixel::PortHandler *portHandler = dynamixel::PortHandler::getPortHandler(DEVICENAME);
    dynamixel::PacketHandler *packetHandler = dynamixel::PacketHandler::getPacketHandler(PROTOCOL_VERSION);

    dynamixel::GroupSyncWrite groupSyncWrite(portHandler, packetHandler,
                                             ADDR_MX_GOAL_POSITION, LEN_MX_GOAL_POSITION);

    if (!portHandler->openPort() || !portHandler->setBaudRate(BAUDRATE)) {
        std::cerr << "MOTOR ERROR: Could not open " << DEVICENAME << std::endl;
        return;
    }

    uint8_t dxl_error = 0;
    packetHandler->write1ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_BETA,  ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);

    std::cout << "3-Axis Motor Thread Started." << std::endl;

    while (true) {
        int p1 = target_alpha.load();
        int p2 = target_beta.load();
        int p3 = target_gamma.load();

        uint8_t param_1[2] = { DXL_LOBYTE(p1), DXL_HIBYTE(p1) };
        uint8_t param_2[2] = { DXL_LOBYTE(p2), DXL_HIBYTE(p2) };
        uint8_t param_3[2] = { DXL_LOBYTE(p3), DXL_HIBYTE(p3) };

        groupSyncWrite.clearParam();
        groupSyncWrite.addParam(ID_ALPHA, param_1);
        groupSyncWrite.addParam(ID_BETA,  param_2);
        groupSyncWrite.addParam(ID_GAMMA, param_3);
        groupSyncWrite.txPacket();

        int present_alpha = 0, present_beta = 0, present_gamma = 0;

        packetHandler->read2ByteTxRx(portHandler, ID_ALPHA,
                                     ADDR_MX_PRESENT_POSITION, (uint16_t*)&present_alpha, &dxl_error);
        packetHandler->read2ByteTxRx(portHandler, ID_BETA,
                                     ADDR_MX_PRESENT_POSITION, (uint16_t*)&present_beta, &dxl_error);
        packetHandler->read2ByteTxRx(portHandler, ID_GAMMA,
                                     ADDR_MX_PRESENT_POSITION, (uint16_t*)&present_gamma, &dxl_error);

        float a_cmd = p1 * 300.0f / 1023.0f;
        float b_cmd = p2 * 300.0f / 1023.0f;
        float g_cmd = p3 * 300.0f / 1023.0f;

        float a_act = present_alpha * 300.0f / 1023.0f;
        float b_act = present_beta  * 300.0f / 1023.0f;
        float g_act = present_gamma * 300.0f / 1023.0f;

        std::cout << "[MOTOR] CMD("
                  << a_cmd << ", " << b_cmd << ", " << g_cmd
                  << ")  |  ACT("
                  << a_act << ", " << b_act << ", " << g_act << ")\n";

        {
            std::lock_guard<std::mutex> lock(mtx_samples);
            samples.push_back({a_cmd, a_act, b_cmd, b_act, g_cmd, g_act});
            if ((int)samples.size() > MAX_SAMPLES)
                samples.erase(samples.begin(), samples.begin() + (samples.size() - MAX_SAMPLES));
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(20)); // 50 Hz
    }
}

// --- PLOT THREAD (OpenCV window) ---
void plot_thread_func() {
    const int W = 800;
    const int H = 600;

    while (true) {
        cv::Mat img(H, W, CV_8UC3, cv::Scalar(0, 0, 0));

        std::vector<Sample> local;
        {
            std::lock_guard<std::mutex> lock(mtx_samples);
            local = samples;
        }

        if (local.size() >= 2) {
            auto draw_curve = [&](int y_offset, cv::Scalar col_cmd, cv::Scalar col_act,
                                  float Sample::*cmd, float Sample::*act) {
                int n = (int)local.size();
                for (int i = 1; i < n; ++i) {
                    float v0c = local[i-1].*cmd;
                    float v1c = local[i].*cmd;
                    float v0a = local[i-1].*act;
                    float v1a = local[i].*act;

                    auto map_y = [&](float deg) {
                        // map 0..300 deg to 0..(H/3 - 20)
                        float norm = std::max(0.f, std::min(300.f, deg)) / 300.0f;
                        return y_offset + (int)((H/3 - 20) * (1.0f - norm));
                    };

                    int x0 = (i-1) * W / MAX_SAMPLES;
                    int x1 = i * W / MAX_SAMPLES;

                    cv::line(img, cv::Point(x0, map_y(v0c)), cv::Point(x1, map_y(v1c)), col_cmd, 1);
                    cv::line(img, cv::Point(x0, map_y(v0a)), cv::Point(x1, map_y(v1a)), col_act, 1);
                }
            };

            draw_curve(10,              cv::Scalar(0,255,0),   cv::Scalar(0,0,255),   &Sample::a_cmd, &Sample::a_act);
            draw_curve(H/3 + 10,        cv::Scalar(0,255,0),   cv::Scalar(0,0,255),   &Sample::b_cmd, &Sample::b_act);
            draw_curve(2*H/3 + 10,      cv::Scalar(0,255,0),   cv::Scalar(0,0,255),   &Sample::g_cmd, &Sample::g_act);

            cv::putText(img, "ALPHA (Pan)",  cv::Point(10, 20),          cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
            cv::putText(img, "BETA (Tilt)",  cv::Point(10, H/3 + 20),    cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
            cv::putText(img, "GAMMA (Roll)", cv::Point(10, 2*H/3 + 20),  cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
            cv::putText(img, "Green = Commanded, Red = Actual", cv::Point(400, 20),
                        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
        }

        cv::imshow("Motor Tracking", img);
        if (cv::waitKey(20) == 27) { // ESC to close plot window
            // optional: break if you want to stop plotting
        }
    }
}

// --- HTTP SERVER ---
void handle_client(int client_socket) {
    char buffer[1024];
    int bytes = recv(client_socket, buffer, 1023, 0);
    if (bytes <= 0) { close(client_socket); return; }
    buffer[bytes] = '\0';
    std::string request(buffer);

    if (request.find("GET /set_pose?") != std::string::npos) {
        size_t idx_a = request.find("a=");
        if (idx_a != std::string::npos)
            target_alpha.store(std::stoi(request.substr(idx_a + 2)));

        size_t idx_b = request.find("b=");
        if (idx_b != std::string::npos)
            target_beta.store(std::stoi(request.substr(idx_b + 2)));

        size_t idx_c = request.find("c=");
        if (idx_c != std::string::npos)
            target_gamma.store(std::stoi(request.substr(idx_c + 2)));

        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        close(client_socket);
        return;
    }

    bool is_left  = (request.find("/video_left")  != std::string::npos);
    bool is_right = (request.find("/video_right") != std::string::npos);

    if (is_left || is_right) {
        const char* header =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
        send(client_socket, header, (int)strlen(header), 0);

        std::vector<uchar> buf;
        while (true) {
            cv::Mat img;
            {
                std::lock_guard<std::mutex> lock(mtx_frames);
                if (is_left && !frame_left.empty())        img = frame_left.clone();
                else if (is_right && !frame_right.empty()) img = frame_right.clone();
            }
            if (!img.empty()) {
                cv::imencode(".jpg", img, buf);
                std::string boundary =
                    "--frame\r\nContent-Type: image/jpeg\r\n\r\n";
                if (send(client_socket, boundary.c_str(), (int)boundary.size(), 0) < 0) break;
                if (send(client_socket, (char*)buf.data(), (int)buf.size(), 0) < 0) break;
                if (send(client_socket, "\r\n", 2, 0) < 0) break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(33));
        }
        close(client_socket);
        return;
    }

    const char* msg =
        "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
        "<h1>3-Axis Robot Ready</h1>";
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
    while (true) {
        cap >> temp;
        if (!temp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) frame_left = temp.clone();
            else         frame_right = temp.clone();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int main() {
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);

    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    std::thread t3(motor_thread_func);
    std::thread t4(plot_thread_func);

    t1.detach();
    t2.detach();
    t3.detach();
    t4.detach();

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
} */

<<<<<<< HEAD
// CHARLYYY II

// --- 3-AXIS ROBOT SERVER WITH VISION CONTROL, PLOTTING, AND LOGGING ---

/*
=======
/*

// CHARLYYY II
// --- 3-AXIS ROBOT SERVER WITH VISION CONTROL, PLOTTING, AND LOGGING ---

>>>>>>> origin/win_dev_mbded_sound
#if defined(_WIN32) || defined(_WIN64)
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  #pragma comment(lib, "ws2_32.lib")
  #define CLOSE_SOCKET closesocket  // FIXED: Safer macro
#else
  // macOS / Linux POSIX socket headers
  #include <sys/socket.h>   
  #include <netinet/in.h>  
  #include <arpa/inet.h>    
  #include <unistd.h>       
  #define CLOSE_SOCKET close        // FIXED: Safer macro
#endif

#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
#include <cstring>
#include <string>
#include <cstdio>
#include <vector>
#include <deque>
#include <condition_variable>
#include <csignal>   // For Cmd+C shutdown
#include <fstream>   // For CSV logging
#include <chrono>    // For Timestamps and Latency
#include "dynamixel_sdk.h"

// --- CONFIGURATION ---
#define PORT 2609
#define CAM_ID_LEFT 1
#define CAM_ID_RIGHT 0

// Motor IDs (Must match what you set in Wizard!)
#define ID_ALPHA 1  // Pan (Left/Right)
#define ID_BETA  2  // Tilt (Up/Down)
#define ID_GAMMA 3  // Roll (Head Tilt)

#define BAUDRATE 1000000
#define DEVICENAME "COM8"  // <--- CHECK COM PORT
#define PROTOCOL_VERSION 1.0

// Memory Addresses for AX-12A
#define ADDR_MX_TORQUE_ENABLE    24
#define ADDR_MX_GOAL_POSITION    30
#define ADDR_MX_PRESENT_POSITION 36 // NEW: Added for reading
#define LEN_MX_GOAL_POSITION     2  // 2 bytes for position


// --- SERVER & LOGGING GLOBALS ---
std::atomic<bool> server_running(true);
int global_server_fd = -1;

// Updated Logging structure to include ACTUAL positions
struct PositionLog {
    long long timestamp_ms; // Server-side receive time
    long long latency_ms;   // Time in flight
    int alpha_target, alpha_actual;
    int beta_target,  beta_actual;
    int gamma_target, gamma_actual;
};

std::deque<PositionLog>    log_queue;
std::mutex                 mtx_log;
std::condition_variable    cv_log;
std::atomic<bool>          log_running(true);


// --- VISION & MOTOR GLOBALS ---
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

std::atomic<int> target_alpha(512);
std::atomic<int> target_beta(512);
std::atomic<int> target_gamma(512);

// NEW: Thread-safe atomics for current actual position (for HTTP and Logger)
std::atomic<int> actual_alpha(512);
std::atomic<int> actual_beta(512);
std::atomic<int> actual_gamma(512);

std::atomic<int> v_lx(0);
std::atomic<int> v_ly(0);
std::atomic<int> v_rx(0);
std::atomic<int> v_ry(0);
std::atomic<int> v_crop(0);
std::atomic<float> v_zoom(1.0f);


// --- PLOTTING GLOBALS ---
struct Sample {
    float a_cmd, a_act;
    float b_cmd, b_act;
    float g_cmd, g_act;
};
std::mutex mtx_samples;
std::vector<Sample> samples;
const int MAX_SAMPLES = 300; // last N points


// --- SIGNAL HANDLER (For Cmd+C Graceful Shutdown) ---
void handle_sigint(int sig) {
    std::cout << "\n[INFO] Caught signal " << sig << " (Cmd+C). Shutting down gracefully..." << std::endl;
    server_running.store(false);
    
    log_running.store(false);
    cv_log.notify_all();
    
    if (global_server_fd != -1) {
#if defined(_WIN32) || defined(_WIN64)
        CLOSE_SOCKET(global_server_fd);
#else
        close(global_server_fd);
#endif
    }
}

// --- LOGGING THREAD ---
void logging_thread_func() {
    std::ofstream log_file("positions_log.csv", std::ios::app);
    if (!log_file.is_open()) {
        std::cerr << "LOG ERROR: Could not open positions_log.csv" << std::endl;
        return;
    }
    
    log_file.seekp(0, std::ios::end);
    if (log_file.tellp() == 0) {
        log_file << "timestamp_ms,latency_ms,alpha_target,alpha_actual,beta_target,beta_actual,gamma_target,gamma_actual\n";
    }

    while (log_running.load() || !log_queue.empty()) {
        PositionLog entry;
        bool has_data = false;

        {
            std::unique_lock<std::mutex> lock(mtx_log);
            cv_log.wait_for(lock, std::chrono::milliseconds(500), [] {
                return !log_queue.empty() || !log_running.load();
            });

            if (!log_queue.empty()) {
                entry = log_queue.front();
                log_queue.pop_front();
                has_data = true;
            }
        }

        if (has_data) {
            log_file << entry.timestamp_ms << ","
                     << entry.latency_ms << ","
                     << entry.alpha_target << "," << entry.alpha_actual << ","
                     << entry.beta_target << "," << entry.beta_actual << ","
                     << entry.gamma_target << "," << entry.gamma_actual << "\n";
            log_file.flush();
        }
    }
    log_file.close();
}


// --- MOTOR THREAD (with PID prep and actual position reading) ---
void motor_thread_func() {
    dynamixel::PortHandler *portHandler = dynamixel::PortHandler::getPortHandler(DEVICENAME);
    dynamixel::PacketHandler *packetHandler = dynamixel::PacketHandler::getPacketHandler(PROTOCOL_VERSION);
    
    dynamixel::GroupSyncWrite groupSyncWrite(portHandler, packetHandler, ADDR_MX_GOAL_POSITION, LEN_MX_GOAL_POSITION);

    if (!portHandler->openPort() || !portHandler->setBaudRate(BAUDRATE)) {
        std::cerr << "MOTOR ERROR: Could not open " << DEVICENAME << std::endl;
        return;
    }

    uint8_t dxl_error = 0;
    packetHandler->write1ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_BETA,  ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);

    std::cout << "3-Axis Motor Thread Started." << std::endl;

    // PID History Variables (for your future implementation)
    // int prev_error_alpha = 0, prev_error_beta = 0, prev_error_gamma = 0;
    // int int_alpha = 0, int_beta = 0, int_gamma = 0;

    while (server_running.load()) {
        // 1. Get targets from Web Server
        int p1_target = target_alpha.load();
        int p2_target = target_beta.load();
        int p3_target = target_gamma.load();

        // 2. Read Present Positions
        uint16_t present_alpha = 0, present_beta = 0, present_gamma = 0;
        packetHandler->read2ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_PRESENT_POSITION, &present_alpha, &dxl_error);
        packetHandler->read2ByteTxRx(portHandler, ID_BETA,  ADDR_MX_PRESENT_POSITION, &present_beta,  &dxl_error);
        packetHandler->read2ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_PRESENT_POSITION, &present_gamma, &dxl_error);

        // Update global actuals so logger can see them
        actual_alpha.store(present_alpha);
        actual_beta.store(present_beta);
        actual_gamma.store(present_gamma);

        // 3. PID CONTROLLER GOES HERE
        // Right now, bypass: Output Command = Target
        int alpha_cmd = p1_target;
        int beta_cmd  = p2_target;
        int gamma_cmd = p3_target;

        // 4. Send the Command to Motors
        uint8_t param_1[2] = { DXL_LOBYTE(alpha_cmd), DXL_HIBYTE(alpha_cmd) };
        uint8_t param_2[2] = { DXL_LOBYTE(beta_cmd),  DXL_HIBYTE(beta_cmd)  };
        uint8_t param_3[2] = { DXL_LOBYTE(gamma_cmd), DXL_HIBYTE(gamma_cmd) };

        groupSyncWrite.clearParam();
        groupSyncWrite.addParam(ID_ALPHA, param_1);
        groupSyncWrite.addParam(ID_BETA,  param_2);
        groupSyncWrite.addParam(ID_GAMMA, param_3);
        groupSyncWrite.txPacket();

        // 5. Update Plotting Samples
        float a_cmd_deg = p1_target * 300.0f / 1023.0f;
        float b_cmd_deg = p2_target * 300.0f / 1023.0f;
        float g_cmd_deg = p3_target * 300.0f / 1023.0f;

        float a_act_deg = present_alpha * 300.0f / 1023.0f;
        float b_act_deg = present_beta  * 300.0f / 1023.0f;
        float g_act_deg = present_gamma * 300.0f / 1023.0f;

        {
            std::lock_guard<std::mutex> lock(mtx_samples);
            samples.push_back({a_cmd_deg, a_act_deg, b_cmd_deg, b_act_deg, g_cmd_deg, g_act_deg});
            if ((int)samples.size() > MAX_SAMPLES) {
                samples.erase(samples.begin(), samples.begin() + (samples.size() - MAX_SAMPLES));
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(20)); // 50 Hz loop
    }
}


// --- PLOT THREAD (OpenCV window) ---
void plot_thread_func() {
    const int W = 800;
    const int H = 600;

    while (server_running.load()) {
        cv::Mat img(H, W, CV_8UC3, cv::Scalar(0, 0, 0));

        std::vector<Sample> local;
        {
            std::lock_guard<std::mutex> lock(mtx_samples);
            local = samples;
        }

        if (local.size() >= 2) {
            auto draw_curve = [&](int y_offset, cv::Scalar col_cmd, cv::Scalar col_act,
                                  float Sample::*cmd, float Sample::*act) {
                int n = (int)local.size();
                for (int i = 1; i < n; ++i) {
                    float v0c = local[i-1].*cmd;
                    float v1c = local[i].*cmd;
                    float v0a = local[i-1].*act;
                    float v1a = local[i].*act;

                    auto map_y = [&](float deg) {
                        float norm = std::max(0.f, std::min(300.f, deg)) / 300.0f;
                        return y_offset + (int)((H/3 - 20) * (1.0f - norm));
                    };

                    int x0 = (i-1) * W / MAX_SAMPLES;
                    int x1 = i * W / MAX_SAMPLES;

                    cv::line(img, cv::Point(x0, map_y(v0c)), cv::Point(x1, map_y(v1c)), col_cmd, 1);
                    cv::line(img, cv::Point(x0, map_y(v0a)), cv::Point(x1, map_y(v1a)), col_act, 1);
                }
            };

            draw_curve(10,         cv::Scalar(0,255,0), cv::Scalar(0,0,255), &Sample::a_cmd, &Sample::a_act);
            draw_curve(H/3 + 10,   cv::Scalar(0,255,0), cv::Scalar(0,0,255), &Sample::b_cmd, &Sample::b_act);
            draw_curve(2*H/3 + 10, cv::Scalar(0,255,0), cv::Scalar(0,0,255), &Sample::g_cmd, &Sample::g_act);

            cv::putText(img, "ALPHA (Pan)",  cv::Point(10, 20),         cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
            cv::putText(img, "BETA (Tilt)",  cv::Point(10, H/3 + 20),   cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
            cv::putText(img, "GAMMA (Roll)", cv::Point(10, 2*H/3 + 20), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
            cv::putText(img, "Green = Commanded, Red = Actual", cv::Point(400, 20),
                        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
        }

        cv::imshow("Motor Tracking", img);
        if (cv::waitKey(20) == 27) { // ESC
            break;
        }
    }
    cv::destroyWindow("Motor Tracking");
}


// --- HTTP SERVER ---
void handle_client(int client_socket) {
    char buffer[1024];
    int bytes = recv(client_socket, buffer, 1023, 0);
    
    // Line 1204 fix
    if (bytes <= 0) { CLOSE_SOCKET(client_socket); return; } 
    
    buffer[bytes] = '\0';
    std::string request(buffer);

    // --- CASE 1: 3-AXIS MOTOR COMMAND ---
    if (request.find("GET /set_pose?") != std::string::npos) {
        bool updated = false;
        long long client_timestamp = 0;

        try {
            size_t idx_a = request.find("a=");
            if (idx_a != std::string::npos) { target_alpha.store(std::stoi(request.substr(idx_a + 2))); updated = true; }

            size_t idx_b = request.find("b=");
            if (idx_b != std::string::npos) { target_beta.store(std::stoi(request.substr(idx_b + 2))); updated = true; }

            size_t idx_c = request.find("c=");
            if (idx_c != std::string::npos) { target_gamma.store(std::stoi(request.substr(idx_c + 2))); updated = true; }

            size_t idx_t = request.find("t=");
            if (idx_t != std::string::npos) {
                size_t end_idx = request.find_first_of(" &", idx_t);
                std::string t_str = request.substr(idx_t + 2, end_idx - (idx_t + 2));
                client_timestamp = std::stoll(t_str);
            }
        } catch (...) { }

        if (updated) {
            auto now = std::chrono::system_clock::now();
            auto duration = now.time_since_epoch();
            long long server_ms = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
            long long calculated_latency = (client_timestamp > 0) ? (server_ms - client_timestamp) : 0;

            PositionLog new_log = {
                server_ms, calculated_latency,
                target_alpha.load(), actual_alpha.load(),
                target_beta.load(),  actual_beta.load(),
                target_gamma.load(), actual_gamma.load()
            };

            {
                std::lock_guard<std::mutex> lock(mtx_log);
                log_queue.push_back(new_log);
            }
            cv_log.notify_one();
        }

        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket); // Line 1278 fix
        return;
    }

    // --- CASE 2: SET VISION DATA ---
    if (request.find("GET /set_vision?") != std::string::npos) {
        size_t q_pos = request.find('?');
        size_t space_pos = request.find(' ', q_pos);
        if (q_pos != std::string::npos && space_pos != std::string::npos) {
            std::string params = request.substr(q_pos + 1, space_pos - q_pos - 1);
            int tl_x = 0, tl_y = 0, tr_x = 0, tr_y = 0, t_crop = 0;
            float t_zoom = 1.0f;
            sscanf(params.c_str(), "lx=%d&ly=%d&rx=%d&ry=%d&z=%f&c=%d", &tl_x, &tl_y, &tr_x, &tr_y, &t_zoom, &t_crop);
            v_lx.store(tl_x); v_ly.store(tl_y); v_rx.store(tr_x); v_ry.store(tr_y);
            v_zoom.store(t_zoom); v_crop.store(t_crop);
        }
        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket); // Line 1292 fix
        return;
    }

    // --- CASE 3: GET VISION DATA ---
    if (request.find("GET /get_vision") != std::string::npos) {
        char json[256];
        snprintf(json, sizeof(json), "{\"lx\":%d,\"ly\":%d,\"rx\":%d,\"ry\":%d,\"zoom\":%f,\"crop\":%d}",
                 v_lx.load(), v_ly.load(), v_rx.load(), v_ry.load(), v_zoom.load(), v_crop.load());
        char resp[512];
        snprintf(resp, sizeof(resp), "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\nContent-Type: application/json\r\n\r\n%s", json);
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket); 
        return;
    }

<<<<<<< HEAD
    // --- CASE 4: CAMERA STREAMS ---
=======
        // --- CASE 4: 3D VIEWER ANGLES ---
    if (request.find("GET /get_angles") != std::string::npos) {
        // Read current actual positions (0-1023)
        int a = actual_alpha.load();
        int b = actual_beta.load();
        int c = actual_gamma.load();

        // Convert Dynamixel units (0-1023) to Degrees (-150 to +150, 512 is 0 center)
        float deg_a = (a - 512) * (300.0f / 1023.0f);
        float deg_b = (b - 512) * (300.0f / 1023.0f);
        float deg_c = (c - 512) * (300.0f / 1023.0f);

        char json[256];
        snprintf(json, sizeof(json), "{\"pan\":%f, \"tilt\":%f, \"roll\":%f}", deg_a, deg_b, deg_c);
                
        char resp[512];
        snprintf(resp, sizeof(resp), "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\nContent-Type: application/json\r\n\r\n%s", json);
        
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket);
        return;
    }

    // --- CASE 5: CAMERA STREAMS ---
>>>>>>> origin/win_dev_mbded_sound
    bool is_left = (request.find("/video_left") != std::string::npos);
    bool is_right = (request.find("/video_right") != std::string::npos);

    if (is_left || is_right) {
        const char* header = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
        send(client_socket, header, (int)strlen(header), 0);
        std::vector<uchar> buf;
        while (server_running.load()) {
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
<<<<<<< HEAD
        CLOSE_SOCKET(client_socket); // Line 1321 fix
=======
        CLOSE_SOCKET(client_socket);
>>>>>>> origin/win_dev_mbded_sound
        return;
    }
    
    // Default Page
    const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<h1>3-Axis Robot + Vision Server Ready</h1>";
    send(client_socket, msg, (int)strlen(msg), 0);
<<<<<<< HEAD
    CLOSE_SOCKET(client_socket); // Line 1328 fix
=======
    CLOSE_SOCKET(client_socket);
>>>>>>> origin/win_dev_mbded_sound
}

// --- CAMERA CAPTURE ---
void capture_loop(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) {
        std::cerr << "CAMERA ERROR: Could not open camera " << cam_id << std::endl;
        return;
    }
    cv::Mat temp;
    
    while(server_running.load()) {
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
    #if defined(_WIN32) || defined(_WIN64)
        WSADATA wsaData;
        WSAStartup(MAKEWORD(2, 2), &wsaData);
    #endif

    // Register Cmd+C Signal
    signal(SIGINT, handle_sigint);

    // Start Threads
    std::thread t_log(logging_thread_func);
    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    std::thread t3(motor_thread_func);
    std::thread t4(plot_thread_func); // NEW: Plotting thread added

    int server_fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    global_server_fd = server_fd;

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);
    bind(server_fd, (struct sockaddr*)&address, sizeof(address));
    listen(server_fd, 10);

    std::cout << "3-Axis + Vision Server running on Port " << PORT << std::endl;
    std::cout << "Press Cmd + C to stop the server safely." << std::endl;

    while (server_running.load()) {
        int new_sock = (int)accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) std::thread(handle_client, new_sock).detach();
    }

    // --- GRACEFUL CLEANUP ---
    std::cout << "[INFO] Waiting for threads to finish..." << std::endl;

    if (t1.joinable()) t1.join();
    if (t2.joinable()) t2.join();
    if (t3.joinable()) t3.join();
    if (t4.joinable()) t4.join();

    log_running.store(false);
    cv_log.notify_all();
    if (t_log.joinable()) t_log.join();

    std::cout << "[INFO] Server shutdown complete." << std::endl;

    #if defined(_WIN32) || defined(_WIN64)
        WSACleanup();
    #endif
    return 0;
<<<<<<< HEAD
}*/

// adding PID 

// --- 3-AXIS ROBOT SERVER WITH VISION CONTROL, PLOTTING, LOGGING, AND PID CONTROL ---
=======
} */



// JOE JOE JOE 
// --- 3-AXIS ROBOT SERVER WITH STEREO DEPTH MAPPING ---
>>>>>>> origin/win_dev_mbded_sound

#if defined(_WIN32) || defined(_WIN64)
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  #pragma comment(lib, "ws2_32.lib")
  #define CLOSE_SOCKET closesocket
#else
<<<<<<< HEAD
  // macOS / Linux POSIX socket headers
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <unistd.h>
=======
  #include <sys/socket.h>   
  #include <netinet/in.h>  
  #include <arpa/inet.h>    
  #include <unistd.h>       
>>>>>>> origin/win_dev_mbded_sound
  #define CLOSE_SOCKET close
#endif

#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
#include <cstring>
#include <string>
#include <cstdio>
#include <vector>
#include <deque>
#include <condition_variable>
<<<<<<< HEAD
#include <csignal>   // For Cmd+C shutdown
#include <fstream>   // For CSV logging
#include <chrono>    // For Timestamps and Latency
=======
#include <csignal>
#include <fstream>
#include <chrono>
>>>>>>> origin/win_dev_mbded_sound
#include "dynamixel_sdk.h"

// --- CONFIGURATION ---
#define PORT 2609
#define CAM_ID_LEFT 1
#define CAM_ID_RIGHT 0

// Motor IDs
<<<<<<< HEAD
#define ID_ALPHA 1  // Pan (Left/Right)
#define ID_BETA  2  // Tilt (Up/Down)
#define ID_GAMMA 3  // Roll (Head Tilt)

#define BAUDRATE 1000000
#define DEVICENAME "COM8"
#define PROTOCOL_VERSION 1.0

// Memory Addresses for AX-12A
=======
#define ID_ALPHA 1  
#define ID_BETA  2  
#define ID_GAMMA 3  

#define BAUDRATE 1000000
#define DEVICENAME "COM8"  
#define PROTOCOL_VERSION 1.0

#define ADDR_MX_TORQUE_ENABLE    24
#define ADDR_MX_GOAL_POSITION    30
#define ADDR_MX_PRESENT_POSITION 36 
#define LEN_MX_GOAL_POSITION     2  

// --- SERVER & GLOBALS ---
std::atomic<bool> server_running(true);
int global_server_fd = -1;

// --- VISION & MOTOR GLOBALS ---
cv::Mat frame_left, frame_right, frame_depth; // NEW: frame_depth added
std::mutex mtx_frames;

std::atomic<int> target_alpha(512);
std::atomic<int> target_beta(512);
std::atomic<int> target_gamma(512);

std::atomic<int> actual_alpha(512);
std::atomic<int> actual_beta(512);
std::atomic<int> actual_gamma(512);

// --- SIGNAL HANDLER ---
void handle_sigint(int sig) {
    std::cout << "\n[INFO] Caught signal " << sig << ". Shutting down..." << std::endl;
    server_running.store(false);
    if (global_server_fd != -1) CLOSE_SOCKET(global_server_fd);
}

// --- MOTOR THREAD ---
void motor_thread_func() {
    dynamixel::PortHandler *portHandler = dynamixel::PortHandler::getPortHandler(DEVICENAME);
    dynamixel::PacketHandler *packetHandler = dynamixel::PacketHandler::getPacketHandler(PROTOCOL_VERSION);
    dynamixel::GroupSyncWrite groupSyncWrite(portHandler, packetHandler, ADDR_MX_GOAL_POSITION, LEN_MX_GOAL_POSITION);

    if (!portHandler->openPort() || !portHandler->setBaudRate(BAUDRATE)) {
        std::cerr << "MOTOR ERROR: Could not open " << DEVICENAME << std::endl;
        return;
    }

    uint8_t dxl_error = 0;
    packetHandler->write1ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_BETA,  ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);

    std::cout << "3-Axis Motor Thread Started." << std::endl;

    while (server_running.load()) {
        int p1_target = target_alpha.load();
        int p2_target = target_beta.load();
        int p3_target = target_gamma.load();

        uint16_t present_alpha = 0, present_beta = 0, present_gamma = 0;
        packetHandler->read2ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_PRESENT_POSITION, &present_alpha, &dxl_error);
        packetHandler->read2ByteTxRx(portHandler, ID_BETA,  ADDR_MX_PRESENT_POSITION, &present_beta,  &dxl_error);
        packetHandler->read2ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_PRESENT_POSITION, &present_gamma, &dxl_error);

        actual_alpha.store(present_alpha);
        actual_beta.store(present_beta);
        actual_gamma.store(present_gamma);

        uint8_t param_1[2] = { DXL_LOBYTE(p1_target), DXL_HIBYTE(p1_target) };
        uint8_t param_2[2] = { DXL_LOBYTE(p2_target), DXL_HIBYTE(p2_target) };
        uint8_t param_3[2] = { DXL_LOBYTE(p3_target), DXL_HIBYTE(p3_target) };

        groupSyncWrite.clearParam();
        groupSyncWrite.addParam(ID_ALPHA, param_1);
        groupSyncWrite.addParam(ID_BETA,  param_2);
        groupSyncWrite.addParam(ID_GAMMA, param_3);
        groupSyncWrite.txPacket();

        std::this_thread::sleep_for(std::chrono::milliseconds(20)); 
    }
}

// --- DEPTH MAPPING THREAD (NEW!) ---
void depth_thread_func() {
    // Create the Stereo Matcher algorithm
    cv::Ptr<cv::StereoSGBM> sgbm = cv::StereoSGBM::create(
        0,    // minDisparity
        64,   // numDisparities (Must be div by 16)
        11,   // blockSize
        8 * 11 * 11, // P1
        32 * 11 * 11 // P2
    );

    std::cout << "Depth Mapping Thread Started." << std::endl;

    while (server_running.load()) {
        cv::Mat imgL, imgR;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (!frame_left.empty() && !frame_right.empty()) {
                // Shrink frames to save CPU, then convert to grayscale for math
                cv::resize(frame_left, imgL, cv::Size(320, 240));
                cv::resize(frame_right, imgR, cv::Size(320, 240));
                cv::cvtColor(imgL, imgL, cv::COLOR_BGR2GRAY);
                cv::cvtColor(imgR, imgR, cv::COLOR_BGR2GRAY);
            }
        }

        if (!imgL.empty() && !imgR.empty()) {
            cv::Mat disparity, depth_norm;
            
            // Calculate the 3D depth!
            sgbm->compute(imgL, imgR, disparity);

            // Normalize the raw math into a viewable 0-255 grayscale image
            cv::normalize(disparity, depth_norm, 0, 255, cv::NORM_MINMAX, CV_8U);

            {
                std::lock_guard<std::mutex> lock(mtx_frames);
                frame_depth = depth_norm.clone();
            }
        }
        // Limit to ~15-20fps to prevent CPU overload
        std::this_thread::sleep_for(std::chrono::milliseconds(50)); 
    }
}

// --- HTTP SERVER ---
void handle_client(int client_socket) {
    char buffer[1024];
    int bytes = recv(client_socket, buffer, 1023, 0);
    if (bytes <= 0) { CLOSE_SOCKET(client_socket); return; } 
    buffer[bytes] = '\0';
    std::string request(buffer);

    // --- CASE 1: MOTOR COMMANDS ---
    if (request.find("GET /set_pose?") != std::string::npos) {
        try {
            size_t idx_a = request.find("a=");
            if (idx_a != std::string::npos) target_alpha.store(std::stoi(request.substr(idx_a + 2)));
            size_t idx_b = request.find("b=");
            if (idx_b != std::string::npos) target_beta.store(std::stoi(request.substr(idx_b + 2)));
            size_t idx_c = request.find("c=");
            if (idx_c != std::string::npos) target_gamma.store(std::stoi(request.substr(idx_c + 2)));
        } catch (...) { }

        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket); 
        return;
    }

    // --- CASE 2: 3D VIEWER ANGLES ---
    if (request.find("GET /get_angles") != std::string::npos) {
        int a = actual_alpha.load(); int b = actual_beta.load(); int c = actual_gamma.load();
        float deg_a = (a - 512) * (300.0f / 1023.0f);
        float deg_b = (b - 512) * (300.0f / 1023.0f);
        float deg_c = (c - 512) * (300.0f / 1023.0f);
        char json[256]; snprintf(json, sizeof(json), "{\"pan\":%f, \"tilt\":%f, \"roll\":%f}", deg_a, deg_b, deg_c);
        char resp[512]; snprintf(resp, sizeof(resp), "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\nContent-Type: application/json\r\n\r\n%s", json);
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket);
        return;
    }

    // --- CASE 3: CAMERA & DEPTH STREAMS ---
    bool is_left = (request.find("/video_left") != std::string::npos);
    bool is_right = (request.find("/video_right") != std::string::npos);
    bool is_depth = (request.find("/video_depth") != std::string::npos); // NEW!

    if (is_left || is_right || is_depth) {
        const char* header = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
        send(client_socket, header, (int)strlen(header), 0);
        std::vector<uchar> buf;
        while (server_running.load()) {
            cv::Mat img;
            {
                std::lock_guard<std::mutex> lock(mtx_frames);
                if (is_left && !frame_left.empty()) img = frame_left.clone();
                else if (is_right && !frame_right.empty()) img = frame_right.clone();
                else if (is_depth && !frame_depth.empty()) img = frame_depth.clone();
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
        CLOSE_SOCKET(client_socket);
        return;
    }
    
    // --- CASE 4: SERVE WEBPAGES ---
    std::string filename = "webpage.html"; // Default
    if (request.find("GET /3d ") != std::string::npos) filename = "3d_viewer.html";

    std::ifstream file(filename, std::ios::binary);
    if (file.is_open()) {
        file.seekg(0, std::ios::end); size_t size = file.tellg(); file.seekg(0, std::ios::beg);
        std::vector<char> html_buffer(size);
        if (file.read(html_buffer.data(), size)) {
            std::string header = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: " + std::to_string(size) + "\r\n\r\n";
            send(client_socket, header.c_str(), (int)header.size(), 0);
            send(client_socket, html_buffer.data(), (int)size, 0);
        }
        file.close();
    } else {
        const char* msg = "HTTP/1.1 404 Not Found\r\n\r\nFile not found!";
        send(client_socket, msg, (int)strlen(msg), 0);
    }
    CLOSE_SOCKET(client_socket);
}

// --- CAMERA CAPTURE ---
void capture_loop(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) {
        std::cerr << "CAMERA ERROR: Could not open camera " << cam_id << std::endl;
        return;
    }
    cv::Mat temp;
    while(server_running.load()) {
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
    #if defined(_WIN32) || defined(_WIN64)
        WSADATA wsaData;
        WSAStartup(MAKEWORD(2, 2), &wsaData);
    #endif

    signal(SIGINT, handle_sigint);

    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    std::thread t3(motor_thread_func);
    std::thread t4(depth_thread_func); // START THE DEPTH MAPPING ENGINE!

    int server_fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    global_server_fd = server_fd;

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);
    bind(server_fd, (struct sockaddr*)&address, sizeof(address));
    listen(server_fd, 10);

    std::cout << "3-Axis + Vision + Depth Server running on Port " << PORT << std::endl;

    while (server_running.load()) {
        int new_sock = (int)accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) std::thread(handle_client, new_sock).detach();
    }

    if (t1.joinable()) t1.join();
    if (t2.joinable()) t2.join();
    if (t3.joinable()) t3.join();
    if (t4.joinable()) t4.join();

    #if defined(_WIN32) || defined(_WIN64)
        WSACleanup();
    #endif
    return 0;
}


/*
// CHARLY SUPREME 

#if defined(_WIN32) || defined(_WIN64)
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  #pragma comment(lib, "ws2_32.lib")
  #define CLOSE_SOCKET closesocket
#else
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <unistd.h>
  #include <errno.h>
  #include <fcntl.h>
  #include <signal.h>
  #define CLOSE_SOCKET close
#endif

#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
#include <cstring>
#include <string>
#include <cstdio>
#include <vector>
#include <deque>
#include <condition_variable>
#include <csignal>
#include <fstream>
#include <chrono>
#include "dynamixel_sdk.h"

// --- CONFIGURATION ---
#define PORT 2609
#define CAM_ID_LEFT 1
#define CAM_ID_RIGHT 0

// Motor IDs
#define ID_ALPHA 1
#define ID_BETA  2
#define ID_GAMMA 3

#define BAUDRATE 1000000
#define DEVICENAME "/dev/cu.usbserial-FT9MIQ13"
#define PROTOCOL_VERSION 1.0

// AX-12A addresses
>>>>>>> origin/win_dev_mbded_sound
#define ADDR_MX_TORQUE_ENABLE    24
#define ADDR_MX_GOAL_POSITION    30
#define ADDR_MX_PRESENT_POSITION 36
#define LEN_MX_GOAL_POSITION     2

<<<<<<< HEAD
// --- PID PARAMETERS ---
// Change these values to tune the controller!
const float PID_KP = 0.1f;   // Proportional Gain
const float PID_KI = 0.2f;   // Integral Gain
const float PID_KD = 0.1f;   // Derivative Gain

// Motor limits to prevent command overflow
const int MOTOR_MIN = 0;
const int MOTOR_MAX = 1023;


=======
>>>>>>> origin/win_dev_mbded_sound
// --- SERVER & LOGGING GLOBALS ---
std::atomic<bool> server_running(true);
int global_server_fd = -1;

struct PositionLog {
    long long timestamp_ms;
    long long latency_ms;
    int alpha_target, alpha_actual;
    int beta_target,  beta_actual;
    int gamma_target, gamma_actual;
};

std::deque<PositionLog>    log_queue;
std::mutex                 mtx_log;
std::condition_variable    cv_log;
std::atomic<bool>          log_running(true);

<<<<<<< HEAD

=======
>>>>>>> origin/win_dev_mbded_sound
// --- VISION & MOTOR GLOBALS ---
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

std::atomic<int> target_alpha(512);
std::atomic<int> target_beta(512);
std::atomic<int> target_gamma(512);

std::atomic<int> actual_alpha(512);
std::atomic<int> actual_beta(512);
std::atomic<int> actual_gamma(512);

std::atomic<int> v_lx(0);
std::atomic<int> v_ly(0);
std::atomic<int> v_rx(0);
std::atomic<int> v_ry(0);
std::atomic<int> v_crop(0);
std::atomic<float> v_zoom(1.0f);

<<<<<<< HEAD

=======
>>>>>>> origin/win_dev_mbded_sound
// --- PLOTTING GLOBALS ---
struct Sample {
    float a_cmd, a_act;
    float b_cmd, b_act;
    float g_cmd, g_act;
};
<<<<<<< HEAD
=======

>>>>>>> origin/win_dev_mbded_sound
std::mutex mtx_samples;
std::vector<Sample> samples;
const int MAX_SAMPLES = 300;

<<<<<<< HEAD
// --- PID CONTROLLER CLASS ---
class PIDController {
public:
    float Kp, Ki, Kd;
    float previous_error;
    float integral;

    PIDController(float p, float i, float d) : Kp(p), Ki(i), Kd(d), previous_error(0.0f), integral(0.0f) {}

    // Calculate PID output based on target and current reading
    int compute(int target, int current) {
        float error = static_cast<float>(target - current);
        
        // Proportional
        float p_out = Kp * error;

        // Integral
        integral += error;
        float i_out = Ki * integral;

        // Derivative
        float derivative = error - previous_error;
        float d_out = Kd * derivative;

        // Update state
        previous_error = error;

        // Total output = Output calculated from PID + Original Target
        // (Since AX12A takes absolute positions, the PID acts as an offset corrector)
        int output = target + static_cast<int>(p_out + i_out + d_out);

        // Constrain output to AX-12A bounds (0 to 1023)
        if (output > MOTOR_MAX) output = MOTOR_MAX;
        if (output < MOTOR_MIN) output = MOTOR_MIN;

        return output;
    }
};

// --- SIGNAL HANDLER ---
void handle_sigint(int sig) {
    std::cout << "\n[INFO] Caught signal " << sig << " (Cmd+C). Shutting down gracefully..." << std::endl;
    server_running.store(false);
    
    log_running.store(false);
    cv_log.notify_all();
    
    if (global_server_fd != -1) {
#if defined(_WIN32) || defined(_WIN64)
        CLOSE_SOCKET(global_server_fd);
#else
        close(global_server_fd);
#endif
=======
// --- SIGNAL HANDLER ---
// Keep this minimal on POSIX.
void handle_sigint(int) {
    server_running.store(false);
    log_running.store(false);

    if (global_server_fd != -1) {
        CLOSE_SOCKET(global_server_fd);
        global_server_fd = -1;
>>>>>>> origin/win_dev_mbded_sound
    }
}

// --- LOGGING THREAD ---
void logging_thread_func() {
    std::ofstream log_file("positions_log.csv", std::ios::app);
    if (!log_file.is_open()) {
        std::cerr << "LOG ERROR: Could not open positions_log.csv" << std::endl;
        return;
    }
<<<<<<< HEAD
    
=======

>>>>>>> origin/win_dev_mbded_sound
    log_file.seekp(0, std::ios::end);
    if (log_file.tellp() == 0) {
        log_file << "timestamp_ms,latency_ms,alpha_target,alpha_actual,beta_target,beta_actual,gamma_target,gamma_actual\n";
    }

    while (log_running.load() || !log_queue.empty()) {
<<<<<<< HEAD
        PositionLog entry;
=======
        PositionLog entry{};
>>>>>>> origin/win_dev_mbded_sound
        bool has_data = false;

        {
            std::unique_lock<std::mutex> lock(mtx_log);
            cv_log.wait_for(lock, std::chrono::milliseconds(500), [] {
                return !log_queue.empty() || !log_running.load();
            });

            if (!log_queue.empty()) {
                entry = log_queue.front();
                log_queue.pop_front();
                has_data = true;
            }
        }

        if (has_data) {
            log_file << entry.timestamp_ms << ","
                     << entry.latency_ms << ","
                     << entry.alpha_target << "," << entry.alpha_actual << ","
<<<<<<< HEAD
                     << entry.beta_target << "," << entry.beta_actual << ","
=======
                     << entry.beta_target  << "," << entry.beta_actual  << ","
>>>>>>> origin/win_dev_mbded_sound
                     << entry.gamma_target << "," << entry.gamma_actual << "\n";
            log_file.flush();
        }
    }
<<<<<<< HEAD
    log_file.close();
}


// --- MOTOR THREAD ---
void motor_thread_func() {
    dynamixel::PortHandler *portHandler = dynamixel::PortHandler::getPortHandler(DEVICENAME);
    dynamixel::PacketHandler *packetHandler = dynamixel::PacketHandler::getPacketHandler(PROTOCOL_VERSION);
    
    dynamixel::GroupSyncWrite groupSyncWrite(portHandler, packetHandler, ADDR_MX_GOAL_POSITION, LEN_MX_GOAL_POSITION);

    if (!portHandler->openPort() || !portHandler->setBaudRate(BAUDRATE)) {
        std::cerr << "MOTOR ERROR: Could not open " << DEVICENAME << std::endl;
=======

    log_file.close();
}

// --- MOTOR THREAD ---
void motor_thread_func() {
    dynamixel::PortHandler *portHandler =
        dynamixel::PortHandler::getPortHandler(DEVICENAME);
    dynamixel::PacketHandler *packetHandler =
        dynamixel::PacketHandler::getPacketHandler(PROTOCOL_VERSION);

    dynamixel::GroupSyncWrite groupSyncWrite(
        portHandler, packetHandler, ADDR_MX_GOAL_POSITION, LEN_MX_GOAL_POSITION);

    if (!portHandler->openPort()) {
        std::cerr << "MOTOR ERROR: Could not open port " << DEVICENAME << std::endl;
        return;
    }

    bool baud_ok = true;

#if defined(__APPLE__)
    // On macOS, avoid explicit setBaudRate(1000000) because SDK may route
    // through SetCustomBaudrate, which is not supported on Mac.
    if (BAUDRATE != 1000000) {
        baud_ok = portHandler->setBaudRate(BAUDRATE);
    } else {
        std::cout << "[INFO] macOS: using default Dynamixel SDK baudrate 1000000 without explicit setBaudRate()." << std::endl;
    }
#else
    baud_ok = portHandler->setBaudRate(BAUDRATE);
#endif

    if (!baud_ok) {
        std::cerr << "MOTOR ERROR: Could not set baudrate " << BAUDRATE
                  << " on " << DEVICENAME << std::endl;
        std::cerr << "Hint: on macOS, try 57600 if your servos are configured for it." << std::endl;
        portHandler->closePort();
>>>>>>> origin/win_dev_mbded_sound
        return;
    }

    uint8_t dxl_error = 0;
<<<<<<< HEAD
    packetHandler->write1ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_BETA,  ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);

    std::cout << "3-Axis Motor Thread Started with PID Control." << std::endl;

    // Initialize 3 independent PID controllers
    PIDController pid_alpha(PID_KP, PID_KI, PID_KD);
    PIDController pid_beta(PID_KP, PID_KI, PID_KD);
    PIDController pid_gamma(PID_KP, PID_KI, PID_KD);

    while (server_running.load()) {
        // 1. Get targets from Web Server
=======
    int dxl_comm_result = COMM_TX_FAIL;

    dxl_comm_result = packetHandler->write1ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    dxl_comm_result = packetHandler->write1ByteTxRx(portHandler, ID_BETA,  ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);
    dxl_comm_result = packetHandler->write1ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_TORQUE_ENABLE, 1, &dxl_error);

    std::cout << "3-Axis Motor Thread Started." << std::endl;

    while (server_running.load()) {
>>>>>>> origin/win_dev_mbded_sound
        int p1_target = target_alpha.load();
        int p2_target = target_beta.load();
        int p3_target = target_gamma.load();

<<<<<<< HEAD
        // 2. Read Present Positions
        uint16_t present_alpha = 0, present_beta = 0, present_gamma = 0;
=======
        uint16_t present_alpha = 0, present_beta = 0, present_gamma = 0;

>>>>>>> origin/win_dev_mbded_sound
        packetHandler->read2ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_PRESENT_POSITION, &present_alpha, &dxl_error);
        packetHandler->read2ByteTxRx(portHandler, ID_BETA,  ADDR_MX_PRESENT_POSITION, &present_beta,  &dxl_error);
        packetHandler->read2ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_PRESENT_POSITION, &present_gamma, &dxl_error);

<<<<<<< HEAD
        // Update global actuals so logger can see them
        actual_alpha.store(present_alpha);
        actual_beta.store(present_beta);
        actual_gamma.store(present_gamma);

        // 3. COMPUTE PID COMMANDS
        int alpha_cmd = pid_alpha.compute(p1_target, present_alpha);
        int beta_cmd  = pid_beta.compute(p2_target, present_beta);
        int gamma_cmd = pid_gamma.compute(p3_target, present_gamma);

        // 4. Send the Command to Motors
=======
        actual_alpha.store((int)present_alpha);
        actual_beta.store((int)present_beta);
        actual_gamma.store((int)present_gamma);

        int alpha_cmd = p1_target;
        int beta_cmd  = p2_target;
        int gamma_cmd = p3_target;

>>>>>>> origin/win_dev_mbded_sound
        uint8_t param_1[2] = { DXL_LOBYTE(alpha_cmd), DXL_HIBYTE(alpha_cmd) };
        uint8_t param_2[2] = { DXL_LOBYTE(beta_cmd),  DXL_HIBYTE(beta_cmd)  };
        uint8_t param_3[2] = { DXL_LOBYTE(gamma_cmd), DXL_HIBYTE(gamma_cmd) };

        groupSyncWrite.clearParam();
        groupSyncWrite.addParam(ID_ALPHA, param_1);
        groupSyncWrite.addParam(ID_BETA,  param_2);
        groupSyncWrite.addParam(ID_GAMMA, param_3);
        groupSyncWrite.txPacket();

<<<<<<< HEAD
        // 5. Update Plotting Samples
        float a_cmd_deg = alpha_cmd * 300.0f / 1023.0f;
        float b_cmd_deg = beta_cmd  * 300.0f / 1023.0f;
        float g_cmd_deg = gamma_cmd * 300.0f / 1023.0f;

        float a_act_deg = present_alpha * 300.0f / 1023.0f;
        float b_act_deg = present_beta  * 300.0f / 1023.0f;
        float g_act_deg = present_gamma * 300.0f / 1023.0f;
=======
        float a_cmd_deg = p1_target      * 300.0f / 1023.0f;
        float b_cmd_deg = p2_target      * 300.0f / 1023.0f;
        float g_cmd_deg = p3_target      * 300.0f / 1023.0f;

        float a_act_deg = present_alpha  * 300.0f / 1023.0f;
        float b_act_deg = present_beta   * 300.0f / 1023.0f;
        float g_act_deg = present_gamma  * 300.0f / 1023.0f;
>>>>>>> origin/win_dev_mbded_sound

        {
            std::lock_guard<std::mutex> lock(mtx_samples);
            samples.push_back({a_cmd_deg, a_act_deg, b_cmd_deg, b_act_deg, g_cmd_deg, g_act_deg});
            if ((int)samples.size() > MAX_SAMPLES) {
                samples.erase(samples.begin(), samples.begin() + (samples.size() - MAX_SAMPLES));
            }
        }

<<<<<<< HEAD
        std::this_thread::sleep_for(std::chrono::milliseconds(20)); // 50 Hz loop
    }
}


// --- PLOT THREAD (OpenCV window) ---
void plot_thread_func() {
    const int W = 800;
    const int H = 600;

=======
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    packetHandler->write1ByteTxRx(portHandler, ID_ALPHA, ADDR_MX_TORQUE_ENABLE, 0, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_BETA,  ADDR_MX_TORQUE_ENABLE, 0, &dxl_error);
    packetHandler->write1ByteTxRx(portHandler, ID_GAMMA, ADDR_MX_TORQUE_ENABLE, 0, &dxl_error);

    portHandler->closePort();
    std::cout << "Motor Thread Stopped." << std::endl;
}

// --- PLOT LOOP ---
// IMPORTANT: on macOS, call this from the main thread only.
void plot_loop_func() {
    const int W = 800;
    const int H = 600;

    cv::namedWindow("Motor Tracking", cv::WINDOW_AUTOSIZE);

>>>>>>> origin/win_dev_mbded_sound
    while (server_running.load()) {
        cv::Mat img(H, W, CV_8UC3, cv::Scalar(0, 0, 0));

        std::vector<Sample> local;
        {
            std::lock_guard<std::mutex> lock(mtx_samples);
            local = samples;
        }

        if (local.size() >= 2) {
            auto draw_curve = [&](int y_offset, cv::Scalar col_cmd, cv::Scalar col_act,
                                  float Sample::*cmd, float Sample::*act) {
                int n = (int)local.size();
                for (int i = 1; i < n; ++i) {
                    float v0c = local[i-1].*cmd;
                    float v1c = local[i].*cmd;
                    float v0a = local[i-1].*act;
                    float v1a = local[i].*act;

                    auto map_y = [&](float deg) {
                        float norm = std::max(0.f, std::min(300.f, deg)) / 300.0f;
                        return y_offset + (int)((H/3 - 20) * (1.0f - norm));
                    };

<<<<<<< HEAD
                    int x0 = (i-1) * W / MAX_SAMPLES;
=======
                    int x0 = (i - 1) * W / MAX_SAMPLES;
>>>>>>> origin/win_dev_mbded_sound
                    int x1 = i * W / MAX_SAMPLES;

                    cv::line(img, cv::Point(x0, map_y(v0c)), cv::Point(x1, map_y(v1c)), col_cmd, 1);
                    cv::line(img, cv::Point(x0, map_y(v0a)), cv::Point(x1, map_y(v1a)), col_act, 1);
                }
            };

            draw_curve(10,         cv::Scalar(0,255,0), cv::Scalar(0,0,255), &Sample::a_cmd, &Sample::a_act);
            draw_curve(H/3 + 10,   cv::Scalar(0,255,0), cv::Scalar(0,0,255), &Sample::b_cmd, &Sample::b_act);
            draw_curve(2*H/3 + 10, cv::Scalar(0,255,0), cv::Scalar(0,0,255), &Sample::g_cmd, &Sample::g_act);

            cv::putText(img, "ALPHA (Pan)",  cv::Point(10, 20),         cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
            cv::putText(img, "BETA (Tilt)",  cv::Point(10, H/3 + 20),   cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
            cv::putText(img, "GAMMA (Roll)", cv::Point(10, 2*H/3 + 20), cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
            cv::putText(img, "Green = Commanded, Red = Actual", cv::Point(400, 20),
                        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255,255,255), 1);
        }

        cv::imshow("Motor Tracking", img);
<<<<<<< HEAD
        if (cv::waitKey(20) == 27) { // ESC
            break;
        }
    }
    cv::destroyWindow("Motor Tracking");
}


// --- HTTP SERVER ---
void handle_client(int client_socket) {
    char buffer[1024];
    int bytes = recv(client_socket, buffer, 1023, 0);
    
    if (bytes <= 0) { CLOSE_SOCKET(client_socket); return; }
    
=======

        int key = cv::waitKey(20);
        if (key == 27) { // ESC
            server_running.store(false);
            log_running.store(false);
            if (global_server_fd != -1) {
                CLOSE_SOCKET(global_server_fd);
                global_server_fd = -1;
            }
            break;
        }
    }

    cv::destroyWindow("Motor Tracking");
}

// --- HTTP SERVER CLIENT HANDLER ---
void handle_client(int client_socket) {
    char buffer[1024];
    int bytes = recv(client_socket, buffer, 1023, 0);

    if (bytes <= 0) {
        CLOSE_SOCKET(client_socket);
        return;
    }

>>>>>>> origin/win_dev_mbded_sound
    buffer[bytes] = '\0';
    std::string request(buffer);

    // --- CASE 1: 3-AXIS MOTOR COMMAND ---
    if (request.find("GET /set_pose?") != std::string::npos) {
        bool updated = false;
        long long client_timestamp = 0;

        try {
            size_t idx_a = request.find("a=");
<<<<<<< HEAD
            if (idx_a != std::string::npos) { target_alpha.store(std::stoi(request.substr(idx_a + 2))); updated = true; }

            size_t idx_b = request.find("b=");
            if (idx_b != std::string::npos) { target_beta.store(std::stoi(request.substr(idx_b + 2))); updated = true; }

            size_t idx_c = request.find("c=");
            if (idx_c != std::string::npos) { target_gamma.store(std::stoi(request.substr(idx_c + 2))); updated = true; }

            size_t idx_t = request.find("t=");
            if (idx_t != std::string::npos) {
                size_t end_idx = request.find_first_of(" &", idx_t);
                std::string t_str = request.substr(idx_t + 2, end_idx - (idx_t + 2));
                client_timestamp = std::stoll(t_str);
            }
        } catch (...) { /* ignore malformed requests */ }
=======
            if (idx_a != std::string::npos) {
                size_t end = request.find_first_of("& ", idx_a);
                target_alpha.store(std::stoi(request.substr(idx_a + 2, end - (idx_a + 2))));
                updated = true;
            }

            size_t idx_b = request.find("b=");
            if (idx_b != std::string::npos) {
                size_t end = request.find_first_of("& ", idx_b);
                target_beta.store(std::stoi(request.substr(idx_b + 2, end - (idx_b + 2))));
                updated = true;
            }

            size_t idx_c = request.find("c=");
            if (idx_c != std::string::npos) {
                size_t end = request.find_first_of("& ", idx_c);
                target_gamma.store(std::stoi(request.substr(idx_c + 2, end - (idx_c + 2))));
                updated = true;
            }

            size_t idx_t = request.find("t=");
            if (idx_t != std::string::npos) {
                size_t end = request.find_first_of("& ", idx_t);
                client_timestamp = std::stoll(request.substr(idx_t + 2, end - (idx_t + 2)));
            }
        } catch (...) {
            // ignore malformed requests
        }
>>>>>>> origin/win_dev_mbded_sound

        if (updated) {
            auto now = std::chrono::system_clock::now();
            auto duration = now.time_since_epoch();
<<<<<<< HEAD
            long long server_ms = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
            long long calculated_latency = (client_timestamp > 0) ? (server_ms - client_timestamp) : 0;
=======
            long long server_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
            long long calculated_latency =
                (client_timestamp > 0) ? (server_ms - client_timestamp) : 0;
>>>>>>> origin/win_dev_mbded_sound

            PositionLog new_log = {
                server_ms, calculated_latency,
                target_alpha.load(), actual_alpha.load(),
                target_beta.load(),  actual_beta.load(),
                target_gamma.load(), actual_gamma.load()
            };

            {
                std::lock_guard<std::mutex> lock(mtx_log);
                log_queue.push_back(new_log);
            }
            cv_log.notify_one();
        }

        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket);
        return;
    }

    // --- CASE 2: SET VISION DATA ---
    if (request.find("GET /set_vision?") != std::string::npos) {
        size_t q_pos = request.find('?');
        size_t space_pos = request.find(' ', q_pos);
        if (q_pos != std::string::npos && space_pos != std::string::npos) {
            std::string params = request.substr(q_pos + 1, space_pos - q_pos - 1);
            int tl_x = 0, tl_y = 0, tr_x = 0, tr_y = 0, t_crop = 0;
            float t_zoom = 1.0f;
<<<<<<< HEAD
            sscanf(params.c_str(), "lx=%d&ly=%d&rx=%d&ry=%d&z=%f&c=%d", &tl_x, &tl_y, &tr_x, &tr_y, &t_zoom, &t_crop);
            v_lx.store(tl_x); v_ly.store(tl_y); v_rx.store(tr_x); v_ry.store(tr_y);
            v_zoom.store(t_zoom); v_crop.store(t_crop);
        }
=======
            sscanf(params.c_str(), "lx=%d&ly=%d&rx=%d&ry=%d&z=%f&c=%d",
                   &tl_x, &tl_y, &tr_x, &tr_y, &t_zoom, &t_crop);
            v_lx.store(tl_x);
            v_ly.store(tl_y);
            v_rx.store(tr_x);
            v_ry.store(tr_y);
            v_zoom.store(t_zoom);
            v_crop.store(t_crop);
        }

>>>>>>> origin/win_dev_mbded_sound
        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket);
        return;
    }

    // --- CASE 3: GET VISION DATA ---
    if (request.find("GET /get_vision") != std::string::npos) {
        char json[256];
<<<<<<< HEAD
        snprintf(json, sizeof(json), "{\"lx\":%d,\"ly\":%d,\"rx\":%d,\"ry\":%d,\"zoom\":%f,\"crop\":%d}",
                 v_lx.load(), v_ly.load(), v_rx.load(), v_ry.load(), v_zoom.load(), v_crop.load());
        char resp[512];
        snprintf(resp, sizeof(resp), "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\nContent-Type: application/json\r\n\r\n%s", json);
=======
        snprintf(json, sizeof(json),
                 "{\"lx\":%d,\"ly\":%d,\"rx\":%d,\"ry\":%d,\"zoom\":%f,\"crop\":%d}",
                 v_lx.load(), v_ly.load(), v_rx.load(), v_ry.load(), v_zoom.load(), v_crop.load());

        char resp[512];
        snprintf(resp, sizeof(resp),
                 "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\nContent-Type: application/json\r\n\r\n%s",
                 json);

>>>>>>> origin/win_dev_mbded_sound
        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket);
        return;
    }

<<<<<<< HEAD
    // --- CASE 4: CAMERA STREAMS ---
    bool is_left = (request.find("/video_left") != std::string::npos);
    bool is_right = (request.find("/video_right") != std::string::npos);

    if (is_left || is_right) {
        const char* header = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
        send(client_socket, header, (int)strlen(header), 0);
=======
    // --- CASE 4: 3D VIEWER ANGLES ---
    if (request.find("GET /get_angles") != std::string::npos) {
        int a = actual_alpha.load();
        int b = actual_beta.load();
        int c = actual_gamma.load();

        float deg_a = (a - 512) * (300.0f / 1023.0f);
        float deg_b = (b - 512) * (300.0f / 1023.0f);
        float deg_c = (c - 512) * (300.0f / 1023.0f);

        char json[256];
        snprintf(json, sizeof(json), "{\"pan\":%f,\"tilt\":%f,\"roll\":%f}", deg_a, deg_b, deg_c);

        char resp[512];
        snprintf(resp, sizeof(resp),
                 "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\nContent-Type: application/json\r\n\r\n%s",
                 json);

        send(client_socket, resp, (int)strlen(resp), 0);
        CLOSE_SOCKET(client_socket);
        return;
    }

    // --- CASE 5: CAMERA STREAMS ---
    bool is_left  = (request.find("/video_left")  != std::string::npos);
    bool is_right = (request.find("/video_right") != std::string::npos);

    if (is_left || is_right) {
        const char* header =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";
        send(client_socket, header, (int)strlen(header), 0);

>>>>>>> origin/win_dev_mbded_sound
        std::vector<uchar> buf;
        while (server_running.load()) {
            cv::Mat img;
            {
                std::lock_guard<std::mutex> lock(mtx_frames);
<<<<<<< HEAD
                if (is_left && !frame_left.empty()) img = frame_left.clone();
                else if (is_right && !frame_right.empty()) img = frame_right.clone();
            }
=======
                if (is_left && !frame_left.empty()) {
                    img = frame_left.clone();
                } else if (is_right && !frame_right.empty()) {
                    img = frame_right.clone();
                }
            }

>>>>>>> origin/win_dev_mbded_sound
            if (!img.empty()) {
                cv::imencode(".jpg", img, buf);
                std::string boundary = "--frame\r\nContent-Type: image/jpeg\r\n\r\n";
                if (send(client_socket, boundary.c_str(), (int)boundary.size(), 0) < 0) break;
                if (send(client_socket, (char*)buf.data(), (int)buf.size(), 0) < 0) break;
                if (send(client_socket, "\r\n", 2, 0) < 0) break;
            }
<<<<<<< HEAD
            std::this_thread::sleep_for(std::chrono::milliseconds(33));
        }
        CLOSE_SOCKET(client_socket);
        return;
    }
    
    // Default Page
    const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<h1>3-Axis Robot + Vision Server Ready</h1>";
=======

            std::this_thread::sleep_for(std::chrono::milliseconds(33));
        }

        CLOSE_SOCKET(client_socket);
        return;
    }

    const char* msg =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html\r\n\r\n"
        "<h1>3-Axis Robot + Vision Server Ready</h1>";
>>>>>>> origin/win_dev_mbded_sound
    send(client_socket, msg, (int)strlen(msg), 0);
    CLOSE_SOCKET(client_socket);
}

<<<<<<< HEAD
=======
// --- HTTP SERVER LOOP ---
void server_thread_func() {
#if !defined(_WIN32) && !defined(_WIN64)
    signal(SIGPIPE, SIG_IGN);
#endif

    int server_fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        std::cerr << "SERVER ERROR: socket() failed." << std::endl;
        server_running.store(false);
        return;
    }

    global_server_fd = server_fd;

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, (char*)&opt, sizeof(opt));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);

    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        std::cerr << "SERVER ERROR: bind() failed on port " << PORT << std::endl;
        CLOSE_SOCKET(server_fd);
        global_server_fd = -1;
        server_running.store(false);
        return;
    }

    if (listen(server_fd, 10) < 0) {
        std::cerr << "SERVER ERROR: listen() failed." << std::endl;
        CLOSE_SOCKET(server_fd);
        global_server_fd = -1;
        server_running.store(false);
        return;
    }

    std::cout << "3-Axis + Vision Server running on Port " << PORT << std::endl;
    std::cout << "Press Ctrl + C to stop the server safely." << std::endl;

    while (server_running.load()) {
        int new_sock = (int)accept(server_fd, nullptr, nullptr);

        if (!server_running.load()) break;

        if (new_sock < 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        std::thread(handle_client, new_sock).detach();
    }

    if (global_server_fd != -1) {
        CLOSE_SOCKET(global_server_fd);
        global_server_fd = -1;
    }
}

>>>>>>> origin/win_dev_mbded_sound
// --- CAMERA CAPTURE ---
void capture_loop(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) {
        std::cerr << "CAMERA ERROR: Could not open camera " << cam_id << std::endl;
        return;
    }
<<<<<<< HEAD
    cv::Mat temp;
    
    while(server_running.load()) {
        cap >> temp;
        if(!temp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if(is_left) frame_left = temp.clone();
=======

    cv::Mat temp;
    while (server_running.load()) {
        cap >> temp;
        if (!temp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) frame_left = temp.clone();
>>>>>>> origin/win_dev_mbded_sound
            else frame_right = temp.clone();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
<<<<<<< HEAD
}

int main() {
    #if defined(_WIN32) || defined(_WIN64)
        WSADATA wsaData;
        WSAStartup(MAKEWORD(2, 2), &wsaData);
    #endif

    // Register Cmd+C Signal
    signal(SIGINT, handle_sigint);

    // Start Threads
    std::thread t_log(logging_thread_func);
    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    std::thread t3(motor_thread_func);
    std::thread t4(plot_thread_func);

    int server_fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    global_server_fd = server_fd;

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);
    bind(server_fd, (struct sockaddr*)&address, sizeof(address));
    listen(server_fd, 10);

    std::cout << "3-Axis + Vision Server running on Port " << PORT << std::endl;
    std::cout << "Press Cmd + C to stop the server safely." << std::endl;

    while (server_running.load()) {
        int new_sock = (int)accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) std::thread(handle_client, new_sock).detach();
    }

    // --- GRACEFUL CLEANUP ---
    std::cout << "[INFO] Waiting for threads to finish..." << std::endl;

    if (t1.joinable()) t1.join();
    if (t2.joinable()) t2.join();
    if (t3.joinable()) t3.join();
    if (t4.joinable()) t4.join();

    log_running.store(false);
    cv_log.notify_all();
    if (t_log.joinable()) t_log.join();

    std::cout << "[INFO] Server shutdown complete." << std::endl;

    #if defined(_WIN32) || defined(_WIN64)
        WSACleanup();
    #endif
    return 0;
}
=======

    cap.release();
}

int main() {
#if defined(_WIN32) || defined(_WIN64)
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    signal(SIGINT, handle_sigint);

    std::thread t_log(logging_thread_func);
    std::thread t_cam_left(capture_loop, CAM_ID_LEFT, true);
    std::thread t_cam_right(capture_loop, CAM_ID_RIGHT, false);
    std::thread t_motor(motor_thread_func);
    std::thread t_server(server_thread_func);

#if defined(__APPLE__)
    // IMPORTANT: HighGUI must run on the main thread on macOS.
    plot_loop_func();
#else
    std::thread t_plot(plot_loop_func);
    if (t_plot.joinable()) t_plot.join();
#endif

    server_running.store(false);
    log_running.store(false);

    if (global_server_fd != -1) {
        CLOSE_SOCKET(global_server_fd);
        global_server_fd = -1;
    }

    cv_log.notify_all();

    std::cout << "[INFO] Waiting for threads to finish..." << std::endl;

    if (t_cam_left.joinable())  t_cam_left.join();
    if (t_cam_right.joinable()) t_cam_right.join();
    if (t_motor.joinable())     t_motor.join();
    if (t_server.joinable())    t_server.join();

    cv_log.notify_all();
    if (t_log.joinable())       t_log.join();

    std::cout << "[INFO] Server shutdown complete." << std::endl;

#if defined(_WIN32) || defined(_WIN64)
    WSACleanup();
#endif

    return 0;
}

*/
>>>>>>> origin/win_dev_mbded_sound
