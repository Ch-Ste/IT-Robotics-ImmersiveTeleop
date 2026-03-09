// --- 3-AXIS ROBOT SERVER ---
// Added: Stereo binaural audio streaming endpoint for Roland CS-10EM

#if defined(_WIN32) || defined(_WIN64)
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  #pragma comment(lib, "ws2_32.lib")
  #define close closesocket
#endif

#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
#include <cstring>
#include <vector>
#include <deque>
#include <condition_variable>
#include "dynamixel_sdk.h"

// ---- PortAudio for mic capture ----
#include <portaudio.h>
#pragma comment(lib, "portaudio_x64.lib")

// --- CONFIGURATION ---
#define PORT 2600
#define CAM_ID_LEFT  0
#define CAM_ID_RIGHT 1

// Motor IDs
#define ID_ALPHA 1
#define ID_BETA  2
#define ID_GAMMA 3

#define BAUDRATE         1000000
#define DEVICENAME       "COM8"
#define PROTOCOL_VERSION 1.0

// Memory Addresses for AX-12A
#define ADDR_MX_TORQUE_ENABLE 24
#define ADDR_MX_GOAL_POSITION 30
#define LEN_MX_GOAL_POSITION  2

// --- AUDIO CONFIGURATION ---
#define AUDIO_SAMPLE_RATE   44100
#define AUDIO_CHANNELS      2          // Stereo — Left ear / Right ear
#define AUDIO_FRAMES_CHUNK  1024       // Samples per chunk (~23ms at 44100)
#define AUDIO_DEVICE_INDEX  -1         // -1 = system default. Set to specific index if needed.

// --- GLOBALS ---
cv::Mat frame_left, frame_right;
std::mutex mtx_frames;

std::atomic<int> target_alpha(512);
std::atomic<int> target_beta(512);
std::atomic<int> target_gamma(512);

// Audio ring buffer — shared between PortAudio callback and HTTP clients
struct AudioChunk {
    std::vector<int16_t> samples; // interleaved stereo: L, R, L, R ...
};
std::deque<AudioChunk>     audio_queue;
std::mutex                 mtx_audio;
std::condition_variable    cv_audio;
const size_t               MAX_AUDIO_QUEUE = 10; // keep ~230ms max buffered

// --- PORTAUDIO CALLBACK ---
// Called by PortAudio every AUDIO_FRAMES_CHUNK frames
// Copies stereo int16 samples into the shared queue
static int pa_callback(
    const void* inputBuffer, void* /*outputBuffer*/,
    unsigned long framesPerBuffer,
    const PaStreamCallbackTimeInfo* /*timeInfo*/,
    PaStreamCallbackFlags /*statusFlags*/,
    void* /*userData*/)
{
    if (!inputBuffer) return paContinue;

    const int16_t* in = static_cast<const int16_t*>(inputBuffer);
    AudioChunk chunk;
    // framesPerBuffer * 2 because stereo (L+R per frame)
    chunk.samples.assign(in, in + framesPerBuffer * AUDIO_CHANNELS);

    {
        std::lock_guard<std::mutex> lock(mtx_audio);
        if (audio_queue.size() >= MAX_AUDIO_QUEUE)
            audio_queue.pop_front(); // drop oldest if client is slow
        audio_queue.push_back(std::move(chunk));
    }
    cv_audio.notify_all();
    return paContinue;
}

