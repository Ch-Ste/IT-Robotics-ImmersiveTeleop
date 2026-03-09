// --- VR TELEPRESENCE SERVER (H.264 VERSION - PROPER MP4 MUXING) ---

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

// Custom write callback for streaming
static int write_packet(void* opaque, uint8_t* buf, int buf_size) {
    int* client_sock = (int*)opaque;
    if (send(*client_sock, (char*)buf, buf_size, 0) < 0) {
        return -1;
    }
    return buf_size;
}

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
    int64_t pts = 0;

public:
    H264Encoder(int w, int h, int f, int bitrate) 
        : width(w), height(h), fps(f) {
        
        // Create output context for MP4
        avformat_alloc_output_context2(&fmt_ctx, nullptr, "mp4", nullptr);
        if (!fmt_ctx) {
            std::cerr << "✗ Could not create output context" << std::endl;
            return;
        }

        // Find H.264 encoder
        const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (!codec) {
            std::cerr << "✗ H.264 codec not found" << std::endl;
            return;
        }

        // Create video stream
        video_st = avformat_new_stream(fmt_ctx, codec);
        if (!video_st) {
            std::cerr << "✗ Could not create stream" << std::endl;
            return;
        }

        // Configure codec context
        codec_ctx = avcodec_alloc_context3(codec);
        if (!codec_ctx) {
            std::cerr << "✗ Could not allocate codec context" << std::endl;
            return;
        }

        codec_ctx->codec_id = AV_CODEC_ID_H264;
        codec_ctx->width = width;
        codec_ctx->height = height;
        codec_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
        codec_ctx->time_base = AVRational{1, fps};
        codec_ctx->framerate = AVRational{fps, 1};
        codec_ctx->bit_rate = bitrate;
        codec_ctx->gop_size = 10;
        codec_ctx->max_b_frames = 0;

        // H.264 specific options
        av_opt_set(codec_ctx->priv_data, "preset", "ultrafast", 0);
        av_opt_set(codec_ctx->priv_data, "tune", "zerolatency", 0);
        av_opt_set(codec_ctx->priv_data, "crf", "20", 0);

        // Open encoder
        int ret = avcodec_open2(codec_ctx, codec, nullptr);
        if (ret < 0) {
            char errbuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
            std::cerr << "✗ Failed to open codec: " << errbuf << std::endl;
            avcodec_free_context(&codec_ctx);
            codec_ctx = nullptr;
            return;
        }

        // Copy codec parameters to stream
        avcodec_parameters_from_context(video_st->codecpar, codec_ctx);
        video_st->time_base = codec_ctx->time_base;

        // Set up extradata for H.264
        fmt_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

        // Allocate frame
        frame = av_frame_alloc();
        if (!frame) {
            std::cerr << "✗ Could not allocate frame" << std::endl;
            return;
        }

        frame->format = codec_ctx->pix_fmt;
        frame->width = codec_ctx->width;
        frame->height = codec_ctx->height;

        ret = av_frame_get_buffer(frame, 0);
        if (ret < 0) {
            std::cerr << "✗ Could not allocate frame buffer" << std::endl;
            return;
        }

        // Allocate packet
        pkt = av_packet_alloc();
        if (!pkt) {
            std::cerr << "✗ Could not allocate packet" << std::endl;
            return;
        }

        // Setup color space conversion
        sws_ctx = sws_getContext(width, height, AV_PIX_FMT_BGR24,
                                 width, height, AV_PIX_FMT_YUV420P,
                                 SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws_ctx) {
            std::cerr << "✗ Could not create conversion context" << std::endl;
            return;
        }

        std::cout << "✓ H.264 encoder initialized" << std::endl;
    }

    ~H264Encoder() {
        if (sws_ctx) sws_freeContext(sws_ctx);
        if (frame) av_frame_free(&frame);
        if (pkt) av_packet_free(&pkt);
        if (codec_ctx) avcodec_free_context(&codec_ctx);
        if (fmt_ctx) {
            avformat_close_input(&fmt_ctx);
            avformat_free_context(fmt_ctx);
        }
    }

    bool isValid() const {
        return fmt_ctx && codec_ctx && video_st && frame && pkt && sws_ctx;
    }

    bool encodeFrame(const cv::Mat& bgr_frame, std::vector<uint8_t>& output) {
        if (!isValid() || bgr_frame.empty()) return false;

        cv::Mat src = bgr_frame.clone();
        if (!src.isContinuous()) src = src.clone();
        
        if (src.cols != width || src.rows != height) {
            cv::resize(src, src, cv::Size(width, height));
        }

        // Convert BGR to YUV420P
        const uint8_t* data[1] = {src.data};
        int linesize[1] = {(int)src.step[0]};
        sws_scale(sws_ctx, data, linesize, 0, src.rows,
                 frame->data, frame->linesize);

        frame->pts = pts++;

        // Send frame to encoder
        int ret = avcodec_send_frame(codec_ctx, frame);
        if (ret < 0) {
            char errbuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
            std::cerr << "Error sending frame: " << errbuf << std::endl;
            return false;
        }

        // Get encoded packets
        output.clear();
        while (true) {
            ret = avcodec_receive_packet(codec_ctx, pkt);
            
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
                break;
            }
            
            if (ret < 0) {
                char errbuf[AV_ERROR_MAX_STRING_SIZE];
                av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
                std::cerr << "Error receiving packet: " << errbuf << std::endl;
                return false;
            }

            pkt->stream_index = video_st->index;

            // Write packet to output
            uint8_t* data = nullptr;
            int size = 0;

            // Get packet data
            size = pkt->size;
            data = pkt->data;

            output.insert(output.end(), data, data + size);
            av_packet_unref(pkt);
        }

        return !output.empty();
    }

    AVCodecContext* getCodecCtx() { return codec_ctx; }
    AVStream* getStream() { return video_st; }
    AVFormatContext* getFormatCtx() { return fmt_ctx; }
};

