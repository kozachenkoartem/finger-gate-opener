#include "time_service.hpp"

#ifdef ESP_PLATFORM
#include "device_time/sntp.hpp"
#endif

namespace fg {
device_time::TimeState& TimeService::state() const
{
#ifdef ESP_PLATFORM
    return device_time::SntpService::instance().state();
#else
    return state_;
#endif
}

bool TimeService::start(const std::string& server)
{
#ifdef ESP_PLATFORM
    return device_time::SntpService::instance().start(server.c_str());
#else
    state().mark_setup_failed();
    return false;
#endif
}

TimeSnapshot TimeService::snapshot() const
{
#ifdef ESP_PLATFORM
    return device_time::SntpService::instance().snapshot();
#else
    return clock_ ? state().snapshot(*clock_) : TimeSnapshot{};
#endif
}

TimeSnapshot TimeService::snapshot_at(uint64_t elapsed_ms, int64_t utc_ms) const
{
    return state().snapshot_at(elapsed_ms, utc_ms);
}

void TimeService::mark_synchronized_at(uint64_t elapsed_ms, int64_t)
{
    state().mark_synchronized_at(elapsed_ms);
}

void TimeService::mark_setup_failed() { state().mark_setup_failed(); }
bool TimeService::available() const { return state().available(); }

std::string TimeService::status_json() const
{
    const auto value = snapshot();
    return "{\"available\":" + std::string(available() ? "true" : "false") +
        ",\"synchronized\":" + std::string(value.timestamp_ms ? "true" : "false") +
        ",\"last_sync_age_ms\":" + (value.last_sync_age_ms ? std::to_string(*value.last_sync_age_ms) : "null") + "}";
}
}
