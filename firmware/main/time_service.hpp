#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

namespace fg {

struct TimeSnapshot {
    uint64_t elapsed_ms = 0;
    std::optional<int64_t> timestamp_ms;
    std::optional<uint64_t> last_sync_age_ms;
};

class TimeService {
public:
    static constexpr char kDefaultSntpServer[] = "pool.ntp.org";

    bool start();
    TimeSnapshot snapshot() const;
    TimeSnapshot snapshot_at(uint64_t elapsed_ms, int64_t utc_ms) const;
    void mark_synchronized_at(uint64_t elapsed_ms, int64_t utc_ms);
    void mark_setup_failed();
    bool available() const;
    std::string status_json() const;

private:
    mutable std::mutex mutex_;
    bool available_ = false;
    bool synchronized_ = false;
    uint64_t last_sync_elapsed_ms_ = 0;
};

}
