#pragma once

// This header gives the mod a reader of the steady clock, the clock used to measure computation
// time.

#include <chrono>

namespace timer {

// `timer::readClockSec` returns the steady clock time in seconds, from an arbitrary start.
// Only differences between two readings are meaningful. Any thread may call it.
inline double readClockSec() {
    std::chrono::duration<double> sinceStart = std::chrono::steady_clock::now().time_since_epoch();
    double clockSec = sinceStart.count();
    return clockSec;
}

}
