// --- VR TELEPRESENCE SERVER (H.264 - PROPER MP4 FILES) ---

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

#define PORT 2600
#define VIDEO_WIDTH 1280
#define VIDEO_HEIGHT 720
#define VIDEO_FPS 30
#define BITRATE 2000000

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

// Buffer for MP4 output
struct MP4Buffer {
    std::vector<uint8_t> data;
    std::mutex mutex;
};

// Correct signature for write_packet callback
static int write_to_buffer(void* opaque, const uint8_t* buf, int buf_size) {
    MP4Buffer* mp4buf = (MP4Buffer*)opaque;
    {
        std::lock_guard<std::mutex> lock(mp4buf->mutex);
        mp4buf->data.insert(mp4buf->data.end(), buf, buf + buf_size);
    }
    return buf_size;
}

class MP4H264Encoder {
private:
    AVFormatContext* fmt_ctx = nullptr;
    AVStream* video_st = nullptr;
    AVCodecContext* codec_ctx = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* pkt = nullptr;
    SwsContext* sws_ctx = nullptr;
    MP4Buffer* output_buffer = nullptr;
    int pts = 0;
    int width, height;

public:
    MP4H264Encoder(int w, int h) : width(w), height(h) {
        output_buffer = new MP4Buffer();

        // Create format context for MP4
        avformat_alloc_output_context2(&fmt_ctx, nullptr, "mp4", nullptr);
        if (!fmt_ctx) {
            std::cerr << "Could not create output context" << std::endl;
            return;
        }

        // Setup custom I/O
        unsigned char* avio_ctx_buffer = (unsigned char*)av_malloc(4096);
        AVIOContext* avio_ctx = avio_alloc_context(avio_ctx_buffer, 4096, 1, 
                                                    output_buffer, nullptr, 
                                                    write_to_buffer, nullptr);
        fmt_ctx->pb = avio_ctx;
        fmt_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

        // Find encoder
        const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (!codec) {
            std::cerr << "H.264 codec not found" << std::endl;
            return;
        }

        // Create stream
        video_st = avformat_new_stream(fmt_ctx, codec);
        if (!video_st) {
            std::cerr << "Could not create stream" << std::endl;
            return;
        }

        // Codec context
        codec_ctx = avcodec_alloc_context3(codec);
        codec_ctx->codec_id = AV_CODEC_ID_H264;
        codec_ctx->width = width;
        codec_ctx->height = height;
        codec_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
        codec_ctx->time_base = AVRational{1, VIDEO_FPS};
        codec_ctx->framerate = AVRational{VIDEO_FPS, 1};
        codec_ctx->bit_rate = BITRATE;
        codec_ctx->gop_size = 10;

        av_opt_set(codec_ctx->priv_data, "preset", "ultrafast", 0);
        av_opt_set(codec_ctx->priv_data, "tune", "zerolatency", 0);

        // Open encoder
        int ret = avcodec_open2(codec_ctx, codec, nullptr);
        if (ret < 0) {
            char errbuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
            std::cerr << "Could not open codec: " << errbuf << std::endl;
            return;
        }

        // Copy parameters
        avcodec_parameters_from_context(video_st->codecpar, codec_ctx);
        video_st->time_base = codec_ctx->time_base;

        // Write header
        int ret2 = avformat_write_header(fmt_ctx, nullptr);
        if (ret2 < 0) {
            char errbuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret2, errbuf, AV_ERROR_MAX_STRING_SIZE);
            std::cerr << "Could not write header: " << errbuf << std::endl;
        }

        // Allocate frame
        frame = av_frame_alloc();
        frame->format = AV_PIX_FMT_YUV420P;
        frame->width = width;
        frame->height = height;
        av_frame_get_buffer(frame, 0);

        pkt = av_packet_alloc();

        sws_ctx = sws_getContext(width, height, AV_PIX_FMT_BGR24,
                                 width, height, AV_PIX_FMT_YUV420P,
                                 SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);

