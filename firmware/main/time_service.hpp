#pragma once

#include "device_time/time.hpp"
#include <string>

namespace fg {

using TimeSnapshot = device_time::Snapshot;

class TimeService {
public:
    TimeService() = default;
#ifndef ESP_PLATFORM
    explicit TimeService(const device_time::Clock& clock) : clock_(&clock) {}
#endif
    bool start();
    TimeSnapshot snapshot() const;
    TimeSnapshot snapshot_at(uint64_t elapsed_ms, int64_t utc_ms) const;
    void mark_synchronized_at(uint64_t elapsed_ms, int64_t utc_ms);
    void mark_setup_failed();
    bool available() const;
    std::string status_json() const;

private:
    device_time::TimeState& state() const;
#ifndef ESP_PLATFORM
    mutable device_time::TimeState state_;
    const device_time::Clock* clock_ = nullptr;
#endif
};

}
