#pragma once
#include <cstdint>
using TickType_t = uint32_t;
using UBaseType_t = unsigned;
using portMUX_TYPE = int;
constexpr int pdTRUE = 1, pdFALSE = 0, pdPASS = 1;
constexpr TickType_t portMAX_DELAY = ~TickType_t{0};
#define portMUX_INITIALIZER_UNLOCKED 0
#define pdMS_TO_TICKS(value) (value)
