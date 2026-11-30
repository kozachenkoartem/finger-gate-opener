#include "gate_actuator.hpp"
#include "driver/gpio.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct FakeTimer {
    gptimer_alarm_cb_t callback = nullptr;
    void* context = nullptr;
    uint64_t count = 100;
    uint64_t alarm_count = 0;
};

struct FakeHardware {
    esp_err_t gpio_set_result = ESP_OK;
    esp_err_t gpio_config_result = ESP_OK;
    esp_err_t timer_new_result = ESP_OK;
    esp_err_t timer_register_result = ESP_OK;
    esp_err_t timer_enable_result = ESP_OK;
    esp_err_t timer_start_result = ESP_OK;
    esp_err_t timer_count_result = ESP_OK;
    esp_err_t timer_alarm_result = ESP_OK;
    uint64_t now_us = 0;
    FakeTimer timer;
    std::vector<std::string> calls;
    uint32_t led_level = 0;
    uint32_t relay_level = 1;
} hardware;

void reset()
{
    hardware = {};
}

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void require_inactive(const char* message)
{
    require(hardware.led_level == 1 && hardware.relay_level == 0, message);
}

void fire_alarm()
{
    require(hardware.timer.callback != nullptr, "timer alarm callback registered");
    hardware.timer.callback(reinterpret_cast<gptimer_handle_t>(&hardware.timer), nullptr, hardware.timer.context);
}

void test_safe_output_configuration_sets_levels_before_output_mode()
{
    reset();
    require(fg::GateActuator::establish_safe_outputs() == ESP_OK, "safe output setup succeeds");
    require(hardware.calls.size() == 3, "safe setup writes both levels then configures output");
    require(hardware.calls[0] == "level:8:1" && hardware.calls[1] == "level:10:0" && hardware.calls[2] == "config",
            "safe levels precede GPIO output configuration");
    require_inactive("safe output setup leaves outputs inactive");
}

void test_initialization_failures_leave_outputs_inactive()
{
    const std::vector<esp_err_t FakeHardware::*> failures = {
        &FakeHardware::gpio_config_result, &FakeHardware::timer_new_result, &FakeHardware::timer_register_result,
        &FakeHardware::timer_enable_result, &FakeHardware::timer_start_result};
    for (const auto failure : failures) {
        reset();
        hardware.*failure = ESP_FAIL;
        fg::GateActuator actuator;
        require(actuator.initialize() == ESP_FAIL, "initialization propagates hardware failure");
        require(!actuator.pulse().accepted, "uninitialized actuator rejects pulse");
        require_inactive("initialization failure leaves outputs inactive");
    }
}

void test_pulse_failures_leave_outputs_inactive()
{
    const std::vector<esp_err_t FakeHardware::*> failures = {
        &FakeHardware::timer_count_result, &FakeHardware::timer_alarm_result};
    for (const auto failure : failures) {
        reset();
        fg::GateActuator actuator;
        require(actuator.initialize() == ESP_OK, "actuator initializes before pulse failure");
        hardware.*failure = ESP_FAIL;
        require(!actuator.pulse().accepted, "timer pulse failure rejects pulse");
        require_inactive("timer pulse failure leaves outputs inactive");
    }
}

void test_timer_callback_completes_configured_pulse()
{
    reset();
    fg::GateActuator actuator;
    require(actuator.initialize() == ESP_OK, "actuator initializes");
    hardware.now_us = 100000;
    const fg::PulseResult pulse = actuator.pulse();
    require(pulse.accepted && pulse.started_ms == 100, "pulse returns its start timestamp");
    require(hardware.timer.alarm_count == 150100, "timer arms the default 150 ms after current count");
    require(hardware.led_level == 0 && hardware.relay_level == 1, "pulse activates LED and relay together");
    hardware.now_us += 149000;
    require(hardware.led_level == 0 && hardware.relay_level == 1, "outputs remain active before configured duration");
    hardware.now_us += 1000;
    fire_alarm();
    require_inactive("alarm callback deactivates outputs at 150 ms");
    require(actuator.pulse().accepted, "completed pulse allows a subsequent pulse");
}

