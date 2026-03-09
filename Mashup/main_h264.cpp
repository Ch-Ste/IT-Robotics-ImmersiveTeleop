// --- VR TELEPRESENCE SERVER (H.264 VERSION - PROPER MP4) ---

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
#include <fstream>
#include <queue>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#define PORT 2600
#define CAM_ID_LEFT 0
#define CAM_ID_RIGHT 1
#define VIDEO_WIDTH 1280
#define VIDEO_HEIGHT 720
#define VIDEO_FPS 30
#define BITRATE 2000000

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

// Custom IO context for streaming
struct StreamContext {
    std::queue<std::vector<uint8_t>> packets;
    std::mutex packet_mutex;
    bool is_open = true;
};

class H264Encoder {
private:
    AVFormatContext* fmt_ctx = nullptr;
    AVStream* video_st = nullptr;
    AVCodecContext* codec_ctx = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* pkt = nullptr;
    SwsContext* sws_ctx = nullptr;
    int frame_count = 0;
    int width, height, fps;

public:
    H264Encoder(int w, int h, int f, int bitrate) 
        : width(w), height(h), fps(f) {
        
        // Create output context
        avformat_alloc_output_context2(&fmt_ctx, nullptr, "mp4", nullptr);
        if (!fmt_ctx) {
            std::cerr << "✗ Could not create output context" << std::endl;
            return;
        }

        // Find encoder
        const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (!codec) {
            std::cerr << "✗ H.264 codec not found" << std::endl;
            return;
        }

        // Create stream
        video_st = avformat_new_stream(fmt_ctx, codec);
        if (!video_st) {
            std::cerr << "✗ Could not create stream" << std::endl;
            return;
        }

        // Create codec context
        codec_ctx = avcodec_alloc_context3(codec);
        codec_ctx->width = width;
        codec_ctx->height = height;
        codec_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
        codec_ctx->time_base = AVRational{1, fps};
        codec_ctx->framerate = AVRational{fps, 1};
        codec_ctx->bit_rate = bitrate;
        codec_ctx->gop_size = 30;

        av_opt_set(codec_ctx->priv_data, "preset", "ultrafast", 0);
        av_opt_set(codec_ctx->priv_data, "crf", "23", 0);

        int ret = avcodec_open2(codec_ctx, codec, nullptr);
        if (ret < 0) {
            char errbuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
            std::cerr << "✗ Failed to open codec: " << errbuf << std::endl;
            return;
        }

        avcodec_parameters_from_context(video_st->codecpar, codec_ctx);
        video_st->time_base = codec_ctx->time_base;

        // Allocate frame
        frame = av_frame_alloc();
        frame->format = codec_ctx->pix_fmt;
        frame->width = codec_ctx->width;
        frame->height = codec_ctx->height;
        av_frame_get_buffer(frame, 0);

        pkt = av_packet_alloc();

        // Setup color space conversion
        sws_ctx = sws_getContext(width, height, AV_PIX_FMT_BGR24,
                                 width, height, AV_PIX_FMT_YUV420P,
                                 SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);

        std::cout << "✓ H.264 encoder ready" << std::endl;
    }

    ~H264Encoder() {
        if (sws_ctx) sws_freeContext(sws_ctx);
        if (frame) av_frame_free(&frame);
        if (pkt) av_packet_free(&pkt);
        if (codec_ctx) avcodec_free_context(&codec_ctx);
        if (fmt_ctx) avformat_free_context(fmt_ctx);
    }

    bool isValid() const {
        return fmt_ctx && codec_ctx && video_st;
    }

    // Encode frame and return raw packet data
    bool encodeFrame(const cv::Mat& bgr_frame, std::vector<uint8_t>& output) {
        if (!isValid() || bgr_frame.empty()) return false;

        cv::Mat src = bgr_frame.clone();
        if (!src.isContinuous()) src = src.clone();
        
        if (src.cols != width || src.rows != height) {
            cv::resize(src, src, cv::Size(width, height));
        }

        // Convert to YUV420P
        const uint8_t* data[1] = {src.data};
        int linesize[1] = {(int)src.step[0]};
        sws_scale(sws_ctx, data, linesize, 0, src.rows,
                 frame->data, frame->linesize);

        frame->pts = frame_count++;

        // Send frame
        int ret = avcodec_send_frame(codec_ctx, frame);
        if (ret < 0) return false;

        // Get packets
        output.clear();
        while (true) {
            ret = avcodec_receive_packet(codec_ctx, pkt);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
            if (ret < 0) return false;

            output.insert(output.end(), pkt->data, pkt->data + pkt->size);
            av_packet_unref(pkt);
        }

        return !output.empty();
    }
};

