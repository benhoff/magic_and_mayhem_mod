#include "ai_energy_poll.h"

#include <chrono>
#include <thread>

namespace {
using Clock = std::chrono::steady_clock;
using std::chrono::duration_cast;
using std::chrono::microseconds;
using std::chrono::nanoseconds;

int64_t nanoseconds_at(Clock::time_point point) {
    return duration_cast<nanoseconds>(point.time_since_epoch()).count();
}
}

int64_t mnm_ai_energy_poll_until(void) {
    // The guest may publish another layer in the same planning slice.
    return nanoseconds_at(Clock::now() + microseconds(120));
}

void mnm_ai_energy_wait(int64_t until) {
    if (until == 0 || nanoseconds_at(Clock::now()) >= until)
        std::this_thread::sleep_for(microseconds(20));
}
