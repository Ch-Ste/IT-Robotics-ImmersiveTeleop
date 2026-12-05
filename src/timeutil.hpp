#pragma once
#include <chrono>

// Wall-clock time in ms since the Unix epoch. Same unit as JavaScript's Date.now().
inline long long unix_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}