// --- AUDIO CAPTURE THREAD ---
void audio_capture_thread_func() {
    PaError err = Pa_Initialize();
    if (err != paNoError) {
        std::cerr << "PortAudio init error: " << Pa_GetErrorText(err) << std::endl;
        return;
    }

    // List devices so you can find the right index in the console
    int numDevices = Pa_GetDeviceCount();
    std::cout << "\n=== Audio Devices ===" << std::endl;
    for (int i = 0; i < numDevices; i++) {
        const PaDeviceInfo* info = Pa_GetDeviceInfo(i);
        std::cout << "  [" << i << "] " << info->name
                  << " (in:" << info->maxInputChannels
                  << " out:" << info->maxOutputChannels << ")" << std::endl;
    }

    PaDeviceIndex deviceIndex = (AUDIO_DEVICE_INDEX == -1)
                                    ? Pa_GetDefaultInputDevice()
                                    : AUDIO_DEVICE_INDEX;

    if (deviceIndex == paNoDevice) {
        std::cerr << "AUDIO ERROR: No input device found." << std::endl;
        Pa_Terminate();
        return;
    }

    std::cout << "\nUsing audio device [" << deviceIndex << "]: "
              << Pa_GetDeviceInfo(deviceIndex)->name << std::endl;

    PaStreamParameters inputParams{};
    inputParams.device                    = deviceIndex;
    inputParams.channelCount              = AUDIO_CHANNELS;
    inputParams.sampleFormat              = paInt16; // 16-bit signed int
    inputParams.suggestedLatency          = Pa_GetDeviceInfo(deviceIndex)->defaultLowInputLatency;
    inputParams.hostApiSpecificStreamInfo = nullptr;

    PaStream* stream = nullptr;
    err = Pa_OpenStream(
        &stream,
        &inputParams,
        nullptr,            // no output
        AUDIO_SAMPLE_RATE,
        AUDIO_FRAMES_CHUNK,
        paClipOff,
        pa_callback,
        nullptr
    );

    if (err != paNoError) {
        std::cerr << "AUDIO ERROR opening stream: " << Pa_GetErrorText(err) << std::endl;
        Pa_Terminate();
        return;
    }

    Pa_StartStream(stream);
    std::cout << "Stereo audio capture started at "
              << AUDIO_SAMPLE_RATE << " Hz (Roland CS-10EM binaural)" << std::endl;

    // Keep thread alive — PortAudio runs its own internal thread via callback
    while (true) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    Pa_StopStream(stream);
    Pa_CloseStream(stream);
    Pa_Terminate();
}

// --- WRITE A MINIMAL WAV HEADER ---
// Used to tell the browser this is 16-bit stereo PCM
// We write a "streaming" WAV with a very large declared size
static std::vector<uint8_t> make_wav_header(int sampleRate, int channels) {
    // Standard WAV header for streaming (data size = 0x7FFFFFFF)
    uint32_t dataSize    = 0x7FFFFFFF;
    uint32_t byteRate    = sampleRate * channels * 2; // 16-bit = 2 bytes/sample
    uint16_t blockAlign  = channels * 2;
    uint32_t chunkSize   = 36 + dataSize;

    std::vector<uint8_t> h(44);
    auto write4 = [&](int offset, uint32_t val) {
        h[offset]   = val & 0xFF;
        h[offset+1] = (val >> 8)  & 0xFF;
        h[offset+2] = (val >> 16) & 0xFF;
        h[offset+3] = (val >> 24) & 0xFF;
    };
    auto write2 = [&](int offset, uint16_t val) {
        h[offset]   = val & 0xFF;
        h[offset+1] = (val >> 8) & 0xFF;
    };

    // RIFF chunk
    h[0]='R'; h[1]='I'; h[2]='F'; h[3]='F';
    write4(4,  chunkSize);
    h[8]='W'; h[9]='A'; h[10]='V'; h[11]='E';
    // fmt sub-chunk
    h[12]='f'; h[13]='m'; h[14]='t'; h[15]=' ';
    write4(16, 16);            // sub-chunk size = 16 for PCM
    write2(20, 1);             // AudioFormat = PCM
    write2(22, channels);
    write4(24, sampleRate);
    write4(28, byteRate);
    write2(32, blockAlign);
    write2(34, 16);            // BitsPerSample
    // data sub-chunk
    h[36]='d'; h[37]='a'; h[38]='t'; h[39]='a';
    write4(40, dataSize);

    return h;
}