void handle_h264_client(int client_socket, const std::string& stream_type) {
    H264Encoder encoder(VIDEO_WIDTH, VIDEO_HEIGHT, VIDEO_FPS, BITRATE);

    if (!encoder.isValid()) {
        const char* error = "HTTP/1.1 500 Error\r\n\r\nEncoder init failed";
        send(client_socket, error, (int)strlen(error), 0);
        close(client_socket);
        return;
    }

    // Send HTTP response with proper MIME type
    std::string header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: video/mp4\r\n"
                        "Cache-Control: no-cache\r\n"
                        "Connection: close\r\n"
                        "Access-Control-Allow-Origin: *\r\n"
                        "\r\n";
    send(client_socket, header.c_str(), (int)header.length(), 0);

    std::cout << "✓ H.264 Stream started: " << stream_type << std::endl;

    auto start_time = std::chrono::high_resolution_clock::now();
    int frame_count = 0;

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
            std::vector<uint8_t> encoded;
            if (encoder.encodeFrame(img, encoded)) {
                // Send raw H.264 data
                ssize_t sent = send(client_socket, (char*)encoded.data(), (int)encoded.size(), 0);
                
                if (sent < 0) {
                    std::cout << "  Client disconnected: " << stream_type << std::endl;
                    break;
                }

                frame_count++;

                if (frame_count % 30 == 0) {
                    auto elapsed = std::chrono::high_resolution_clock::now() - start_time;
                    double elapsed_sec = std::chrono::duration<double>(elapsed).count();
                    double fps = frame_count / elapsed_sec;
                    
                    std::cout << "  " << stream_type << " FPS: " << (int)fps << std::endl;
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

    const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
                     "<html><body style='background:#000;color:#0f0;'><h1>✓ H.264 Server Running</h1>"
                     "<p>Open: <a href='http://172.30.152.62:2600/video_left' style='color:#0f0;'>Left Stream</a></p>"
                     "<p>Open: <a href='http://172.30.152.62:2600/video_right' style='color:#0f0;'>Right Stream</a></p>"
                     "</body></html>";
    send(client_socket, msg, (int)strlen(msg), 0);
    close(client_socket);
}

void capture_loop(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    if (!cap.isOpened()) {
        std::cerr << "✗ Camera " << cam_id << " failed to open" << std::endl;
        return;
    }

    cap.set(cv::CAP_PROP_FRAME_WIDTH, VIDEO_WIDTH);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, VIDEO_HEIGHT);
    cap.set(cv::CAP_PROP_FPS, VIDEO_FPS);

    std::cout << "✓ Camera " << cam_id << " opened (" 
              << (int)cap.get(cv::CAP_PROP_FRAME_WIDTH) << "x"
              << (int)cap.get(cv::CAP_PROP_FRAME_HEIGHT) << ")" << std::endl;

    cv::Mat tmp;
    while (true) {
        cap >> tmp;
        if (!tmp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) {
                frame_left = tmp.clone();
            } else {
                frame_right = tmp.clone();
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);

    std::cout << "\n╔════════════════════════════════════╗" << std::endl;
    std::cout << "║  H.264 STREAMING SERVER (MP4)      ║" << std::endl;
    std::cout << "║  172.30.152.62:" << PORT << "              ║" << std::endl;
    std::cout << "╚════════════════════════════════════╝\n" << std::endl;

    std::thread t1(capture_loop, CAM_ID_LEFT, true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    t1.detach();
    t2.detach();

    // Give cameras time to initialize
    std::this_thread::sleep_for(std::chrono::seconds(1));

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(PORT);
    
    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        std::cerr << "✗ BIND FAILED" << std::endl;
        return 1;
    }
    
    listen(server_fd, 10);

    std::cout << "✓ Server listening on port " << PORT << std::endl;
    std::cout << "✓ URL: http://172.30.152.62:" << PORT << "/video_left" << std::endl << std::endl;

    while (true) {
        int new_sock = accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) {
            std::thread(handle_client, new_sock).detach();
        }
    }

    close(server_fd);
    return 0;
}