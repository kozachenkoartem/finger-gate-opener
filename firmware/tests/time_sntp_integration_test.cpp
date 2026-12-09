#include "time_service.hpp"
#include "esp_netif_sntp.h"
#include "esp_netif.h"

#include <cstdlib>
#include <sys/time.h>

namespace {
void require(bool value) { if (!value) std::abort(); }
int starts = 0;
int64_t now_us = 100000;
int64_t utc_ms = 1800000000000;
void (*callback)(timeval*) = nullptr;
}

int64_t esp_timer_get_time() { return now_us; }
extern "C" int __wrap_gettimeofday(timeval* value, void*) noexcept
{
    value->tv_sec = utc_ms / 1000;
    value->tv_usec = (utc_ms % 1000) * 1000;
    return 0;
}
bool esp_sntp_enabled() { return false; }
esp_err_t esp_netif_tcpip_exec(esp_netif_callback_fn fn, void* context) { return fn(context); }
void esp_netif_sntp_deinit() {}
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t* config)
{
    ++starts;
    callback = config->sync_cb;
    return ESP_OK;
}

int main()
{
    fg::TimeService time;
    require(time.status_json() == "{\"available\":false,\"synchronized\":false,\"last_sync_age_ms\":null}");
    require(time.start() && starts == 1);
    require(time.status_json() == "{\"available\":true,\"synchronized\":false,\"last_sync_age_ms\":null}");
    timeval value{1700000000, 0};
    require(callback != nullptr);
    callback(&value);
    require(time.status_json() == "{\"available\":true,\"synchronized\":true,\"last_sync_age_ms\":0}");
    require(time.snapshot().timestamp_ms == 1800000000000LL);
    now_us += 2000000;
    utc_ms = 1700000000000;
    require(time.status_json() == "{\"available\":true,\"synchronized\":true,\"last_sync_age_ms\":2000}");
    require(time.snapshot().timestamp_ms == 1700000000000LL);
    fg::TimeService second;
    require(second.start() && starts == 1 && second.snapshot().timestamp_ms.has_value());
}
