// --- SIMPLER H.264 STREAMING (WORKS BETTER ON MOBILE) ---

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
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#define PORT 2600
#define VIDEO_WIDTH 1280
#define VIDEO_HEIGHT 720
#define VIDEO_FPS 30

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

class SimpleH264Encoder {
private:
    AVCodecContext* codec_ctx = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* pkt = nullptr;
    SwsContext* sws_ctx = nullptr;
    int pts = 0;

public:
    SimpleH264Encoder(int w, int h, int fps) {
        const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (!codec) {
            std::cerr << "H.264 codec not found" << std::endl;
            return;
        }

        codec_ctx = avcodec_alloc_context3(codec);
        codec_ctx->width = w;
        codec_ctx->height = h;
        codec_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
        codec_ctx->time_base = {1, fps};
        codec_ctx->bit_rate = 2000000;
        codec_ctx->gop_size = 10;

        av_opt_set(codec_ctx->priv_data, "preset", "ultrafast", 0);
        av_opt_set(codec_ctx->priv_data, "tune", "zerolatency", 0);

        avcodec_open2(codec_ctx, codec, nullptr);

        frame = av_frame_alloc();
        frame->format = codec_ctx->pix_fmt;
        frame->width = w;
        frame->height = h;
        av_frame_get_buffer(frame, 0);

        pkt = av_packet_alloc();

        sws_ctx = sws_getContext(w, h, AV_PIX_FMT_BGR24,
                                 w, h, AV_PIX_FMT_YUV420P,
                                 SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
    }

    ~SimpleH264Encoder() {
        if (sws_ctx) sws_freeContext(sws_ctx);
        if (frame) av_frame_free(&frame);
        if (pkt) av_packet_free(&pkt);
        if (codec_ctx) avcodec_free_context(&codec_ctx);
    }

    bool encode(const cv::Mat& img, std::vector<uint8_t>& out) {
        if (!codec_ctx || img.empty()) return false;

        cv::Mat src = img.clone();
        if (!src.isContinuous()) src = src.clone();

        const uint8_t* data[1] = {src.data};
        int linesize[1] = {(int)src.step[0]};
        sws_scale(sws_ctx, data, linesize, 0, src.rows,
                 frame->data, frame->linesize);

        frame->pts = pts++;

        avcodec_send_frame(codec_ctx, frame);

        out.clear();
        while (avcodec_receive_packet(codec_ctx, pkt) == 0) {
            out.insert(out.end(), pkt->data, pkt->data + pkt->size);
            av_packet_unref(pkt);
        }

        return !out.empty();
    }
};

void stream_camera(int sock, bool is_left) {
    SimpleH264Encoder enc(VIDEO_WIDTH, VIDEO_HEIGHT, VIDEO_FPS);

    // Send MP4 MIME type
    std::string header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: video/mp4\r\n"
                        "Access-Control-Allow-Origin: *\r\n"
                        "Connection: close\r\n\r\n";
    send(sock, header.c_str(), header.length(), 0);

    std::cout << (is_left ? "LEFT" : "RIGHT") << " stream started" << std::endl;

    int frames = 0;
    auto start = std::chrono::high_resolution_clock::now();

    while (frames < 9000) { // ~5 minutes
        cv::Mat img;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            img = is_left ? frame_left.clone() : frame_right.clone();
        }

        if (!img.empty()) {
            std::vector<uint8_t> data;
            if (enc.encode(img, data)) {
                if (send(sock, (char*)data.data(), data.size(), 0) < 0) {
                    std::cout << (is_left ? "LEFT" : "RIGHT") << " client disconnected" << std::endl;
                    break;
                }
                frames++;
                if (frames % 30 == 0) {
                    auto elapsed = std::chrono::high_resolution_clock::now() - start;
                    double sec = std::chrono::duration<double>(elapsed).count();
                    std::cout << (is_left ? "LEFT" : "RIGHT") << ": " << (int)(frames/sec) << " fps" << std::endl;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    close(sock);
}

void handle_request(int sock) {
    char buf[512];
    int n = recv(sock, buf, 511, 0);
    if (n <= 0) { close(sock); return; }
    buf[n] = '\0';

    std::string req(buf);
    if (req.find("/video_left") != std::string::npos) {
        stream_camera(sock, true);
    } else if (req.find("/video_right") != std::string::npos) {
        stream_camera(sock, false);
    } else {
        const char* msg = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\nH.264 Server OK";
        send(sock, msg, strlen(msg), 0);
        close(sock);
    }
}

void capture(int cam, bool is_left) {
    cv::VideoCapture cap(cam);
    if (!cap.isOpened()) return;

    cap.set(cv::CAP_PROP_FRAME_WIDTH, VIDEO_WIDTH);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, VIDEO_HEIGHT);

    cv::Mat tmp;
    while (true) {
        cap >> tmp;
        if (!tmp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) frame_left = tmp;
            else frame_right = tmp;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);

    std::cout << "H.264 Server starting..." << std::endl;

    std::thread(capture, 0, true).detach();
    std::thread(capture, 1, false).detach();
    std::this_thread::sleep_for(std::chrono::seconds(1));

    int server = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    bind(server, (struct sockaddr*)&addr, sizeof(addr));
    listen(server, 5);

    std::cout << "✓ H.264 Server on port " << PORT << std::endl;

    while (true) {
        int sock = accept(server, nullptr, nullptr);
        if (sock > 0) std::thread(handle_request, sock).detach();
    }

    return 0;
}