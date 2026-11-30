#include "ota_restart_coordinator.hpp"
#include "ota_restart_safety.hpp"
#include <cstdint>
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace fg {
namespace {
constexpr TickType_t kOtaRestartBound = pdMS_TO_TICKS(30000);
constexpr TickType_t kResponseDrainPeriod = pdMS_TO_TICKS(1000);
}

void ota_restart_task(void*)
{
    uint32_t command = 0;
    for (;;) {
        if (xTaskNotifyWait(0, UINT32_MAX, &command, portMAX_DELAY) != pdTRUE) continue;
        if (command == static_cast<uint32_t>(OtaRestartCommand::Finalized) ||
            command == static_cast<uint32_t>(OtaRestartCommand::Cancel) ||
            command == static_cast<uint32_t>(OtaRestartCommand::ResponseSent)) break;
    }
    if (command == static_cast<uint32_t>(OtaRestartCommand::Cancel)) {
        vTaskDelete(nullptr);
        return;
    }
    bool response_finished = command == static_cast<uint32_t>(OtaRestartCommand::ResponseSent);
    if (command == static_cast<uint32_t>(OtaRestartCommand::Finalized)) {
        response_finished = xTaskNotifyWait(0, UINT32_MAX, &command, kOtaRestartBound) == pdTRUE &&
            command == static_cast<uint32_t>(OtaRestartCommand::ResponseSent);
    }
    if (response_finished) vTaskDelay(kResponseDrainPeriod);
    ota_prepare_safe_restart_until_ready();
    esp_restart();
}
}
