#include <iostream>
#include <string>
#include <atomic>
#include <thread>
#include <cstring>
#include <cmath>
#include <csignal>

// Networking
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

// Dynamixel SDK
#include "dynamixel_sdk/dynamixel_sdk.h"

// --- CONFIGURATION ---
constexpr int WS_PORT = 2601;

// Dynamixel hardware config — update these for your setup
// Find your port with: ls /dev/cu.usb*  (macOS) or ls /dev/ttyUSB*  (Linux)
constexpr char   DXL_PORT[]      = "/dev/cu.usbserial-FT6RW7AZ";
constexpr int    DXL_BAUDRATE    = 57600;    // Default for most Dynamixels
constexpr float  DXL_PROTOCOL    = 2.0f;     // Protocol 2.0 (XL/XM/XH series)

// Servo IDs on the Dynamixel bus
constexpr uint8_t ID_PAN  = 1;
constexpr uint8_t ID_TILT = 2;

// Control table addresses (Protocol 2.0 — XL430, XM430, XH430, etc.)
// Check your specific model's e-Manual if different
constexpr uint16_t ADDR_TORQUE_ENABLE    = 64;
constexpr uint16_t ADDR_GOAL_POSITION    = 116;
constexpr uint16_t ADDR_PRESENT_POSITION = 132;
constexpr uint16_t ADDR_PROFILE_VELOCITY = 112;
constexpr uint16_t ADDR_OPERATING_MODE   = 11;

// Position limits (in Dynamixel units: 0–4095 for 0°–360°)
// Adjust these to your mechanical range
constexpr int32_t PAN_MIN  = 1024;  // ~90°  — left limit
constexpr int32_t PAN_MAX  = 3072;  // ~270° — right limit
constexpr int32_t PAN_CENTER = 2048; // 180° — center

constexpr int32_t TILT_MIN = 1024;  // ~90°  — down limit
constexpr int32_t TILT_MAX = 3072;  // ~270° — up limit
constexpr int32_t TILT_CENTER = 2048;

// Smoothing
constexpr int PROFILE_VELOCITY = 50;   // Dynamixel profile velocity (lower = smoother)
constexpr int UPDATE_INTERVAL_MS = 20; // Servo update rate (50 Hz)

// --- Globals ---
std::atomic<bool> g_running{true};
std::atomic<int>  g_target_pan{90};    // 0–180 from webpage
std::atomic<int>  g_target_tilt{90};   // 0–180 from webpage

void signal_handler(int) {
    g_running.store(false);
}

// ============================================================
// DYNAMIXEL SERVO INTERFACE
// ============================================================

class DynamixelController {
public:
    DynamixelController()
        : port_handler_(nullptr)
        , packet_handler_(nullptr)
        , connected_(false)
    {}

    ~DynamixelController() {
        shutdown();
    }

    bool init(const char* port, int baudrate) {
        port_handler_ = dynamixel::PortHandler::getPortHandler(port);
        packet_handler_ = dynamixel::PacketHandler::getPacketHandler(DXL_PROTOCOL);

        if (!port_handler_->openPort()) {
            std::cerr << "[DXL] Failed to open port: " << port << std::endl;
            return false;
        }

        if (!port_handler_->setBaudRate(baudrate)) {
            std::cerr << "[DXL] Failed to set baud rate: " << baudrate << std::endl;
            return false;
        }

        std::cout << "[DXL] Port opened: " << port << " @ " << baudrate << " bps" << std::endl;

        // Ping both servos
        if (!ping(ID_PAN) || !ping(ID_TILT)) {
            std::cerr << "[DXL] Not all servos responded to ping" << std::endl;
            return false;
        }

        // Configure both servos
        if (!configure_servo(ID_PAN, "Pan") || !configure_servo(ID_TILT, "Tilt")) {
            return false;
        }

        connected_ = true;

        // Move to center on startup
        set_position(ID_PAN, PAN_CENTER);
        set_position(ID_TILT, TILT_CENTER);

        std::cout << "[DXL] Servos initialized and centered" << std::endl;
        return true;
    }

    void shutdown() {
        if (!connected_) return;

        // Center servos before disabling
        set_position(ID_PAN, PAN_CENTER);
        set_position(ID_TILT, TILT_CENTER);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        set_torque(ID_PAN, false);
        set_torque(ID_TILT, false);

        port_handler_->closePort();
        connected_ = false;
        std::cout << "[DXL] Servos disabled, port closed" << std::endl;
    }

