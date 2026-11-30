#pragma once

#include "driver/gptimer.h"
#include "freertos/FreeRTOS.h"
#include "fingerprint_controller.hpp"
#include "gate_pulse.hpp"

namespace fg {
class GateActuator final : public FingerprintGate {
public:
    static esp_err_t establish_safe_outputs();
    esp_err_t initialize();
    bool set_pulse_ms(uint32_t milliseconds);
    PulseResult pulse() override;
    void inhibit(bool value);
    bool active();
    bool force_inactive();

private:
    static bool alarm(gptimer_handle_t, const gptimer_alarm_event_data_t*, void*);
    gptimer_handle_t timer_ = nullptr;
    bool active_ = false;
    bool inhibited_ = false;
    bool ready_ = false;
    uint32_t pulse_ms_ = kDefaultGatePulseMs;
    portMUX_TYPE pulse_mux_ = portMUX_INITIALIZER_UNLOCKED;
};
}
