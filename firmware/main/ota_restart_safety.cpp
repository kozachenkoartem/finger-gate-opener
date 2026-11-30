#include "ota_restart_safety.hpp"
#include "fingerprint_task.hpp"
#include "gate_actuator.hpp"

#include <atomic>
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace fg {
namespace {
std::atomic<FingerprintTask*> gate{nullptr};
constexpr uint64_t kWaitMs = 1500;
constexpr TickType_t kRetryPeriod = pdMS_TO_TICKS(500);
constexpr char kLogTag[] = "ota_restart";
}

void ota_restart_bind_gate(FingerprintTask* task) { gate.store(task); }

bool ota_prepare_safe_restart()
{
    auto* owner = gate.load();
    if (!owner) return GateActuator::establish_safe_outputs() == ESP_OK;
    owner->inhibit_gate(true);
    const auto deadline = static_cast<uint64_t>(esp_timer_get_time() / 1000) + kWaitMs;
    while (owner->gate_active() && static_cast<uint64_t>(esp_timer_get_time() / 1000) < deadline)
        vTaskDelay(pdMS_TO_TICKS(10));
    return owner->force_gate_inactive();
}

void ota_prepare_safe_restart_until_ready()
{
    while (!ota_prepare_safe_restart()) {
        ESP_LOGE(kLogTag, "Failed to force gate outputs inactive; retrying");
        vTaskDelay(kRetryPeriod);
    }
}

}