    // Convert webpage angle (0–180) to Dynamixel position and write
    void update(int web_pan, int web_tilt) {
        if (!connected_) return;

        int32_t dxl_pan  = map_angle(web_pan,  PAN_MIN,  PAN_MAX);
        int32_t dxl_tilt = map_angle(web_tilt, TILT_MIN, TILT_MAX);

        set_position(ID_PAN, dxl_pan);
        set_position(ID_TILT, dxl_tilt);
    }

    bool is_connected() const { return connected_; }

    // Read current position (useful for debugging)
    int32_t read_position(uint8_t id) {
        int32_t position = 0;
        uint8_t dxl_error = 0;
        int result = packet_handler_->read4ByteTxRx(
            port_handler_, id, ADDR_PRESENT_POSITION,
            reinterpret_cast<uint32_t*>(&position), &dxl_error
        );
        if (result != COMM_SUCCESS) {
            std::cerr << "[DXL] Read failed ID " << (int)id << ": "
                      << packet_handler_->getTxRxResult(result) << std::endl;
        }
        return position;
    }

private:
    dynamixel::PortHandler*   port_handler_;
    dynamixel::PacketHandler* packet_handler_;
    bool connected_;

    bool ping(uint8_t id) {
        uint8_t dxl_error = 0;
        int result = packet_handler_->ping(port_handler_, id, &dxl_error);
        if (result != COMM_SUCCESS) {
            std::cerr << "[DXL] Ping failed ID " << (int)id << ": "
                      << packet_handler_->getTxRxResult(result) << std::endl;
            return false;
        }
        if (dxl_error != 0) {
            std::cerr << "[DXL] Ping error ID " << (int)id << ": "
                      << packet_handler_->getRxPacketError(dxl_error) << std::endl;
            return false;
        }
        std::cout << "[DXL] Servo ID " << (int)id << " found" << std::endl;
        return true;
    }

    bool configure_servo(uint8_t id, const char* name) {
        // Must disable torque to change operating mode
        set_torque(id, false);

        // Set to Position Control Mode (mode 3)
        write1Byte(id, ADDR_OPERATING_MODE, 3);

        // Set profile velocity for smooth motion
        write4Byte(id, ADDR_PROFILE_VELOCITY, PROFILE_VELOCITY);

        // Enable torque
        if (!set_torque(id, true)) {
            std::cerr << "[DXL] Failed to enable torque on " << name
                      << " (ID " << (int)id << ")" << std::endl;
            return false;
        }

        std::cout << "[DXL] " << name << " servo (ID " << (int)id
                  << ") configured — Position mode, velocity profile "
                  << PROFILE_VELOCITY << std::endl;
        return true;
    }

    bool set_torque(uint8_t id, bool enable) {
        return write1Byte(id, ADDR_TORQUE_ENABLE, enable ? 1 : 0);
    }

    void set_position(uint8_t id, int32_t position) {
        uint8_t dxl_error = 0;
        int result = packet_handler_->write4ByteTxRx(
            port_handler_, id, ADDR_GOAL_POSITION,
            static_cast<uint32_t>(position), &dxl_error
        );
        if (result != COMM_SUCCESS) {
            std::cerr << "[DXL] Write failed ID " << (int)id << ": "
                      << packet_handler_->getTxRxResult(result) << std::endl;
        }
    }

    bool write1Byte(uint8_t id, uint16_t addr, uint8_t value) {
        uint8_t dxl_error = 0;
        int result = packet_handler_->write1ByteTxRx(
            port_handler_, id, addr, value, &dxl_error
        );
        return (result == COMM_SUCCESS && dxl_error == 0);
    }

    bool write4Byte(uint8_t id, uint16_t addr, uint32_t value) {
        uint8_t dxl_error = 0;
        int result = packet_handler_->write4ByteTxRx(
            port_handler_, id, addr, value, &dxl_error
        );
        return (result == COMM_SUCCESS && dxl_error == 0);
    }

    // Map 0–180 (webpage) to Dynamixel position range
    static int32_t map_angle(int angle, int32_t dxl_min, int32_t dxl_max) {
        angle = std::max(0, std::min(180, angle));
        return dxl_min + static_cast<int32_t>(
            (static_cast<double>(angle) / 180.0) * (dxl_max - dxl_min)
        );
    }
};

