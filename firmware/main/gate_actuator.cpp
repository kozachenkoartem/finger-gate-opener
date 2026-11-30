#include "gate_actuator.hpp"

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_timer.h"

#if !CONFIG_GPTIMER_ISR_CACHE_SAFE || !CONFIG_GPIO_CTRL_FUNC_IN_IRAM || !CONFIG_GPTIMER_CTRL_FUNC_IN_IRAM
#error "Gate pulse requires cache-safe GPTimer and IRAM GPIO control"
#endif

namespace fg {
namespace {
constexpr gpio_num_t kGateLed = GPIO_NUM_8;
constexpr gpio_num_t kGateRelay = GPIO_NUM_10;
constexpr uint32_t kLedInactiveLevel = 1;
constexpr uint32_t kLedActiveLevel = 0;
constexpr uint32_t kRelayInactiveLevel = 0;
constexpr uint32_t kRelayActiveLevel = 1;
constexpr uint32_t kTimerHz = 1000000;
constexpr char kLogTag[] = "gate_led";

esp_err_t set_inactive_levels()
{
    const esp_err_t led = gpio_set_level(kGateLed, kLedInactiveLevel);
    const esp_err_t relay = gpio_set_level(kGateRelay, kRelayInactiveLevel);
    return led != ESP_OK ? led : relay;
}

esp_err_t set_active_levels()
{
    const esp_err_t led = gpio_set_level(kGateLed, kLedActiveLevel);
    const esp_err_t relay = gpio_set_level(kGateRelay, kRelayActiveLevel);
    return led != ESP_OK ? led : relay;
}
}

esp_err_t GateActuator::establish_safe_outputs()
{
    // Неактивные уровни задаются до перевода выводов в режим выхода.
    const esp_err_t levels = set_inactive_levels();
    gpio_config_t gpio = {};
    gpio.pin_bit_mask = (1ULL << kGateLed) | (1ULL << kGateRelay);
    gpio.mode = GPIO_MODE_OUTPUT;
    const esp_err_t configuration = gpio_config(&gpio);
    if (levels != ESP_OK || configuration != ESP_OK) {
        set_inactive_levels();
        return levels != ESP_OK ? levels : configuration;
    }
    return ESP_OK;
}

esp_err_t GateActuator::initialize()
{
    ESP_RETURN_ON_ERROR(establish_safe_outputs(), kLogTag, "safe output initialization failed");
    gptimer_config_t config = {};
    config.clk_src = GPTIMER_CLK_SRC_DEFAULT;
    config.direction = GPTIMER_COUNT_UP;
    config.resolution_hz = kTimerHz;
    config.intr_priority = 3;
    ESP_RETURN_ON_ERROR(gptimer_new_timer(&config, &timer_), kLogTag, "hardware timer failed");
    const gptimer_event_callbacks_t callbacks = {.on_alarm = alarm};
    ESP_RETURN_ON_ERROR(gptimer_register_event_callbacks(timer_, &callbacks, this), kLogTag, "timer callback failed");
    ESP_RETURN_ON_ERROR(gptimer_enable(timer_), kLogTag, "timer enable failed");
    ESP_RETURN_ON_ERROR(gptimer_start(timer_), kLogTag, "timer start failed");
    ready_ = true;
    return ESP_OK;
}

bool GateActuator::set_pulse_ms(uint32_t milliseconds)
{
    if (!valid_gate_pulse_ms(milliseconds)) return false;
    portENTER_CRITICAL(&pulse_mux_);
    pulse_ms_ = milliseconds;
    portEXIT_CRITICAL(&pulse_mux_);
    return true;
}

void GateActuator::inhibit(bool value)
{
    portENTER_CRITICAL(&pulse_mux_);
    inhibited_ = value;
    portEXIT_CRITICAL(&pulse_mux_);
}

bool GateActuator::active()
{
    portENTER_CRITICAL(&pulse_mux_);
    const bool value = active_;
    portEXIT_CRITICAL(&pulse_mux_);
    return value;
}

bool GateActuator::force_inactive()
{
    portENTER_CRITICAL(&pulse_mux_);
    const auto result = set_inactive_levels();
    if (result == ESP_OK) active_ = false;
    portEXIT_CRITICAL(&pulse_mux_);
    return result == ESP_OK;
}

bool IRAM_ATTR GateActuator::alarm(gptimer_handle_t, const gptimer_alarm_event_data_t*, void* context)
{
    auto* gate = static_cast<GateActuator*>(context);
    portENTER_CRITICAL_ISR(&gate->pulse_mux_);
    gpio_set_level(kGateLed, kLedInactiveLevel);
    gpio_set_level(kGateRelay, kRelayInactiveLevel);
    gate->active_ = false;
    portEXIT_CRITICAL_ISR(&gate->pulse_mux_);
    return false;
}

PulseResult GateActuator::pulse()
{
    if (!ready_) return {};
    // Нельзя допустить вытеснение между постановкой alarm и включением выхода.
    portENTER_CRITICAL(&pulse_mux_);
    if (active_ || inhibited_) { portEXIT_CRITICAL(&pulse_mux_); return {}; }
    active_ = true;
    const uint32_t pulse_ms = pulse_ms_;
    const uint64_t pulse_ticks = static_cast<uint64_t>(pulse_ms) * (kTimerHz / 1000);
    uint64_t count = 0;
    gptimer_alarm_config_t alarm_config = {};
    esp_err_t result = gptimer_get_raw_count(timer_, &count);
    alarm_config.alarm_count = count + pulse_ticks;
    if (result == ESP_OK) result = gptimer_set_alarm_action(timer_, &alarm_config);
    if (result != ESP_OK) {
        set_inactive_levels();
        active_ = false;
        portEXIT_CRITICAL(&pulse_mux_);
        return {};
    }
    const uint64_t started_ms = esp_timer_get_time() / 1000;
    if (set_active_levels() != ESP_OK) {
        set_inactive_levels();
        active_ = false;
        portEXIT_CRITICAL(&pulse_mux_);
        return {};
    }
    portEXIT_CRITICAL(&pulse_mux_);
    ESP_LOGI(kLogTag, "Access pulse: GPIO8 LED and GPIO10 relay active for %lu ms", static_cast<unsigned long>(pulse_ms));
    return {true, started_ms};
}
}
