#pragma once

#include <cstdint>

namespace fg {

bool ota_boot_guard_start();
void ota_boot_guard_ready(uint32_t flags);
void ota_boot_guard_fail();
bool ota_boot_guard_pending();
bool ota_boot_guard_baseline_ready();
void ota_boot_guard_baseline_confirmed();

}
