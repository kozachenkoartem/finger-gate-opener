#pragma once
#include "esp_err.h"
#include <cstdint>
inline constexpr int ESP_MAC_WIFI_SOFTAP = 1;
esp_err_t esp_read_mac(uint8_t* mac, int type);
