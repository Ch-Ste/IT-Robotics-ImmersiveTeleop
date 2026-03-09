// --- VR TELEPRESENCE SERVER (H.264 - PROPER fMP4 STREAMING) ---

#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <netinet/tcp.h>  // ← ADD THIS for TCP_NODELAY
#include <arpa/inet.h>
#include <unistd.h>
#include <signal.h>
#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <cstring>
#include <chrono>
#include <cstdint>
#include <vector>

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

enum Resolution {
    RES_360P = 0,
    RES_480P = 1,
    RES_720P = 2,
    RES_1080P = 3
};

struct ResolutionConfig {
    int width;
    int height;
    int jpeg_quality;
    const char* name;
};

const ResolutionConfig RESOLUTIONS[] = {
    {640, 360, 90, "360P"},
    {854, 480, 85, "480P"},
    {1280, 720, 80, "720P"},
    {1920, 1080, 75, "1080P"}
};

cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

// Helper to write big-endian integers
void write_be32(std::vector<uint8_t>& buf, uint32_t val) {
    buf.push_back((val >> 24) & 0xFF);
    buf.push_back((val >> 16) & 0xFF);
    buf.push_back((val >> 8) & 0xFF);
    buf.push_back(val & 0xFF);
}

void write_be16(std::vector<uint8_t>& buf, uint16_t val) {
    buf.push_back((val >> 8) & 0xFF);
    buf.push_back(val & 0xFF);
}

// Create fMP4 FTYP atom (file type)
std::vector<uint8_t> createFtypAtom() {
    std::vector<uint8_t> ftyp;
    
    // Box size: 20 bytes
    write_be32(ftyp, 20);
    
    // Box type: 'ftyp'
    ftyp.push_back('f');
    ftyp.push_back('t');
    ftyp.push_back('y');
    ftyp.push_back('p');
    
    // Major brand: 'isom'
    ftyp.push_back('i');
    ftyp.push_back('s');
    ftyp.push_back('o');
    ftyp.push_back('m');
    
    // Minor version: 512
    write_be32(ftyp, 512);
    
    // Compatible brand: 'isom'
    ftyp.push_back('i');
    ftyp.push_back('s');
    ftyp.push_back('o');
    ftyp.push_back('m');
    
    return ftyp;
}

// Create fMP4 MOOV atom (metadata) - simplified version
std::vector<uint8_t> createMoovAtom(int width, int height, int fps) {
    std::vector<uint8_t> moov;
    std::vector<uint8_t> moovData;
    
    // MVHD (Movie Header) - simplified
    std::vector<uint8_t> mvhd;
    write_be32(mvhd, 108); // Size
    mvhd.push_back('m');
    mvhd.push_back('v');
    mvhd.push_back('h');
    mvhd.push_back('d');
    mvhd.push_back(0); // Version
    write_be32(mvhd, 0); // Flags
    write_be32(mvhd, 0); // Creation time
    write_be32(mvhd, 0); // Modification time
    write_be32(mvhd, 1000); // Timescale
    write_be32(mvhd, 0); // Duration
    write_be32(mvhd, 0x00010000); // Playback speed (1.0)
    write_be16(mvhd, 0x0100); // Volume (1.0)
    mvhd.insert(mvhd.end(), 10, 0); // Reserved
    
    // Matrix (identity) - 9 values of 4 bytes each
    write_be32(mvhd, 0x00010000);
    write_be32(mvhd, 0);
    write_be32(mvhd, 0);
    write_be32(mvhd, 0);
    write_be32(mvhd, 0x00010000);
    write_be32(mvhd, 0);
    write_be32(mvhd, 0);
    write_be32(mvhd, 0);
    write_be32(mvhd, 0x40000000);
    
    write_be32(mvhd, 2); // Next track ID
    
    moovData.insert(moovData.end(), mvhd.begin(), mvhd.end());
    
    // Wrap in moov box
    write_be32(moov, moovData.size() + 8);
    moov.push_back('m');
    moov.push_back('o');
    moov.push_back('o');
    moov.push_back('v');
    moov.insert(moov.end(), moovData.begin(), moovData.end());
    
    return moov;
}

