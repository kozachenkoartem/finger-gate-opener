#pragma once

#include <cstdint>

namespace fg {
// Проектные коды независимы от общего каталога и стабильны во flash.
enum class GateEvent : uint16_t {
    Access = 0x8001,
    Enrollment = 0x8002,
    User = 0x8003,
    Gate = 0x8004,
    Door = 0x8005,
    GatePulse = 0x8006,
};
}
