#include "time_service.hpp"

#include <sys/time.h>

#ifdef ESP_PLATFORM
#include <atomic>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#endif

namespace fg {
namespace {

#ifdef ESP_PLATFORM
constexpr char kLogTag[] = "time_service";
std::atomic<TimeService*> g_time_service{nullptr};

uint64_t elapsed_now_ms()
{
    return static_cast<uint64_t>(esp_timer_get_time() / 1000);
}

int64_t utc_now_ms()
{
    timeval value{};
    gettimeofday(&value, nullptr);
    return static_cast<int64_t>(value.tv_sec) * 1000 + value.tv_usec / 1000;
}

void sync_callback(timeval* value)
{
    TimeService* const service = g_time_service.load(std::memory_order_acquire);
    if (service && value)
        service->mark_synchronized_at(elapsed_now_ms(), static_cast<int64_t>(value->tv_sec) * 1000 + value->tv_usec / 1000);
}
#endif

}

bool TimeService::start()
{
#ifdef ESP_PLATFORM
    g_time_service.store(this, std::memory_order_release);
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(kDefaultSntpServer);
    config.wait_for_sync = false;
    config.sync_cb = sync_callback;
    if (esp_netif_sntp_init(&config) != ESP_OK) {
        ESP_LOGE(kLogTag, "SNTP initialization failed");
        mark_setup_failed();
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    available_ = true;
    return true;
#else
    mark_setup_failed();
    return false;
#endif
}

TimeSnapshot TimeService::snapshot() const
{
#ifdef ESP_PLATFORM
    const uint64_t elapsed_ms = elapsed_now_ms();
    std::lock_guard<std::mutex> lock(mutex_);
    TimeSnapshot result;
    result.elapsed_ms = elapsed_ms;
    if (!synchronized_) return result;
    result.timestamp_ms = utc_now_ms();
    result.last_sync_age_ms = elapsed_ms >= last_sync_elapsed_ms_ ? elapsed_ms - last_sync_elapsed_ms_ : 0;
    return result;
#else
    return {};
#endif
}

TimeSnapshot TimeService::snapshot_at(uint64_t elapsed_ms, int64_t utc_ms) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    TimeSnapshot result;
    result.elapsed_ms = elapsed_ms;
    if (!synchronized_) return result;
    result.timestamp_ms = utc_ms;
    result.last_sync_age_ms = elapsed_ms >= last_sync_elapsed_ms_ ? elapsed_ms - last_sync_elapsed_ms_ : 0;
    return result;
}

void TimeService::mark_synchronized_at(uint64_t elapsed_ms, int64_t)
{
    std::lock_guard<std::mutex> lock(mutex_);
    available_ = true;
    synchronized_ = true;
    last_sync_elapsed_ms_ = elapsed_ms;
}

void TimeService::mark_setup_failed()
{
    std::lock_guard<std::mutex> lock(mutex_);
    available_ = false;
}

bool TimeService::available() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return available_;
}

std::string TimeService::status_json() const
{
#ifdef ESP_PLATFORM
    const TimeSnapshot value = snapshot();
#else
    const TimeSnapshot value{};
#endif
    return "{\"available\":" + std::string(available() ? "true" : "false") +
        ",\"synchronized\":" + std::string(value.timestamp_ms ? "true" : "false") +
        ",\"last_sync_age_ms\":" + (value.last_sync_age_ms ? std::to_string(*value.last_sync_age_ms) : "null") + "}";
}

}