// Create fMP4 MOOF atom (movie fragment)
std::vector<uint8_t> createMoofAtom(uint32_t sequenceNum) {
    std::vector<uint8_t> moof;
    std::vector<uint8_t> moofData;
    
    // MFHD (Movie Fragment Header)
    std::vector<uint8_t> mfhd;
    write_be32(mfhd, 16); // Size
    mfhd.push_back('m');
    mfhd.push_back('f');
    mfhd.push_back('h');
    mfhd.push_back('d');
    mfhd.push_back(0); // Version
    write_be32(mfhd, 0); // Flags
    write_be32(mfhd, sequenceNum); // Sequence number
    
    moofData.insert(moofData.end(), mfhd.begin(), mfhd.end());
    
    // TRAF (Track Fragment)
    std::vector<uint8_t> traf;
    write_be32(traf, 16); // TFHD size
    traf.push_back('t');
    traf.push_back('f');
    traf.push_back('h');
    traf.push_back('d');
    traf.push_back(0); // Version
    write_be32(traf, 0); // Flags
    write_be32(traf, 1); // Track ID
    
    moofData.insert(moofData.end(), traf.begin(), traf.end());
    
    // Wrap in moof box
    write_be32(moof, moofData.size() + 8);
    moof.push_back('m');
    moof.push_back('o');
    moof.push_back('o');
    moof.push_back('f');
    moof.insert(moof.end(), moofData.begin(), moofData.end());
    
    return moof;
}

// Create fMP4 MDAT atom (media data)
std::vector<uint8_t> createMdatAtom(const std::vector<uint8_t>& data) {
    std::vector<uint8_t> mdat;
    
    // Size (4 bytes) + type (4 bytes) + data
    write_be32(mdat, data.size() + 8);
    mdat.push_back('m');
    mdat.push_back('d');
    mdat.push_back('a');
    mdat.push_back('t');
    mdat.insert(mdat.end(), data.begin(), data.end());
    
    return mdat;
}

class H264Encoder {
private:
    AVCodecContext* codec_ctx;
    const AVCodec* codec;
    AVFrame* frame;
    AVPacket* pkt;
    SwsContext* sws_ctx;
    int frame_count;
    int width, height;

public:
    H264Encoder(int w, int h) : frame_count(0), width(w), height(h), codec_ctx(nullptr) {
        codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (!codec) {
            std::cerr << "✗ H.264 codec not found" << std::endl;
            return;
        }

        codec_ctx = avcodec_alloc_context3(codec);
        if (!codec_ctx) {
            std::cerr << "✗ Could not allocate codec context" << std::endl;
            return;
        }

        codec_ctx->width = width;
        codec_ctx->height = height;
        codec_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
        codec_ctx->time_base = AVRational{1, VIDEO_FPS};
        codec_ctx->framerate = AVRational{VIDEO_FPS, 1};
        codec_ctx->bit_rate = 2000000;
        codec_ctx->gop_size = 10;

        av_opt_set(codec_ctx->priv_data, "preset", "ultrafast", 0);
        av_opt_set(codec_ctx->priv_data, "tune", "zerolatency", 0);

        int ret = avcodec_open2(codec_ctx, codec, nullptr);
        if (ret < 0) {
            char errbuf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, errbuf, AV_ERROR_MAX_STRING_SIZE);
            std::cerr << "✗ Failed to open codec: " << errbuf << std::endl;
            avcodec_free_context(&codec_ctx);
            codec_ctx = nullptr;
            return;
        }

        frame = av_frame_alloc();
        if (!frame) {
            std::cerr << "✗ Could not allocate frame" << std::endl;
            return;
        }
        
        frame->format = AV_PIX_FMT_YUV420P;
        frame->width = width;
        frame->height = height;
        av_frame_get_buffer(frame, 0);

        pkt = av_packet_alloc();
        if (!pkt) {
            std::cerr << "✗ Could not allocate packet" << std::endl;
            return;
        }

