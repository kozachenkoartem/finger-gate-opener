#pragma once

namespace fg {
class FingerprintTask;
void ota_restart_bind_gate(FingerprintTask* task);
bool ota_prepare_safe_restart();
void ota_prepare_safe_restart_until_ready();
}
