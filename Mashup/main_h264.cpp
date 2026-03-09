// --- VR TELEPRESENCE SERVER (fMP4 H.264/H.265) ---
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

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}

#define PORT 2600
#define WIDTH 1280
#define HEIGHT 720

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

// Modern signature: 'const uint8_t*' for the buffer parameter
static int write_packet_cb(void* opaque, const uint8_t* buf, int buf_size) {
    int sock = *(int*)opaque;
    return (int)send(sock, (const char*)buf, buf_size, 0);
}

void stream_video(int client_sock, std::string side) {
    std::cout << "✓ Client connected to " << side << " stream" << std::endl;

    // 1. Send HTTP Header
    std::string header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: video/mp4\r\n"
                        "Access-Control-Allow-Origin: *\r\n"
                        "Connection: close\r\n\r\n";
    send(client_sock, header.c_str(), (int)header.length(), 0);

    // 2. Setup FFmpeg Format Context
    AVFormatContext* fmt_ctx = nullptr;
    avformat_alloc_output_context2(&fmt_ctx, nullptr, "mp4", nullptr);

    size_t avio_ctx_buff_size = 4096;
    uint8_t* avio_ctx_buffer = (uint8_t*)av_malloc(avio_ctx_buff_size);
    AVIOContext* avio_ctx = avio_alloc_context(avio_ctx_buffer, avio_ctx_buff_size, 1, &client_sock, nullptr, write_packet_cb, nullptr);
    fmt_ctx->pb = avio_ctx;

    // 3. Setup H.264 Encoder (Baseline profile for maximum mobile compatibility)
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_H264);
    AVStream* stream = avformat_new_stream(fmt_ctx, codec);
    AVCodecContext* c = avcodec_alloc_context3(codec);
    
    c->width = WIDTH; 
    c->height = HEIGHT;
    c->time_base = {1, 30}; 
    c->framerate = {30, 1};
    c->pix_fmt = AV_PIX_FMT_YUV420P;
    c->bit_rate = 2500000;
    c->gop_size = 10; // Frequent keyframes allow browser to "jump in" quickly

    av_opt_set(c->priv_data, "preset", "ultrafast", 0);
    av_opt_set(c->priv_data, "tune", "zerolatency", 0);
    // Force baseline profile to ensure Android hardware decoding works
    av_opt_set(c->priv_data, "profile", "baseline", 0);

    avcodec_open2(c, codec, nullptr);
    avcodec_parameters_from_context(stream->codecpar, c);

    // 4. Fragmented MP4 Flags
    AVDictionary* opts = nullptr;
    av_dict_set(&opts, "movflags", "empty_moov+omit_tfhd_offset+frag_keyframe+default_base_moof", 0);
    
    if (avformat_write_header(fmt_ctx, &opts) < 0) return;

    // 5. Processing Loop
    SwsContext* sws = sws_getContext(WIDTH, HEIGHT, AV_PIX_FMT_BGR24, WIDTH, HEIGHT, AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr);
    AVFrame* frame = av_frame_alloc();
    frame->format = c->pix_fmt; 
    frame->width = WIDTH; 
    frame->height = HEIGHT;
    av_frame_get_buffer(frame, 0);

    int pts = 0;
    while (true) {
        cv::Mat img;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            img = (side == "left" && !frame_left.empty()) ? frame_left.clone() : (!frame_right.empty() ? frame_right.clone() : cv::Mat());
        }

        if (!img.empty()) {
            if(img.cols != WIDTH || img.rows != HEIGHT) cv::resize(img, img, cv::Size(WIDTH, HEIGHT));
            const uint8_t* src_data[] = {img.data};
            int src_linesize[] = {(int)img.step[0]};
            sws_scale(sws, src_data, src_linesize, 0, HEIGHT, frame->data, frame->linesize);
            frame->pts = pts++;

            if (avcodec_send_frame(c, frame) >= 0) {
                AVPacket* pkt = av_packet_alloc();
                while (avcodec_receive_packet(c, pkt) >= 0) {
                    av_interleaved_write_frame(fmt_ctx, pkt);
                    av_packet_unref(pkt);
                }
                av_packet_free(&pkt);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
}

void capture_loop(int id, bool is_left) {
    cv::VideoCapture cap(id);
    cv::Mat tmp;
    while(true) {
        if(cap.read(tmp)) {
            std::lock_guard<std::mutex> l(mtx_frames);
            if(is_left) frame_left = tmp.clone(); else frame_right = tmp.clone();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);
    std::thread(capture_loop, 0, true).detach();
    std::thread(capture_loop, 1, false).detach();

    int server = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    // FIX: Manual initialization to avoid narrowing error on macOS
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(PORT);

    if (bind(server, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        std::cerr << "✗ Bind failed" << std::endl;
        return -1;
    }
    
    listen(server, 5);
    std::cout << "✓ fMP4 Server running on port " << PORT << std::endl;

    while (true) {
        int client = accept(server, nullptr, nullptr);
        char buf[1024]; 
        ssize_t n = recv(client, buf, 1024, 0);
        if (n > 0) {
            std::string r(buf);
            if (r.find("/video_left") != std::string::npos) std::thread(stream_video, client, "left").detach();
            else if (r.find("/video_right") != std::string::npos) std::thread(stream_video, client, "right").detach();
            else close(client);
        } else close(client);
    }
    return 0;
}