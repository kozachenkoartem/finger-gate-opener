#pragma once
#include "esp_err.h"
#define ESP_RETURN_ON_ERROR(expr, tag, message) do { const auto err = (expr); if (err != ESP_OK) return err; } while (false)
