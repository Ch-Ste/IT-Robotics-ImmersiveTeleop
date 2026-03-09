// --- VR TELEPRESENCE SERVER (ROBUST fMP4 H.264) ---
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <opencv2/opencv.hpp>
#include <thread>
#include <mutex>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#define PORT 2600
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

// Custom I/O callback to pipe FFmpeg output directly to the TCP socket
static int write_packet(void* opaque, uint8_t* buf, int buf_size) {
    int sock = *(int*)opaque;
    return send(sock, (char*)buf, buf_size, 0);
}

void stream_h264(int client_sock, std::string side) {
    AVFormatContext* fmt_ctx = nullptr;
    avformat_alloc_output_context2(&fmt_ctx, nullptr, "mp4", nullptr);

    // Setup Socket Buffer
    size_t avio_ctx_buff_size = 4096;
    uint8_t* avio_ctx_buffer = (uint8_t*)av_malloc(avio_ctx_buff_size);
    AVIOContext* avio_ctx = avio_alloc_context(avio_ctx_buffer, avio_ctx_buff_size, 1, &client_sock, nullptr, write_packet, nullptr);
    fmt_ctx->pb = avio_ctx;

    // Setup H.264 Encoder
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_H264);
    AVStream* stream = avformat_new_stream(fmt_ctx, codec);
    AVCodecContext* c = avcodec_alloc_context3(codec);
    
    c->width = 1280; c->height = 720;
    c->time_base = {1, 30}; c->framerate = {30, 1};
    c->pix_fmt = AV_PIX_FMT_YUV420P;
    c->bit_rate = 2000000;
    c->gop_size = 15; // Essential for frequent stream entry points

    av_opt_set(c->priv_data, "preset", "ultrafast", 0);
    av_opt_set(c->priv_data, "tune", "zerolatency", 0);
    avcodec_open2(c, codec, nullptr);
    avcodec_parameters_from_context(stream->codecpar, c);

    // CRITICAL: Force Fragmented MP4 mode via libavformat
    AVDictionary* opts = nullptr;
    av_dict_set(&opts, "movflags", "empty_moov+omit_tfhd_offset+frag_keyframe+default_base_moof", 0);
    
    // Send HTTP Headers so Android knows it's a video stream
    std::string header = "HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nAccess-Control-Allow-Origin: *\r\n\r\n";
    send(client_sock, header.c_str(), header.length(), 0);

    avformat_write_header(fmt_ctx, &opts);

    SwsContext* sws = sws_getContext(1280, 720, AV_PIX_FMT_BGR24, 1280, 720, AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr);
    AVFrame* frame = av_frame_alloc();
    frame->format = c->pix_fmt; frame->width = c->width; frame->height = c->height;
    av_frame_get_buffer(frame, 0);

    int pts = 0;
    while (true) {
        cv::Mat img;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            img = (side == "left") ? frame_left.clone() : frame_right.clone();
        }

        if (!img.empty()) {
            const uint8_t* src_data[] = {img.data};
            int src_linesize[] = {(int)img.step[0]};
            sws_scale(sws, src_data, src_linesize, 0, 720, frame->data, frame->linesize);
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
    }
}