        sws_ctx = sws_getContext(width, height, AV_PIX_FMT_BGR24,
                                 width, height, AV_PIX_FMT_YUV420P,
                                 SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        
        if (!sws_ctx) {
            std::cerr << "✗ Could not create color space context" << std::endl;
            return;
        }

        std::cout << "✓ H.264 encoder initialized (" << width << "x" << height << ")" << std::endl;
    }

    ~H264Encoder() {
        if (sws_ctx) sws_freeContext(sws_ctx);
        if (frame) av_frame_free(&frame);
        if (pkt) av_packet_free(&pkt);
        if (codec_ctx) avcodec_free_context(&codec_ctx);
    }

    bool isValid() const { return codec_ctx != nullptr; }

    bool encodeFrame(const cv::Mat& bgr, std::vector<uint8_t>& out) {
        if (!isValid() || bgr.empty()) return false;

        cv::Mat src = bgr.clone();
        if (!src.isContinuous()) src = src.clone();

        if (src.cols != width || src.rows != height) {
            cv::resize(src, src, cv::Size(width, height), 0, 0, cv::INTER_LINEAR);
        }

        const uint8_t* data[1] = {src.data};
        int linesize[1] = {(int)src.step[0]};
        sws_scale(sws_ctx, data, linesize, 0, src.rows,
                 frame->data, frame->linesize);

        frame->pts = frame_count++;

        int ret = avcodec_send_frame(codec_ctx, frame);
        if (ret < 0) return false;

        out.clear();
        while (true) {
            ret = avcodec_receive_packet(codec_ctx, pkt);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
            if (ret < 0) return false;

            out.insert(out.end(), pkt->data, pkt->data + pkt->size);
            av_packet_unref(pkt);
        }

        return !out.empty();
    }
};

Resolution parseResolution(const std::string& request) {
    size_t res_pos = request.find("?res=");
    if (res_pos == std::string::npos) return RES_480P;
    
    try {
        std::string res_str = request.substr(res_pos + 5, 4);
        int res_val = std::stoi(res_str);
        
        if (res_val == 360) return RES_360P;
        if (res_val == 480) return RES_480P;
        if (res_val == 720) return RES_720P;
        if (res_val == 1080) return RES_1080P;
    } catch (...) {
        // If parsing fails, return default
    }
    
    return RES_480P;
}

