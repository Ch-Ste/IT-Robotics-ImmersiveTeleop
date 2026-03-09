// --- 3-AXIS ROBOT SERVER WITH HEVC (H.265) STREAMING ---
// Requires: FFmpeg with libx265 support
// Install: brew install ffmpeg (macOS) or apt-get install libx265-dev (Linux)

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
#include <chrono>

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
#define HEVC_BITRATE 2500000  // 2.5 Mbps (HEVC is more efficient than H.264)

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

// --- HEVC ENCODER CLASS ---
class HEVCEncoder {
private:
    AVCodecContext* codec_ctx;
    const AVCodec* codec;
    AVFrame* frame;
    AVPacket* pkt;
    SwsContext* sws_ctx;
    int frame_count;
    int width, height, fps;
    double frame_time_ms;

public:
    HEVCEncoder(int w, int h, int f, int bitrate) 
        : frame_count(0), width(w), height(h), fps(f), frame_time_ms(1000.0 / f) {
        
        // Find HEVC (H.265) encoder - try libx265 first
        codec = avcodec_find_encoder_by_name("libx265");
        
        if (!codec) {
            std::cerr << "libx265 not found, trying HEVC..." << std::endl;
            codec = avcodec_find_encoder(AV_CODEC_ID_HEVC);
        }
        
        if (!codec) {
            std::cerr << "HEVC codec not found! Install FFmpeg with libx265 support." << std::endl;
            std::cerr << "  macOS: brew install ffmpeg" << std::endl;
            std::cerr << "  Linux: sudo apt-get install libx265-dev" << std::endl;
            codec_ctx = nullptr;
            return;
        }

        std::cout << "✓ Found HEVC encoder: " << codec->name << std::endl;

        // Allocate codec context
        codec_ctx = avcodec_alloc_context3(codec);
        if (!codec_ctx) {
            std::cerr << "Could not allocate codec context" << std::endl;
            return;
        }

        // Configure encoder parameters
        codec_ctx->width = width;
        codec_ctx->height = height;
        codec_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
        codec_ctx->time_base = AVRational{1, fps};
        codec_ctx->framerate = AVRational{fps, 1};
        codec_ctx->bit_rate = bitrate;
        codec_ctx->gop_size = 30;  // Keyframe interval (1 sec @ 30fps)
        codec_ctx->max_b_frames = 4;  // B-frames for better compression
        
        // HEVC specific options
        av_opt_set(codec_ctx->priv_data, "preset", "medium", 0);  // ultrafast, fast, medium, slow, slower
        av_opt_set_int(codec_ctx->priv_data, "crf", 28, 0);  // Quality: 0-51 (lower = better, 28 is default)
        av_opt_set(codec_ctx->priv_data, "aq-mode", "3", 0);  // Adaptive quantization mode
        
        // Open codec
        AVDictionary* options = nullptr;
        int ret = avcodec_open2(codec_ctx, codec, &options);
        if (ret < 0) {
            char errbuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
            std::cerr << "Could not open codec: " << errbuf << std::endl;
            avcodec_free_context(&codec_ctx);
            codec_ctx = nullptr;
            return;
        }

        std::cout << "✓ Codec opened successfully" << std::endl;
        std::cout << "  Bitrate: " << (bitrate / 1000000.0) << " Mbps" << std::endl;
        std::cout << "  Resolution: " << width << "x" << height << " @ " << fps << "fps" << std::endl;

        // Allocate frame
        frame = av_frame_alloc();
        if (!frame) {
            std::cerr << "Could not allocate frame" << std::endl;
            return;
        }

        frame->format = codec_ctx->pix_fmt;
        frame->width = codec_ctx->width;
        frame->height = codec_ctx->height;

        ret = av_frame_get_buffer(frame, 0);
        if (ret < 0) {
            std::cerr << "Could not allocate frame buffer" << std::endl;
            av_frame_free(&frame);
            return;
        }

        // Allocate packet
        pkt = av_packet_alloc();
        if (!pkt) {
            std::cerr << "Could not allocate packet" << std::endl;
            return;
        }

        // Setup color conversion (BGR to YUV420P)
        sws_ctx = sws_getContext(width, height, AV_PIX_FMT_BGR24,
                                 width, height, AV_PIX_FMT_YUV420P,
                                 SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        
        if (!sws_ctx) {
            std::cerr << "Could not initialize color conversion context" << std::endl;
            return;
        }

        std::cout << "✓ HEVC encoder initialized" << std::endl;
    }

    ~HEVCEncoder() {
        if (sws_ctx) sws_freeContext(sws_ctx);
        if (frame) av_frame_free(&frame);
        if (pkt) av_packet_free(&pkt);
        if (codec_ctx) avcodec_free_context(&codec_ctx);
    }

    bool isValid() const {
        return codec_ctx != nullptr;
    }

    // Encode OpenCV Mat to HEVC packet
    bool encodeFrame(const cv::Mat& bgr_frame, std::vector<uint8_t>& encoded_data) {
        if (!codec_ctx || bgr_frame.empty()) return false;

        // Ensure frame is continuous and in BGR format
        cv::Mat continuous_bgr = bgr_frame.clone();
        if (!continuous_bgr.isContinuous()) {
            continuous_bgr = continuous_bgr.clone();
        }

        // Ensure size matches
        if (continuous_bgr.cols != width || continuous_bgr.rows != height) {
            cv::resize(continuous_bgr, continuous_bgr, cv::Size(width, height));
        }

        // Convert BGR to YUV420P
        const uint8_t* src_data[1] = {continuous_bgr.data};
        int src_linesize[1] = {(int)continuous_bgr.step[0]};
        
        int ret = sws_scale(sws_ctx, src_data, src_linesize, 0, continuous_bgr.rows,
                           frame->data, frame->linesize);
        
        if (ret != height) {
            std::cerr << "Color conversion error" << std::endl;
            return false;
        }

        frame->pts = frame_count++;

        // Send frame to encoder
        ret = avcodec_send_frame(codec_ctx, frame);
        if (ret < 0) {
            char errbuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
            std::cerr << "Error sending frame: " << errbuf << std::endl;
            return false;
        }

        // Receive encoded packets
        encoded_data.clear();
        while (true) {
            ret = avcodec_receive_packet(codec_ctx, pkt);
            
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
                break;  // No more packets available right now
            }
            
            if (ret < 0) {
                char errbuf[AV_ERROR_MAX_STRING_SIZE];
                av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
                std::cerr << "Error receiving packet: " << errbuf << std::endl;
                return false;
            }

            // Add packet data to output
            encoded_data.insert(encoded_data.end(), pkt->data, pkt->data + pkt->size);
            av_packet_unref(pkt);
        }

        return !encoded_data.empty();
    }