        std::cout << "✓ MP4 H.264 encoder ready" << std::endl;
    }

    ~MP4H264Encoder() {
        if (fmt_ctx) {
            av_write_trailer(fmt_ctx);
            avio_closep(&fmt_ctx->pb);
            avformat_free_context(fmt_ctx);
        }
        if (sws_ctx) sws_freeContext(sws_ctx);
        if (frame) av_frame_free(&frame);
        if (pkt) av_packet_free(&pkt);
        if (codec_ctx) avcodec_free_context(&codec_ctx);
        if (output_buffer) delete output_buffer;
    }

    bool isValid() { return fmt_ctx && codec_ctx && video_st; }

    bool encodeFrame(const cv::Mat& bgr, std::vector<uint8_t>& out) {
        if (!isValid() || bgr.empty()) return false;

        cv::Mat src = bgr.clone();
        if (!src.isContinuous()) src = src.clone();

        if (src.cols != width || src.rows != height) {
            cv::resize(src, src, cv::Size(width, height));
        }

        // Convert to YUV420P
        const uint8_t* data[1] = {src.data};
        int linesize[1] = {(int)src.step[0]};
        sws_scale(sws_ctx, data, linesize, 0, src.rows,
                 frame->data, frame->linesize);

        frame->pts = pts++;

        // Encode
        int ret = avcodec_send_frame(codec_ctx, frame);
        if (ret < 0) {
            char errbuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
            std::cerr << "Error sending frame: " << errbuf << std::endl;
            return false;
        }

        out.clear();
        while (true) {
            ret = avcodec_receive_packet(codec_ctx, pkt);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
            if (ret < 0) {
                char errbuf[AV_ERROR_MAX_STRING_SIZE];
                av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
                std::cerr << "Error receiving packet: " << errbuf << std::endl;
                return false;
            }

            pkt->stream_index = video_st->index;
            
            // Write to output
            ret = av_interleaved_write_frame(fmt_ctx, pkt);
            if (ret < 0) {
                char errbuf[AV_ERROR_MAX_STRING_SIZE];
                av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
                std::cerr << "Error writing frame: " << errbuf << std::endl;
            }
            
            // Get buffer contents
            {
                std::lock_guard<std::mutex> lock(output_buffer->mutex);
                out = output_buffer->data;
                output_buffer->data.clear();
            }
            
            av_packet_unref(pkt);
        }

        return !out.empty();
    }
};

void stream_video(int sock, const std::string& side) {
    MP4H264Encoder encoder(VIDEO_WIDTH, VIDEO_HEIGHT);

    if (!encoder.isValid()) {
        const char* err = "HTTP/1.1 500 Error\r\n\r\nEncoder failed";
        send(sock, err, strlen(err), 0);
        close(sock);
        return;
    }

    // Send HTTP response
    std::string header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: video/mp4\r\n"
                        "Cache-Control: no-cache\r\n"
                        "Connection: close\r\n"
                        "Access-Control-Allow-Origin: *\r\n"
                        "\r\n";
    send(sock, header.c_str(), header.length(), 0);

    std::cout << "✓ MP4 stream started: " << side << std::endl;

    int frames = 0;
    auto start = std::chrono::high_resolution_clock::now();

    while (frames < 3000) {
        cv::Mat img;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            img = (side == "left") ? frame_left.clone() : frame_right.clone();
        }

        if (!img.empty()) {
            std::vector<uint8_t> mp4_data;
            if (encoder.encodeFrame(img, mp4_data)) {
                ssize_t sent = send(sock, (char*)mp4_data.data(), mp4_data.size(), 0);
                if (sent < 0) {
                    std::cout << "  Client disconnected" << std::endl;
                    break;
                }
                
                frames++;
                if (frames % 30 == 0) {
                    auto elapsed = std::chrono::high_resolution_clock::now() - start;
                    double sec = std::chrono::duration<double>(elapsed).count();
                    std::cout << "  " << side << ": " << (int)(frames / sec) << " fps" << std::endl;
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    close(sock);
}

void handle_client(int sock) {
    char buf[512];
    int n = recv(sock, buf, 511, 0);
    if (n <= 0) { close(sock); return; }
    buf[n] = '\0';

    std::string req(buf);
    if (req.find("/video_left") != std::string::npos) {
        std::thread(stream_video, sock, "left").detach();
    } else if (req.find("/video_right") != std::string::npos) {
        std::thread(stream_video, sock, "right").detach();
    } else {
        std::string msg = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\nMP4 H.264 Server OK";
        send(sock, msg.c_str(), msg.length(), 0);
        close(sock);
    }
}

void capture(int cam, bool is_left) {
    cv::VideoCapture cap(cam);
    if (!cap.isOpened()) {
        std::cerr << "✗ Camera " << cam << " failed" << std::endl;
        return;
    }

    cap.set(cv::CAP_PROP_FRAME_WIDTH, VIDEO_WIDTH);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, VIDEO_HEIGHT);
    cap.set(cv::CAP_PROP_FPS, VIDEO_FPS);

    std::cout << "✓ Camera " << cam << " opened" << std::endl;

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

    std::cout << "\n╔════════════════════════════════════╗\n"
              << "║  MP4 H.264 STREAMING SERVER        ║\n"
              << "║  172.30.152.62:2600                ║\n"
              << "╚════════════════════════════════════╝\n" << std::endl;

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

    std::cout << "✓ Listening on port " << PORT << std::endl;

    while (true) {
        int sock = accept(server, nullptr, nullptr);
        if (sock > 0) std::thread(handle_client, sock).detach();
    }

    return 0;
}