void test_pulse_duration_bounds_and_active_snapshot()
{
    reset();
    fg::GateActuator actuator;
    require(!actuator.set_pulse_ms(49) && !actuator.set_pulse_ms(1001), "out-of-range pulse durations rejected");
    require(actuator.set_pulse_ms(50) && actuator.initialize() == ESP_OK, "minimum pulse duration accepted");
    require(actuator.set_pulse_ms(1000), "maximum pulse duration accepted");
    require(actuator.pulse().accepted && hardware.timer.alarm_count == 1000100, "configured duration sets timer ticks");
    require(actuator.set_pulse_ms(50), "pulse update accepted while output is active");
    require(hardware.timer.alarm_count == 1000100, "active pulse retains its original duration");
    fire_alarm();
    require_inactive("completion leaves outputs inactive after an active update");
    require(actuator.pulse().accepted && hardware.timer.alarm_count == 50100, "updated duration applies to the next pulse");
}

void test_restart_inhibition_preserves_active_pulse_and_blocks_new_ones()
{
    reset();
    fg::GateActuator actuator;
    require(actuator.initialize() == ESP_OK && actuator.pulse().accepted, "active pulse starts");
    actuator.inhibit(true);
    require(actuator.active(), "inhibition does not interrupt the active pulse");
    require(!actuator.pulse().accepted, "inhibited gate rejects new pulse");
    fire_alarm();
    require(!actuator.active() && !actuator.pulse().accepted, "gate remains inhibited after alarm");
    require(actuator.force_inactive(), "restart forces inactive levels");
    require_inactive("restart leaves GPIO levels inactive");
    actuator.inhibit(false);
    require(actuator.pulse().accepted, "failed update can re-enable gate");
}

}

esp_err_t gpio_set_level(gpio_num_t gpio, uint32_t level)
{
    hardware.calls.push_back("level:" + std::to_string(static_cast<int>(gpio)) + ":" + std::to_string(level));
    if (gpio == GPIO_NUM_8) hardware.led_level = level;
    if (gpio == GPIO_NUM_10) hardware.relay_level = level;
    return hardware.gpio_set_result;
}

esp_err_t gpio_config(const gpio_config_t*)
{
    hardware.calls.push_back("config");
    return hardware.gpio_config_result;
}

esp_err_t gptimer_new_timer(const gptimer_config_t*, gptimer_handle_t* timer)
{
    if (hardware.timer_new_result == ESP_OK) *timer = reinterpret_cast<gptimer_handle_t>(&hardware.timer);
    return hardware.timer_new_result;
}

esp_err_t gptimer_register_event_callbacks(gptimer_handle_t, const gptimer_event_callbacks_t* callbacks, void* context)
{
    hardware.timer.callback = callbacks->on_alarm;
    hardware.timer.context = context;
    return hardware.timer_register_result;
}

esp_err_t gptimer_enable(gptimer_handle_t) { return hardware.timer_enable_result; }
esp_err_t gptimer_start(gptimer_handle_t) { return hardware.timer_start_result; }
esp_err_t gptimer_get_raw_count(gptimer_handle_t, uint64_t* count)
{
    *count = hardware.timer.count;
    return hardware.timer_count_result;
}

esp_err_t gptimer_set_alarm_action(gptimer_handle_t, const gptimer_alarm_config_t* config)
{
    hardware.timer.alarm_count = config->alarm_count;
    return hardware.timer_alarm_result;
}

int64_t esp_timer_get_time() { return static_cast<int64_t>(hardware.now_us); }

int main()
{
    test_safe_output_configuration_sets_levels_before_output_mode();
    test_initialization_failures_leave_outputs_inactive();
    test_pulse_failures_leave_outputs_inactive();
    test_timer_callback_completes_configured_pulse();
    test_pulse_duration_bounds_and_active_snapshot();
    test_restart_inhibition_preserves_active_pulse_and_blocks_new_ones();
    return EXIT_SUCCESS;
}