    // Flush remaining frames at end
    void flush(std::vector<uint8_t>& encoded_data) {
        if (!codec_ctx) return;

        avcodec_send_frame(codec_ctx, nullptr);
        
        encoded_data.clear();
        while (avcodec_receive_packet(codec_ctx, pkt) == 0) {
            encoded_data.insert(encoded_data.end(), pkt->data, pkt->data + pkt->size);
            av_packet_unref(pkt);
        }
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

// --- HEVC STREAMING CLIENT HANDLER ---
void handle_hevc_client(int client_socket, const std::string& stream_type) {
    HEVCEncoder encoder(VIDEO_WIDTH, VIDEO_HEIGHT, VIDEO_FPS, HEVC_BITRATE);

    if (!encoder.isValid()) {
        std::cerr << "HEVC encoder not initialized" << std::endl;
        close(client_socket);
        return;
    }

    // Send HEVC raw stream header
    const char* header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: video/mp4\r\n"
                        "Cache-Control: no-cache\r\n"
                        "Connection: close\r\n"
                        "Content-Length: 999999999\r\n"
                        "\r\n";
    send(client_socket, header, (int)strlen(header), 0);

    std::cout << "✓ HEVC Stream started: " << stream_type << std::endl;

    auto start_time = std::chrono::high_resolution_clock::now();
    int frame_count = 0;
    size_t total_bytes = 0;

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
                // Send HEVC NAL units
                ssize_t sent = send(client_socket, (char*)encoded.data(), (int)encoded.size(), 0);
                
                if (sent < 0) {
                    std::cout << "Client disconnected: " << stream_type << std::endl;
                    break;
                }

                frame_count++;
                total_bytes += sent;

                // Print stats every 30 frames
                if (frame_count % 30 == 0) {
                    auto elapsed = std::chrono::high_resolution_clock::now() - start_time;
                    double elapsed_sec = std::chrono::duration<double>(elapsed).count();
                    double fps = frame_count / elapsed_sec;
                    double mbps = (total_bytes * 8) / (elapsed_sec * 1000000.0);
                    
                    std::cout << "  " << stream_type << " | "
                              << "FPS: " << (int)fps << " | "
                              << "Bitrate: " << mbps << " Mbps | "
                              << "Frames: " << frame_count << std::endl;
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

    // --- HEVC VIDEO STREAMS ---
    if (request.find("/video_left") != std::string::npos) {
        handle_hevc_client(client_socket, "left");
        return;
    }
    if (request.find("/video_right") != std::string::npos) {
        handle_hevc_client(client_socket, "right");
        return;
    }

    const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<h1>3-Axis Robot Ready (HEVC H.265)</h1>";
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

    std::cout << "✓ Camera " << cam_id << " opened: "
              << (int)cap.get(cv::CAP_PROP_FRAME_WIDTH) << "x"
              << (int)cap.get(cv::CAP_PROP_FRAME_HEIGHT) << " @ "
              << (int)cap.get(cv::CAP_PROP_FPS) << "fps" << std::endl;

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

    std::cout << "\n╔════════════════════════════════════╗" << std::endl;
    std::cout << "║  3-AXIS ROBOT - HEVC/H.265 SERVER  ║" << std::endl;
    std::cout << "╚═══════════════════════��════════════╝\n" << std::endl;

    // Start capture threads
    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    std::thread t3(motor_thread_func);
    t1.detach(); t2.detach(); t3.detach();

    // Setup server socket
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
    std::cout << "✓ Server listening on port " << PORT << std::endl;
    std::cout << "  URL: http://<your-ip>:" << PORT << "/video_left" << std::endl;
    std::cout << "  URL: http://<your-ip>:" << PORT << "/video_right\n" << std::endl;

    while (true) {
        int new_sock = accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) {
            std::thread(handle_client, new_sock).detach();
        }
    }

    close(server_fd);
    return 0;
}