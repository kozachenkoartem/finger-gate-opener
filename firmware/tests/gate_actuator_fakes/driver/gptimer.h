#pragma once

#include <cstdint>

#include "esp_err.h"

struct gptimer_t;
using gptimer_handle_t = gptimer_t*;

enum gptimer_clock_source_t { GPTIMER_CLK_SRC_DEFAULT };
enum gptimer_count_direction_t { GPTIMER_COUNT_UP };

struct gptimer_config_t {
    gptimer_clock_source_t clk_src = GPTIMER_CLK_SRC_DEFAULT;
    gptimer_count_direction_t direction = GPTIMER_COUNT_UP;
    uint32_t resolution_hz = 0;
    int intr_priority = 0;
};

struct gptimer_alarm_event_data_t {};
using gptimer_alarm_cb_t = bool (*)(gptimer_handle_t, const gptimer_alarm_event_data_t*, void*);
struct gptimer_event_callbacks_t { gptimer_alarm_cb_t on_alarm = nullptr; };
struct gptimer_alarm_config_t { uint64_t alarm_count = 0; };

esp_err_t gptimer_new_timer(const gptimer_config_t* config, gptimer_handle_t* timer);
esp_err_t gptimer_register_event_callbacks(gptimer_handle_t timer, const gptimer_event_callbacks_t* callbacks, void* context);
esp_err_t gptimer_enable(gptimer_handle_t timer);
esp_err_t gptimer_start(gptimer_handle_t timer);
esp_err_t gptimer_get_raw_count(gptimer_handle_t timer, uint64_t* count);
esp_err_t gptimer_set_alarm_action(gptimer_handle_t timer, const gptimer_alarm_config_t* config);
