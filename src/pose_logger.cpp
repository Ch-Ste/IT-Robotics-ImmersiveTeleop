#include "pose_logger.hpp"

#include <chrono>
#include <fstream>
#include <iostream>

namespace {
constexpr size_t kMaxQueue = 20000;   // drop samples rather than eat all the RAM if the disk stalls
}

bool PoseLogger::start() {
    running_ = true;
    thread_ = std::thread(&PoseLogger::run, this);
    return true;
}

void PoseLogger::stop() {
    if (!running_.exchange(false)) return;
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void PoseLogger::push(const PoseSample& s) {
    {
        std::lock_guard<std::mutex> lock(m_);
        if (queue_.size() >= kMaxQueue) return;
        queue_.push_back(s);
    }
    cv_.notify_one();
}

void PoseLogger::run() {
    std::ofstream file(path_, std::ios::app);
    if (!file.is_open()) {
        std::cerr << "LOG ERROR: could not open " << path_ << "\n";
        return;
    }

    file.seekp(0, std::ios::end);
    if (file.tellp() == 0) {
        file << "timestamp_ms,client_to_server_ms,alpha_target,alpha_actual,"
                "beta_target,beta_actual,gamma_target,gamma_actual\n";
    }

    std::deque<PoseSample> batch;
    while (true) {
        {
            std::unique_lock<std::mutex> lock(m_);
            cv_.wait_for(lock, std::chrono::milliseconds(500),
                         [&] { return !queue_.empty() || !running_; });
            batch.swap(queue_);
        }
        for (const auto& s : batch) {
            file << s.timestamp_ms << ',';
            if (s.latency_ms >= 0) file << s.latency_ms;   // blank when unknown
            file << ',' << s.target[0] << ',' << s.actual[0]
                 << ',' << s.target[1] << ',' << s.actual[1]
                 << ',' << s.target[2] << ',' << s.actual[2] << '\n';
        }
        file.flush();
        bool done = batch.empty() && !running_;
        batch.clear();
        if (done) break;
    }
}
