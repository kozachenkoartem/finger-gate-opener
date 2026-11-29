#pragma once

#include <cstdint>

namespace fg {

constexpr uint32_t kDefaultGatePulseMs = 150;
constexpr uint32_t kMinGatePulseMs = 50;
constexpr uint32_t kMaxGatePulseMs = 1000;

constexpr bool valid_gate_pulse_ms(uint32_t milliseconds)
{
    return milliseconds >= kMinGatePulseMs && milliseconds <= kMaxGatePulseMs;
}

}