void stream_h264_fmp4(int client_socket, const std::string& stream_type, Resolution res) {
    ResolutionConfig cfg = RESOLUTIONS[res];
    H264Encoder encoder(cfg.width, cfg.height);

    if (!encoder.isValid()) {
        const char* error = "HTTP/1.1 500 Internal Server Error\r\n\r\nEncoder initialization failed";
        send(client_socket, error, strlen(error), 0);
        close(client_socket);
        return;
    }

    // Send HTTP headers
    std::string header = "HTTP/1.1 200 OK\r\n"
                        "Content-Type: video/mp4\r\n"
                        "Cache-Control: no-cache\r\n"
                        "Connection: close\r\n"
                        "Access-Control-Allow-Origin: *\r\n"
                        "\r\n";
    
    // Enable TCP_NODELAY for low latency
    int flag = 1;
    setsockopt(client_socket, IPPROTO_TCP, TCP_NODELAY, (const char*)&flag, sizeof(int));
    
    // Increase socket buffer
    int sendbuf = 262144;
    setsockopt(client_socket, SOL_SOCKET, SO_SNDBUF, (const char*)&sendbuf, sizeof(sendbuf));
    
    ssize_t sent = send(client_socket, header.c_str(), header.length(), 0);
    if (sent < 0) {
        std::cerr << "✗ Failed to send header" << std::endl;
        close(client_socket);
        return;
    }

    // Send fMP4 initialization segments
    auto ftyp = createFtypAtom();
    auto moov = createMoovAtom(cfg.width, cfg.height, VIDEO_FPS);

    send(client_socket, (const char*)ftyp.data(), ftyp.size(), 0);
    send(client_socket, (const char*)moov.data(), moov.size(), 0);

    std::cout << "✓ fMP4 Stream (" << cfg.name << "): " << stream_type << std::endl;

    uint32_t frame_num = 0;
    int frames = 0;
    auto start = std::chrono::high_resolution_clock::now();

    while (frames < 3000) {
        cv::Mat img;
        {
            std::lock_guard<std::mutex> lock(mtx_frames);
            img = (stream_type == "left") ? frame_left.clone() : frame_right.clone();
        }

        if (!img.empty()) {
            std::vector<uint8_t> encoded;
            if (encoder.encodeFrame(img, encoded)) {
                // Send movie fragment
                auto moof = createMoofAtom(frame_num);
                auto mdat = createMdatAtom(encoded);

                ssize_t sent_moof = send(client_socket, (const char*)moof.data(), moof.size(), MSG_NOSIGNAL);
                if (sent_moof < 0) {
                    std::cout << "  ✗ Client disconnected: " << stream_type << std::endl;
                    break;
                }

                ssize_t sent_mdat = send(client_socket, (const char*)mdat.data(), mdat.size(), MSG_NOSIGNAL);
                if (sent_mdat < 0) {
                    std::cout << "  ✗ Client disconnected: " << stream_type << std::endl;
                    break;
                }

                frame_num++;
                frames++;

                if (frames % 30 == 0) {
                    auto elapsed = std::chrono::high_resolution_clock::now() - start;
                    double sec = std::chrono::duration<double>(elapsed).count();
                    std::cout << "  " << stream_type << " | " << cfg.name 
                             << " | FPS: " << (int)(frames / sec) << std::endl;
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    close(client_socket);
    std::cout << "  Stream ended: " << stream_type << " (" << frames << " frames)" << std::endl;
}

void handle_request(int sock) {
    char buf[1024] = {0};
    ssize_t n = recv(sock, buf, 1023, 0);
    if (n <= 0) { close(sock); return; }
    buf[n] = '\0';

    std::string req(buf);
    Resolution res = parseResolution(req);

    std::cout << "✓ Request received" << std::endl;

    if (req.find("/video_left") != std::string::npos) {
        std::thread(stream_h264_fmp4, sock, "left", res).detach();
    } else if (req.find("/video_right") != std::string::npos) {
        std::thread(stream_h264_fmp4, sock, "right", res).detach();
    } else {
        std::string msg = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\nfMP4 H.264 Server Ready";
        send(sock, msg.c_str(), msg.length(), 0);
        close(sock);
    }
}

void capture(int cam, bool is_left) {
    cv::VideoCapture cap(cam);
    if (!cap.isOpened()) {
        std::cerr << "✗ Could not open camera " << cam << std::endl;
        return;
    }

    cap.set(cv::CAP_PROP_BUFFERSIZE, 1);
    cap.set(cv::CAP_PROP_FPS, 60);

    std::cout << "✓ Camera " << cam << " opened" << std::endl;

    cv::Mat tmp;
    while (true) {
        cap >> tmp;
        if (!tmp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) frame_left = tmp.clone();
            else frame_right = tmp.clone();
        }
    }
}

int main() {
    signal(SIGPIPE, SIG_IGN);

    std::cout << "\n╔════════════════════════════════════╗\n"
              << "║  fMP4 H.264 STREAMING SERVER       ║\n"
              << "║  172.30.152.62:2600                ║\n"
              << "╚════════════════════════════════════╝\n" << std::endl;

    std::thread(capture, 0, true).detach();
    std::thread(capture, 1, false).detach();
    std::this_thread::sleep_for(std::chrono::seconds(1));

    int server = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    bind(server, (struct sockaddr*)&addr, sizeof(addr));
    listen(server, 5);

    std::cout << "✓ fMP4 server listening on port " << PORT << std::endl;

    while (true) {
        int sock = accept(server, nullptr, nullptr);
        if (sock > 0) std::thread(handle_request, sock).detach();
    }

    return 0;
}