// Global controller instance
DynamixelController g_dxl;

// Servo update thread
void servo_loop() {
    int last_pan = -1, last_tilt = -1;

    while (g_running.load()) {
        int pan  = g_target_pan.load();
        int tilt = g_target_tilt.load();

        // Only send commands when values change (reduces bus traffic)
        if (pan != last_pan || tilt != last_tilt) {
            g_dxl.update(pan, tilt);
            last_pan  = pan;
            last_tilt = tilt;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(UPDATE_INTERVAL_MS));
    }
}

// ============================================================
// MINIMAL WEBSOCKET SERVER (RFC 6455)
// ============================================================

namespace sha1 {
    static uint32_t left_rotate(uint32_t value, unsigned int count) {
        return (value << count) | (value >> (32 - count));
    }

    std::string hash(const std::string& input) {
        uint32_t h0 = 0x67452301, h1 = 0xEFCDAB89;
        uint32_t h2 = 0x98BADCFE, h3 = 0x10325476, h4 = 0xC3D2E1F0;

        std::string msg = input;
        uint64_t bit_len = msg.size() * 8;
        msg += static_cast<char>(0x80);
        while ((msg.size() % 64) != 56) msg += '\0';
        for (int i = 7; i >= 0; --i)
            msg += static_cast<char>((bit_len >> (i * 8)) & 0xFF);

        for (size_t offset = 0; offset < msg.size(); offset += 64) {
            uint32_t w[80];
            for (int i = 0; i < 16; ++i)
                w[i] = (uint8_t(msg[offset+i*4])<<24) | (uint8_t(msg[offset+i*4+1])<<16)
                      | (uint8_t(msg[offset+i*4+2])<<8) | uint8_t(msg[offset+i*4+3]);
            for (int i = 16; i < 80; ++i)
                w[i] = left_rotate(w[i-3]^w[i-8]^w[i-14]^w[i-16], 1);

            uint32_t a=h0, b=h1, c=h2, d=h3, e=h4;
            for (int i = 0; i < 80; ++i) {
                uint32_t f, k;
                if      (i<20) { f=(b&c)|(~b&d);           k=0x5A827999; }
                else if (i<40) { f=b^c^d;                  k=0x6ED9EBA1; }
                else if (i<60) { f=(b&c)|(b&d)|(c&d);      k=0x8F1BBCDC; }
                else           { f=b^c^d;                  k=0xCA62C1D6; }
                uint32_t temp = left_rotate(a,5)+f+e+k+w[i];
                e=d; d=c; c=left_rotate(b,30); b=a; a=temp;
            }
            h0+=a; h1+=b; h2+=c; h3+=d; h4+=e;
        }

        std::string result(20, '\0');
        for (int i=0;i<4;++i) {
            result[i]    = char((h0>>(24-i*8))&0xFF);
            result[i+4]  = char((h1>>(24-i*8))&0xFF);
            result[i+8]  = char((h2>>(24-i*8))&0xFF);
            result[i+12] = char((h3>>(24-i*8))&0xFF);
            result[i+16] = char((h4>>(24-i*8))&0xFF);
        }
        return result;
    }
}

std::string base64_encode(const std::string& input) {
    static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output;
    int val = 0, valb = -6;
    for (unsigned char c : input) {
        val = (val<<8)+c; valb += 8;
        while (valb >= 0) { output += table[(val>>valb)&0x3F]; valb -= 6; }
    }
    if (valb > -6) output += table[((val<<8)>>(valb+8))&0x3F];
    while (output.size() % 4) output += '=';
    return output;
}

std::string get_header(const std::string& req, const std::string& name) {
    std::string search = name + ": ";
    auto pos = req.find(search);
    if (pos == std::string::npos) return "";
    pos += search.size();
    return req.substr(pos, req.find("\r\n", pos) - pos);
}

