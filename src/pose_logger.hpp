#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

struct PoseSample {
    long long timestamp_ms = 0;   // server clock when the command arrived
    long long latency_ms = -1;    // server time - client time, -1 if the client sent no timestamp
    int target[3] = {0, 0, 0};
    int actual[3] = {0, 0, 0};
};

// Writes samples to a CSV file from its own thread so the HTTP handlers never wait on the disk.
//
// latency_ms is a ONE-WAY number (client -> server) and only means something if the phone and
// the laptop clocks are synchronized. It is not the motion-to-photon latency.
class PoseLogger {
public:
    explicit PoseLogger(std::string path) : path_(std::move(path)) {}
    ~PoseLogger() { stop(); }

    bool start();
    void stop();
    void push(const PoseSample& s);

private:
    void run();

    std::string path_;
    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<PoseSample> queue_;
    std::atomic<bool> running_{false};
};
