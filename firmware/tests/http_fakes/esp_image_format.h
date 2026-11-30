#pragma once
#include "esp_ota_ops.h"
struct esp_partition_pos_t { uint32_t offset; uint32_t size; };
struct esp_image_metadata_t { uint32_t image_len; };
constexpr int ESP_IMAGE_VERIFY = 0;
esp_err_t esp_image_verify(int, const esp_partition_pos_t*, esp_image_metadata_t*);
