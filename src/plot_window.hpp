#pragma once
#include <atomic>
#include <deque>
#include <mutex>
#include <vector>

struct PlotSample {
    float cmd_deg[3];   // commanded angle, 0..300
    float act_deg[3];   // measured angle, 0..300
};

class PlotBuffer {
public:
    void push(const PlotSample& s) {
        std::lock_guard<std::mutex> lock(m_);
        samples_.push_back(s);
        if (samples_.size() > kMax) samples_.pop_front();
    }
    std::vector<PlotSample> snapshot() const {
        std::lock_guard<std::mutex> lock(m_);
        return {samples_.begin(), samples_.end()};
    }
    static constexpr size_t kMax = 300;   // ~6 s at 50 Hz

private:
    mutable std::mutex m_;
    std::deque<PlotSample> samples_;
};

// Blocks until `running` is false or ESC is pressed (which also clears `running`).
// Call it from the main thread: on macOS, HighGUI only works there.
void run_plot_loop(PlotBuffer& buffer, std::atomic<bool>& running);
