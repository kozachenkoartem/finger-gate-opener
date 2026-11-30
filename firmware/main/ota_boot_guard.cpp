#include "ota_boot_guard.hpp"
#include "ota_boot_health.hpp"
#include "ota_restart_safety.hpp"
#include "device_ota/boot_guard_esp.hpp"

namespace fg {
namespace {
bool prepare_restart(void*) { return ota_prepare_safe_restart(); }
device_ota::EspBootGuard guard(OtaBootHealth::kRequired, OtaBootHealth::kDeadlineMs, prepare_restart, nullptr);
}

bool ota_boot_guard_start() { return guard.start(); }
void ota_boot_guard_ready(uint32_t flags) { guard.ready(flags); }
void ota_boot_guard_fail() { guard.fail(); }
bool ota_boot_guard_pending() { return guard.pending(); }
bool ota_boot_guard_baseline_ready() { return guard.baseline_ready(); }
void ota_boot_guard_baseline_confirmed() { guard.baseline_confirmed(); }
}
