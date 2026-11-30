#pragma once

#include <cstdint>

namespace fg {
enum class OtaRestartCommand : uint32_t { Finalized = 1, Cancel = 2, ResponseSent = 3 };
void ota_restart_task(void*);
}
