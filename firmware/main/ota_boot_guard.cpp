#include "ota_boot_guard.hpp"
#include "ota_boot_health.hpp"
#include "ota_restart_safety.hpp"

#include <atomic>
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace fg {
namespace {
constexpr char kLogTag[] = "ota_boot";
constexpr uint32_t kGuardStack = 4096;
constexpr TickType_t kGuardPeriod = pdMS_TO_TICKS(500);
std::atomic<uint32_t> ready_flags{0};
std::atomic<bool> failed{false};
std::atomic<bool> pending{false};
esp_task_wdt_user_handle_t guard_user = nullptr;

void reject_pending()
{
    ESP_LOGE(kLogTag, "Pending image failed startup validation");
    if (esp_ota_check_rollback_is_possible()) {
        if (!ota_prepare_safe_restart()) ESP_LOGE(kLogTag, "Unable to force gate inactive before rollback");
        esp_ota_mark_app_invalid_rollback_and_reboot();
        esp_restart();
    }
    ESP_LOGE(kLogTag, "No rollback image is available; image remains unconfirmed");
}

void guard_task(void*)
{
    OtaBootHealth health(static_cast<uint64_t>(esp_timer_get_time() / 1000));
    for (;;) {
        health.ready(ready_flags.load());
        if (failed.load()) health.fail();
        const auto decision = health.evaluate(static_cast<uint64_t>(esp_timer_get_time() / 1000));
        if (decision == OtaHealthDecision::Confirm) {
            if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
                pending.store(false);
                ESP_LOGI(kLogTag, "Pending image confirmed");
                break;
            }
            reject_pending();
            break;
        }
        if (decision == OtaHealthDecision::Reject) {
            reject_pending();
            break;
        }
        if (esp_task_wdt_reset_user(guard_user) != ESP_OK) {
            reject_pending();
            break;
        }
        vTaskDelay(kGuardPeriod);
    }
    esp_task_wdt_delete_user(guard_user);
    guard_user = nullptr;
    esp_task_wdt_config_t original = {};
    original.timeout_ms = CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000;
#ifdef CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0
    original.idle_core_mask = 1;
#endif
#ifdef CONFIG_ESP_TASK_WDT_PANIC
    original.trigger_panic = true;
#endif
    esp_task_wdt_reconfigure(&original);
    vTaskDelete(nullptr);
}
}

bool ota_boot_guard_start()
{
    const auto* running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (!running || esp_ota_get_state_partition(running, &state) != ESP_OK || state != ESP_OTA_IMG_PENDING_VERIFY)
        return true;
    pending.store(true);
    if (!esp_ota_check_rollback_is_possible()) {
        ESP_LOGE(kLogTag, "Pending image has no rollback target; leaving it unconfirmed");
        return false;
    }
    esp_task_wdt_config_t config = {};
    config.timeout_ms = CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000;
    config.idle_core_mask = 1;
    config.trigger_panic = true;
    if (esp_task_wdt_reconfigure(&config) != ESP_OK ||
        esp_task_wdt_add_user("ota_boot_guard", &guard_user) != ESP_OK ||
        xTaskCreate(guard_task, "ota_boot_guard", kGuardStack, nullptr, 4, nullptr) != pdPASS) {
        reject_pending();
        return false;
    }
    return true;
}

void ota_boot_guard_ready(uint32_t flags) { ready_flags.fetch_or(flags); }
void ota_boot_guard_fail() { failed.store(true); }
bool ota_boot_guard_pending() { return pending.load(); }
bool ota_boot_guard_baseline_ready()
{
    return !pending.load() && !failed.load() && (ready_flags.load() & OtaBootHealth::kRequired) == OtaBootHealth::kRequired;
}

}
