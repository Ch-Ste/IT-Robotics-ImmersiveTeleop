// --- VR TELEPRESENCE SERVER (FRAGMENTED MP4 H.264/H.265) ---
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
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#define PORT 2600
#define WIDTH 1280
#define HEIGHT 720
#define FPS 30

// CHANGE THIS TO AV_CODEC_ID_HEVC FOR H.265
#define CODEC_ID AV_CODEC_ID_H264 

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

// Callback to send encoded fragments directly to the socket
static int write_packet(void* opaque, uint8_t* buf, int buf_size) {
    int sock = *(int*)opaque;
    return send(sock, (char*)buf, buf_size, 0);
}

void stream_video(int client_sock, std::string side) {
    AVFormatContext* fmt_ctx = nullptr;
    avformat_alloc_output_context2(&fmt_ctx, nullptr, "mp4", nullptr);

    // Setup Custom I/O for streaming over HTTP socket
    size_t avio_ctx_buff_size = 4096;
    uint8_t* avio_ctx_buffer = (uint8_t*)av_malloc(avio_ctx_buff_size);
    AVIOContext* avio_ctx = avio_alloc_context(avio_ctx_buffer, avio_ctx_buff_size, 1, &client_sock, nullptr, write_packet, nullptr);
    fmt_ctx->pb = avio_ctx;
    fmt_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

    const AVCodec* codec = avcodec_find_encoder(CODEC_ID);
    AVStream* stream = avformat_new_stream(fmt_ctx, codec);
    AVCodecContext* c = avcodec_alloc_context3(codec);
    
    c->width = WIDTH; c->height = HEIGHT;
    c->time_base = {1, FPS}; c->framerate = {FPS, 1};
    c->pix_fmt = AV_PIX_FMT_YUV420P;
    c->bit_rate = 2000000;
    c->gop_size = 10; // Frequent keyframes for lower latency

    // Low latency settings
    av_opt_set(c->priv_data, "preset", "ultrafast", 0);
    av_opt_set(c->priv_data, "tune", "zerolatency", 0);
    
    avcodec_open2(c, codec, nullptr);
    avcodec_parameters_from_context(stream->codecpar, c);

    // CRITICAL: Set Fragmented MP4 Flags
    AVDictionary* opts = nullptr;
    av_dict_set(&opts, "movflags", "empty_moov+omit_tfhd_offset+frag_keyframe+default_base_moof", 0);
    
    // Send HTTP Response Header
    std::string header = "HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nConnection: close\r\nAccess-Control-Allow-Origin: *\r\n\r\n";
    send(client_sock, header.c_str(), header.length(), 0);

    avformat_write_header(fmt_ctx, &opts);

    SwsContext* sws = sws_getContext(WIDTH, HEIGHT, AV_PIX_FMT_BGR24, WIDTH, HEIGHT, AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr);
    AVFrame* frame = av_frame_alloc();
    frame->format = c->pix_fmt; frame->width = WIDTH; frame->height = HEIGHT;
    av_frame_get_buffer(frame, 0);

    int pts = 0;
    while (true) {
        cv::Mat img;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            img = (side == "left") ? frame_left.clone() : frame_right.clone();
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
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
    
    // Clean up (unreachable in this loop but good practice)
    av_write_trailer(fmt_ctx);
}

void capture_loop(int cam_id, bool is_left) {
    cv::VideoCapture cap(cam_id);
    cap.set(cv::CAP_PROP_FRAME_WIDTH, WIDTH);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, HEIGHT);
    while (true) {
        cv::Mat tmp;
        if (cap.read(tmp)) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) frame_left = tmp; else frame_right = tmp;
        }
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);
    std::thread(capture_loop, 0, true).detach();
    std::thread(capture_loop, 1, false).detach();

    int server = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{AF_INET, htons(PORT), INADDR_ANY};
    bind(server, (struct sockaddr*)&addr, sizeof(addr));
    listen(server, 5);

    while (true) {
        int client = accept(server, nullptr, nullptr);
        char buf[1024];
        recv(client, buf, 1024, 0);
        std::string req(buf);
        if (req.find("/video_left") != std::string::npos) std::thread(stream_video, client, "left").detach();
        else if (req.find("/video_right") != std::string::npos) std::thread(stream_video, client, "right").detach();
        else close(client);
    }
    return 0;
}