// --- MOTOR THREAD ---
void motor_thread_func() {
    dynamixel::PortHandler   *portHandler   = dynamixel::PortHandler::getPortHandler(DEVICENAME);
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

// --- HTTP CLIENT HANDLER ---
void handle_client(int client_socket) {
    char buffer[1024];
    int bytes = recv(client_socket, buffer, 1023, 0);
    if (bytes <= 0) { close(client_socket); return; }
    buffer[bytes] = '\0';
    std::string request(buffer);

    // --- CORS PREFLIGHT ---
    if (request.find("OPTIONS") == 0) {
        const char* resp =
            "HTTP/1.1 204 No Content\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "Access-Control-Allow-Methods: GET, OPTIONS\r\n"
            "\r\n";
        send(client_socket, resp, (int)strlen(resp), 0);
        close(client_socket);
        return;
    }

    // --- CASE 1: 3-AXIS MOTOR COMMAND ---
    if (request.find("GET /set_pose?") != std::string::npos) {
        try {
            size_t idx_a = request.find("a=");
            if (idx_a != std::string::npos) target_alpha.store(std::stoi(request.substr(idx_a + 2)));
            size_t idx_b = request.find("b=");
            if (idx_b != std::string::npos) target_beta.store(std::stoi(request.substr(idx_b + 2)));
            size_t idx_c = request.find("c=");
            if (idx_c != std::string::npos) target_gamma.store(std::stoi(request.substr(idx_c + 2)));
        } catch (...) { /* ignore malformed requests */ }

        const char* resp = "HTTP/1.1 200 OK\r\nAccess-Control-Allow-Origin: *\r\n\r\nOK";
        send(client_socket, resp, (int)strlen(resp), 0);
        close(client_socket);
        return;
    }

    // --- CASE 2: CAMERA STREAMS ---
    bool is_left  = (request.find("/video_left")  != std::string::npos);
    bool is_right = (request.find("/video_right") != std::string::npos);

    if (is_left || is_right) {
        const char* header =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
            "Access-Control-Allow-Origin: *\r\n\r\n";
        send(client_socket, header, (int)strlen(header), 0);

        std::vector<uchar> buf;
        while (true) {
            cv::Mat img;
            {
                std::lock_guard<std::mutex> lock(mtx_frames);
                if (is_left  && !frame_left.empty())  img = frame_left.clone();
                else if (is_right && !frame_right.empty()) img = frame_right.clone();
            }
            if (!img.empty()) {
                cv::imencode(".jpg", img, buf);
                std::string boundary = "--frame\r\nContent-Type: image/jpeg\r\n\r\n";
                if (send(client_socket, boundary.c_str(), (int)boundary.size(), 0) < 0) break;
                if (send(client_socket, (char*)buf.data(), (int)buf.size(), 0) < 0) break;
                if (send(client_socket, "\r\n", 2, 0) < 0) break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(33));
        }
        close(client_socket);
        return;
    }

    // --- CASE 3: BINAURAL AUDIO STREAM ---
    // The browser connects here and receives a continuous stereo PCM WAV stream.
    // Left channel  = CS-10EM left  ear mic = robot's left  side sounds.
    // Right channel = CS-10EM right ear mic = robot's right side sounds.
    if (request.find("/audio") != std::string::npos) {
        const char* header =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: audio/wav\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "Cache-Control: no-cache\r\n"
            "Transfer-Encoding: chunked\r\n"
            "\r\n";
        send(client_socket, header, (int)strlen(header), 0);

        // Send WAV header first so the browser knows the format
        auto wav_hdr = make_wav_header(AUDIO_SAMPLE_RATE, AUDIO_CHANNELS);
        if (send(client_socket, (char*)wav_hdr.data(), (int)wav_hdr.size(), 0) < 0) {
            close(client_socket);
            return;
        }

        // Stream PCM chunks as they arrive from PortAudio
        while (true) {
            AudioChunk chunk;
            {
                std::unique_lock<std::mutex> lock(mtx_audio);
                cv_audio.wait_for(lock, std::chrono::milliseconds(500), [] {
                    return !audio_queue.empty();
                });
                if (audio_queue.empty()) continue;
                chunk = audio_queue.front();
                audio_queue.pop_front();
            }

            // Raw int16 interleaved stereo bytes (L0,R0, L1,R1, ...)
            const char* data = reinterpret_cast<const char*>(chunk.samples.data());
            int dataSize     = (int)(chunk.samples.size() * sizeof(int16_t));
            if (send(client_socket, data, dataSize, 0) < 0) break;
        }

        close(client_socket);
        return;
    }

    // --- DEFAULT ---
    const char* msg =
        "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
        "<h1>3-Axis Robot Ready</h1>"
        "<p>Endpoints: /video_left /video_right /audio /set_pose?a=&b=&c=</p>";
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
    cv::Mat temp;
    while (true) {
        cap >> temp;
        if (!temp.empty()) {
            std::lock_guard<std::mutex> lock(mtx_frames);
            if (is_left) frame_left  = temp.clone();
            else         frame_right = temp.clone();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int main() {
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);

    std::thread t1(capture_loop, CAM_ID_LEFT,  true);
    std::thread t2(capture_loop, CAM_ID_RIGHT, false);
    std::thread t3(motor_thread_func);
    std::thread t4(audio_capture_thread_func); // NEW: binaural audio
    t1.detach(); t2.detach(); t3.detach(); t4.detach();

    int server_fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family      = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port        = htons(PORT);
    bind(server_fd,   (struct sockaddr*)&address, sizeof(address));
    listen(server_fd, 10);

    std::cout << "3-Axis + Binaural Audio Server running on Port " << PORT << std::endl;

    while (true) {
        int new_sock = (int)accept(server_fd, nullptr, nullptr);
        if (new_sock > 0) std::thread(handle_client, new_sock).detach();
    }

    WSACleanup();
    return 0;
}