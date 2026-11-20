#pragma once

#include <cstdint>

#include "esp_err.h"

enum gpio_num_t { GPIO_NUM_8 = 8, GPIO_NUM_10 = 10 };
enum gpio_mode_t { GPIO_MODE_OUTPUT };

struct gpio_config_t {
    uint64_t pin_bit_mask = 0;
    gpio_mode_t mode = GPIO_MODE_OUTPUT;
};

esp_err_t gpio_set_level(gpio_num_t gpio, uint32_t level);
esp_err_t gpio_config(const gpio_config_t* config);
