#pragma once

#define ESP_RETURN_ON_ERROR(expression, tag, message) do { const esp_err_t result = (expression); if (result != ESP_OK) return result; } while (false)
#define ESP_LOGI(tag, format, ...)
