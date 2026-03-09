// --- VR TELEPRESENCE SERVER (H.265 HEVC VERSION - CAMERA ONLY) ---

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
#include <chrono>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

// --- CONFIGURATION ---
#define PORT 2600
#define CAM_ID_LEFT 0
#define CAM_ID_RIGHT 1
#define VIDEO_WIDTH 1280
#define VIDEO_HEIGHT 720
#define VIDEO_FPS 30
#define HEVC_BITRATE 2500000  // 2.5 Mbps (HEVC is more efficient)

// --- GLOBALS ---
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

// --- HEVC ENCODER CLASS ---
class HEVCEncoder {
private:
    AVCodecContext* codec_ctx;
    const AVCodec* codec;
    AVFrame* frame;
    AVPacket* pkt;
    SwsContext* sws_ctx;
    int frame_count;
    int width, height;

public:
    HEVCEncoder(int w, int h, int fps, int bitrate) 
        : frame_count(0), width(w), height(h) {
        
        // Find HEVC encoder - try libx265 first
        codec = avcodec_find_encoder_by_name("libx265");
        
        if (!codec) {
            std::cerr << "✗ libx265 not found! Install with: brew install x265" << std::endl;
            codec_ctx = nullptr;
            return;
        }

        std::cout << "✓ Found HEVC encoder: " << codec->name << std::endl;

        // Allocate codec context
        codec_ctx = avcodec_alloc_context3(codec);
        if (!codec_ctx) {
            std::cerr << "✗ Could not allocate codec context" << std::endl;
            return;
        }

        // Configure encoder
        codec_ctx->width = width;
        codec_ctx->height = height;
        codec_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
        codec_ctx->time_base = AVRational{1, fps};
        codec_ctx->framerate = AVRational{fps, 1};
        codec_ctx->bit_rate = bitrate;
        codec_ctx->gop_size = 30;
        codec_ctx->max_b_frames = 4;
        
        // HEVC specific options
        av_opt_set(codec_ctx->priv_data, "preset", "medium", 0);
        av_opt_set_int(codec_ctx->priv_data, "crf", 28, 0);
        av_opt_set(codec_ctx->priv_data, "aq-mode", "3", 0);

        // Open codec
        int ret = avcodec_open2(codec_ctx, codec, nullptr);
        if (ret < 0) {
            char errbuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
            std::cerr << "✗ Could not open codec: " << errbuf << std::endl;
            avcodec_free_context(&codec_ctx);
            codec_ctx = nullptr;
            return;
        }

        std::cout << "✓ HEVC encoder initialized" << std::endl;
        std::cout << "  Bitrate: " << (bitrate / 1000000.0) << " Mbps" << std::endl;
        std::cout << "  Resolution: " << width << "x" << height << " @ " << fps << "fps" << std::endl;

        // Allocate frame
        frame = av_frame_alloc();
        frame->format = codec_ctx->pix_fmt;
        frame->width = codec_ctx->width;
        frame->height = codec_ctx->height;
        av_frame_get_buffer(frame, 0);

        // Allocate packet
        pkt = av_packet_alloc();

        // Setup color conversion
        sws_ctx = sws_getContext(width, height, AV_PIX_FMT_BGR24,
                                 width, height, AV_PIX_FMT_YUV420P,
                                 SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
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

    bool encodeFrame(const cv::Mat& bgr_frame, std::vector<uint8_t>& encoded_data) {
        if (!codec_ctx || bgr_frame.empty()) return false;

        cv::Mat continuous_bgr = bgr_frame.clone();
        if (!continuous_bgr.isContinuous()) {
            continuous_bgr = continuous_bgr.clone();
        }

        if (continuous_bgr.cols != width || continuous_bgr.rows != height) {
            cv::resize(continuous_bgr, continuous_bgr, cv::Size(width, height));
        }

        const uint8_t* src_data[1] = {continuous_bgr.data};
        int src_linesize[1] = {(int)continuous_bgr.step[0]};
        
        sws_scale(sws_ctx, src_data, src_linesize, 0, continuous_bgr.rows,
                 frame->data, frame->linesize);

        frame->pts = frame_count++;

        int ret = avcodec_send_frame(codec_ctx, frame);
        if (ret < 0) return false;

        encoded_data.clear();
        while (true) {
            ret = avcodec_receive_packet(codec_ctx, pkt);
            
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
                break;
            }
            
            if (ret < 0) return false;

            encoded_data.insert(encoded_data.end(), pkt->data, pkt->data + pkt->size);
            av_packet_unref(pkt);
        }

        return !encoded_data.empty();
    }
};

// --- HTTP SERVER ---
void handle_hevc_client(int client_socket, const std::string& stream_type) {
    HEVCEncoder encoder(VIDEO_WIDTH, VIDEO_HEIGHT, VIDEO_FPS, HEVC_BITRATE);

    if (!encoder.isValid()) {
        std::cerr << "✗ HEVC encoder not initialized" << std::endl;
        close(client_socket);
        return;
    }

    const char* header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: video/hevc\r\n"
                        "Cache-Control: no-cache\r\n"
                        "Connection: close\r\n"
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
                ssize_t sent = send(client_socket, (char*)encoded.data(), (int)encoded.size(), 0);
                
                if (sent < 0) {
                    std::cout << "  Client disconnected: " << stream_type << std::endl;
                    break;
                }

                frame_count++;
                total_bytes += sent;

                if (frame_count % 30 == 0) {
                    auto elapsed = std::chrono::high_resolution_clock::now() - start_time;
                    double elapsed_sec = std::chrono::duration<double>(elapsed).count();
                    double fps = frame_count / elapsed_sec;
                    double mbps = (total_bytes * 8) / (elapsed_sec * 1000000.0);
                    
                    std::cout << "  " << stream_type << " | FPS: " << (int)fps 
                              << " | Bitrate: " << mbps << " Mbps" << std::endl;
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    close(client_socket);
}

void handle_client(int client_socket) {
    char buffer[1024];
    ssize_t bytes = recv(client_socket, buffer, 1023, 0);
    if (bytes <= 0) { close(client_socket); return; }
    buffer[bytes] = '\0';
    std::string request(buffer);

    if (request.find("/video_left") != std::string::npos) {
        handle_hevc_client(client_socket, "left");
        return;
    }
    if (request.find("/video_right") != std::string::npos) {
        handle_hevc_client(client_socket, "right");
        return;
    }

    const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
                     "<html><body>"
                     "<h1>VR Telepresence Server (H.265 HEVC)</h1>"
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
    
    cap.set(cv::CAP_PROP_FRAME_WIDTH, VIDEO_WIDTH);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, VIDEO_HEIGHT);
    cap.set(cv::CAP_PROP_FPS, VIDEO_FPS);
    
    std::cout << "✓ Camera " << cam_id << " opened: " 
              << (int)cap.get(cv::CAP_PROP_FRAME_WIDTH) << "x"
              << (int)cap.get(cv::CAP_PROP_FRAME_HEIGHT) << " @ "
              << (int)cap.get(cv::CAP_PROP_FPS) << "fps" << std::endl;
    
    cv::Mat temp;
    while (true) {
        cap >> temp;
        if (!temp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) frame_left = temp.clone();
            else frame_right = temp.clone();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);

    std::cout << "\n╔═══════════════════════════════════╗" << std::endl;
    std::cout << "║  VR TELEPRESENCE - H.265 HEVC    ║" << std::endl;
    std::cout << "╚═══════════════════════════════════╝\n" << std::endl;

    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    t1.detach();
    t2.detach();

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

    std::cout << "✓ HEVC Server running on port " << PORT << std::endl;
    std::cout << "  http://localhost:" << PORT << "/video_left" << std::endl;
    std::cout << "  http://localhost:" << PORT << "/video_right\n" << std::endl;

    while (true) {
        int new_sock = accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) {
            std::thread(handle_client, new_sock).detach();
        }
    }

    close(server_fd);
    return 0;
}