bool websocket_handshake(int fd, const std::string& request) {
    std::string key = get_header(request, "Sec-WebSocket-Key");
    if (key.empty()) return false;
    std::string accept = base64_encode(
        sha1::hash(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
    std::string resp =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
    return ::write(fd, resp.c_str(), resp.size()) > 0;
}

std::string read_ws_frame(int fd) {
    uint8_t header[2];
    if (read(fd, header, 2) != 2) return "";

    bool masked = (header[1] & 0x80) != 0;
    uint64_t len = header[1] & 0x7F;

    if (len == 126) {
        uint8_t ext[2]; if (read(fd,ext,2)!=2) return "";
        len = (ext[0]<<8)|ext[1];
    } else if (len == 127) {
        uint8_t ext[8]; if (read(fd,ext,8)!=8) return "";
        len = 0; for (int i=0;i<8;++i) len = (len<<8)|ext[i];
    }

    uint8_t mask[4] = {};
    if (masked && read(fd, mask, 4) != 4) return "";

    std::string payload(len, '\0');
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, &payload[got], len - got);
        if (n <= 0) return "";
        got += n;
    }
    if (masked) for (size_t i = 0; i < len; ++i) payload[i] ^= mask[i%4];

    if ((header[0] & 0x0F) == 0x8) return "";  // Close frame
    return payload;
}

bool parse_servo_json(const std::string& json, int& pan, int& tilt) {
    auto extract = [&](const std::string& key) -> int {
        auto pos = json.find("\"" + key + "\"");
        if (pos == std::string::npos) return -1;
        pos = json.find(':', pos);
        if (pos == std::string::npos) return -1;
        pos++;
        while (pos < json.size() && json[pos] == ' ') pos++;
        return std::atoi(json.c_str() + pos);
    };
    pan  = extract("pan");
    tilt = extract("tilt");
    return (pan >= 0 && pan <= 180 && tilt >= 0 && tilt <= 180);
}

void handle_ws_client(int client_fd) {
    struct timeval tv{5, 0};
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    char buf[4096];
    int n = read(client_fd, buf, sizeof(buf) - 1);
    if (n <= 0) { close(client_fd); return; }
    buf[n] = '\0';

    std::string request(buf);
    if (request.find("Upgrade: websocket") == std::string::npos &&
        request.find("Upgrade: Websocket") == std::string::npos) {
        const char* msg = "HTTP/1.1 400 Bad Request\r\n\r\nWebSocket only.\n";
        ::write(client_fd, msg, strlen(msg));
        close(client_fd);
        return;
    }

    if (!websocket_handshake(client_fd, request)) { close(client_fd); return; }

    std::cout << "[INFO] WebSocket client connected" << std::endl;

    struct timeval notimeout{0, 0};
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &notimeout, sizeof(notimeout));

    while (g_running.load()) {
        std::string payload = read_ws_frame(client_fd);
        if (payload.empty()) break;

        int pan, tilt;
        if (parse_servo_json(payload, pan, tilt)) {
            g_target_pan.store(pan);
            g_target_tilt.store(tilt);
        }
    }

    std::cout << "[INFO] WebSocket client disconnected" << std::endl;
    close(client_fd);
}

// ============================================================
// MAIN
// ============================================================

int main() {
    std::signal(SIGINT,  signal_handler);
    std::signal(SIGTERM, signal_handler);
    std::signal(SIGPIPE, SIG_IGN);

    // 1. Initialize Dynamixel servos
    if (!g_dxl.init(DXL_PORT, DXL_BAUDRATE)) {
        std::cerr << "[WARN] Dynamixel init failed — running in dry-run mode" << std::endl;
    }

    // 2. Start servo update thread
    std::thread servo_thread(servo_loop);

    // 3. Setup WebSocket server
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
    address.sin_port        = htons(WS_PORT);

    if (bind(server_fd, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) < 0) {
        std::cerr << "[ERROR] bind() failed on port " << WS_PORT << std::endl;
        close(server_fd);
        return 1;
    }

    if (listen(server_fd, 5) < 0) {
        std::cerr << "[ERROR] listen() failed" << std::endl;
        close(server_fd);
        return 1;
    }

    std::cout << "[INFO] Servo WebSocket server on ws://0.0.0.0:" << WS_PORT << std::endl;

    // 4. Accept loop
    while (g_running.load()) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(server_fd, &fds);

        struct timeval tv{1, 0};
        int sel = select(server_fd + 1, &fds, nullptr, nullptr, &tv);
        if (sel > 0 && FD_ISSET(server_fd, &fds)) {
            int client = accept(server_fd, nullptr, nullptr);
            if (client >= 0) {
                std::thread(handle_ws_client, client).detach();
            }
        }
    }

    // 5. Cleanup
    std::cout << "\n[INFO] Shutting down..." << std::endl;
    close(server_fd);
    servo_thread.join();
    g_dxl.shutdown();

    return 0;
}