// --- 3-AXIS ROBOT SERVER WITH H.264 STREAMING ---
// Requires: FFmpeg development libraries (libavcodec, libavformat, libswscale)
// Install: sudo apt-get install libavcodec-dev libavformat-dev libavutil-dev libswscale-dev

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
#include <atomic>
#include <cstring>
#include <queue>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include "dynamixel_sdk.h"

// --- CONFIGURATION ---
#define PORT 2600
#define CAM_ID_LEFT 0
#define CAM_ID_RIGHT 1
#define VIDEO_WIDTH 1920
#define VIDEO_HEIGHT 1080
#define VIDEO_FPS 30
#define BITRATE 4000000  // 4 Mbps

// Motor IDs
#define ID_ALPHA 1
#define ID_BETA  2
#define ID_GAMMA 3

#define BAUDRATE 1000000
#define DEVICENAME "/dev/tty.usbserial-FT8A37PX"
#define PROTOCOL_VERSION 1.0

#define ADDR_MX_TORQUE_ENABLE 24
#define ADDR_MX_GOAL_POSITION 30
#define LEN_MX_GOAL_POSITION  2

// --- GLOBALS ---
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

std::atomic<int> target_alpha(512);
std::atomic<int> target_beta(512);
std::atomic<int> target_gamma(512);

// --- H.264 ENCODER CLASS ---
class H264Encoder {
private:
    AVCodecContext* codec_ctx;
    AVFrame* frame;
    AVPacket* pkt;
    SwsContext* sws_ctx;
    int frame_count;

public:
    H264Encoder(int width, int height, int fps, int bitrate) : frame_count(0) {
        // Find H.264 encoder
        const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (!codec) {
            std::cerr << "H.264 codec not found" << std::endl;
            return;
        }

        // Allocate codec context
        codec_ctx = avcodec_alloc_context3(codec);
        codec_ctx->width = width;
        codec_ctx->height = height;
        codec_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
        codec_ctx->time_base = AVRational{1, fps};
        codec_ctx->framerate = AVRational{fps, 1};
        codec_ctx->bit_rate = bitrate;
        codec_ctx->gop_size = 10;
        
        // Set preset for speed/quality tradeoff
        av_opt_set(codec_ctx->priv_data, "preset", "ultrafast", 0);
        av_opt_set(codec_ctx->priv_data, "crf", "28", 0);  // Quality: 0-51 (lower=better)

        // Open codec
        if (avcodec_open2(codec_ctx, codec, nullptr) < 0) {
            std::cerr << "Could not open codec" << std::endl;
            return;
        }

        // Allocate frame and packet
        frame = av_frame_alloc();
        frame->format = codec_ctx->pix_fmt;
        frame->width = codec_ctx->width;
        frame->height = codec_ctx->height;
        av_frame_get_buffer(frame, 0);

        pkt = av_packet_alloc();

        // Setup color conversion (BGR to YUV420P)
        sws_ctx = sws_getContext(width, height, AV_PIX_FMT_BGR24,
                                 width, height, AV_PIX_FMT_YUV420P,
                                 SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
    }

    ~H264Encoder() {
        if (sws_ctx) sws_freeContext(sws_ctx);
        av_frame_free(&frame);
        av_packet_free(&pkt);
        avcodec_free_context(&codec_ctx);
    }

    // Encode OpenCV Mat to H.264 packet
    bool encodeFrame(const cv::Mat& bgr_frame, std::vector<uint8_t>& encoded_data) {
        if (bgr_frame.empty()) return false;

        // Ensure frame is continuous and in BGR format
        cv::Mat continuous_bgr = bgr_frame.clone();
        if (!continuous_bgr.isContinuous()) {
            continuous_bgr = continuous_bgr.clone();
        }

        // Convert BGR to YUV420P
        const uint8_t* src_data[1] = {continuous_bgr.data};
        int src_linesize[1] = {(int)continuous_bgr.step[0]};
        sws_scale(sws_ctx, src_data, src_linesize, 0, continuous_bgr.rows,
                 frame->data, frame->linesize);

        frame->pts = frame_count++;

        // Send frame to encoder
        if (avcodec_send_frame(codec_ctx, frame) < 0) {
            std::cerr << "Error sending frame" << std::endl;
            return false;
        }

        // Receive encoded packet
        encoded_data.clear();
        while (avcodec_receive_packet(codec_ctx, pkt) == 0) {
            encoded_data.insert(encoded_data.end(), pkt->data, pkt->data + pkt->size);
            av_packet_unref(pkt);
        }

        return !encoded_data.empty();
    }
};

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
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

// --- H.264 STREAMING CLIENT HANDLER ---
void handle_h264_client(int client_socket, const std::string& stream_type) {
    H264Encoder encoder(VIDEO_WIDTH, VIDEO_HEIGHT, VIDEO_FPS, BITRATE);

    // Send H.264 raw stream (without container)
    const char* header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: video/h264\r\n"
                        "Cache-Control: no-cache\r\n"
                        "Connection: close\r\n"
                        "Content-Length: 999999999\r\n"  // Infinite stream
                        "\r\n";
    send(client_socket, header, (int)strlen(header), 0);

    std::cout << "H.264 Stream started: " << stream_type << std::endl;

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
            std::vector<uint8_t> encoded;
            if (encoder.encodeFrame(frame, encoded)) {
                // Send H.264 NAL units
                if (send(client_socket, (char*)encoded.data(), (int)encoded.size(), 0) < 0) {
                    break;
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(33));  // ~30 FPS
    }

    close(client_socket);
}

// --- HTTP SERVER ---
void handle_client(int client_socket) {
    char buffer[1024];
    ssize_t bytes = recv(client_socket, buffer, 1023, 0);
    if (bytes <= 0) { close(client_socket); return; }
    buffer[bytes] = '\0';
    std::string request(buffer);

    // --- MOTOR COMMAND ---
    if (request.find("GET /set_pose?") != std::string::npos) {
        size_t idx_a = request.find("a=");
        if (idx_a != std::string::npos) target_alpha.store(std::stoi(request.substr(idx_a + 2)));

        size_t idx_b = request.find("b=");
        if (idx_b != std::string::npos) target_beta.store(std::stoi(request.substr(idx_b + 2)));

        size_t idx_c = request.find("c=");
        if (idx_c != std::string::npos) target_gamma.store(std::stoi(request.substr(idx_c + 2)));

        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        close(client_socket);
        return;
    }

    // --- H.264 VIDEO STREAMS ---
    if (request.find("/video_left") != std::string::npos) {
        handle_h264_client(client_socket, "left");
        return;
    }
    if (request.find("/video_right") != std::string::npos) {
        handle_h264_client(client_socket, "right");
        return;
    }

    const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<h1>3-Axis Robot Ready (H.264)</h1>";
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

    // Set camera resolution
    cap.set(cv::CAP_PROP_FRAME_WIDTH, VIDEO_WIDTH);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, VIDEO_HEIGHT);
    cap.set(cv::CAP_PROP_FPS, VIDEO_FPS);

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
    signal(SIGPIPE, SIG_IGN);

    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    std::thread t3(motor_thread_func);
    t1.detach(); t2.detach(); t3.detach();

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);
    
    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        std::cerr << "BIND ERROR" << std::endl;
        return 1;
    }
    
    listen(server_fd, 10);
    std::cout << "3-Axis H.264 Server running on Port " << PORT << std::endl;

    while (true) {
        int new_sock = accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) std::thread(handle_client, new_sock).detach();
    }

    close(server_fd);
    return 0;
}