void handle_h264_client(int client_socket, const std::string& stream_type) {
    H264Encoder encoder(VIDEO_WIDTH, VIDEO_HEIGHT, VIDEO_FPS, BITRATE);

    if (!encoder.isValid()) {
        const char* error = "HTTP/1.1 500 Error\r\n\r\nEncoder failed";
        send(client_socket, error, (int)strlen(error), 0);
        close(client_socket);
        return;
    }

    // Send proper HTTP response with MP4 MIME type
    const char* header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: video/mp4\r\n"
                        "Cache-Control: no-cache\r\n"
                        "Connection: close\r\n"
                        "\r\n";
    send(client_socket, header, (int)strlen(header), 0);

    std::cout << "✓ H.264 client connected: " << stream_type << std::endl;

    auto start = std::chrono::high_resolution_clock::now();
    int frames = 0;

    while (true) {
        cv::Mat img;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (stream_type == "left" && !frame_left.empty()) {
                img = frame_left.clone();
            } else if (stream_type == "right" && !frame_right.empty()) {
                img = frame_right.clone();
            }
        }

        if (!img.empty()) {
            std::vector<uint8_t> data;
            if (encoder.encodeFrame(img, data)) {
                if (send(client_socket, (char*)data.data(), (int)data.size(), 0) < 0) {
                    std::cout << "  Client disconnected" << std::endl;
                    break;
                }
                frames++;
                
                if (frames % 30 == 0) {
                    auto elapsed = std::chrono::high_resolution_clock::now() - start;
                    double sec = std::chrono::duration<double>(elapsed).count();
                    std::cout << "  FPS: " << (int)(frames / sec) << std::endl;
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    close(client_socket);
}

void handle_client(int client_socket) {
    char buf[1024];
    ssize_t n = recv(client_socket, buf, 1023, 0);
    if (n <= 0) { close(client_socket); return; }
    buf[n] = '\0';
    std::string req(buf);

    if (req.find("/video_left") != std::string::npos) {
        handle_h264_client(client_socket, "left");
        return;
    }
    if (req.find("/video_right") != std::string::npos) {
        handle_h264_client(client_socket, "right");
        return;
    }

    const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n<h1>✓ H.264 Server</h1>";
    send(client_socket, msg, (int)strlen(msg), 0);
    close(client_socket);
}

void capture_loop(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) {
        std::cerr << "✗ Camera " << cam_id << " failed" << std::endl;
        return;
    }

    cap.set(cv::CAP_PROP_FRAME_WIDTH, VIDEO_WIDTH);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, VIDEO_HEIGHT);
    cap.set(cv::CAP_PROP_FPS, VIDEO_FPS);

    std::cout << "✓ Camera " << cam_id << " ready" << std::endl;

    cv::Mat tmp;
    while (true) {
        cap >> tmp;
        if (!tmp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) frame_left = tmp.clone();
            else frame_right = tmp.clone();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);

    std::cout << "\n╔═══════════════════════════════╗\n"
              << "║  H.264 STREAMING SERVER       ║\n"
              << "╚═══════════════════════════════╝\n" << std::endl;

    std::thread(capture_loop, CAM_ID_LEFT, true).detach();
    std::thread(capture_loop, CAM_ID_RIGHT, false).detach();

    int server = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(PORT);

    bind(server, (struct sockaddr*)&addr, sizeof(addr));
    listen(server, 10);

    std::cout << "✓ Listening on port " << PORT << std::endl;

    while (true) {
        int sock = accept(server, nullptr, nullptr);
        if (sock > 0) std::thread(handle_client, sock).detach();
    }

    return 0;
}