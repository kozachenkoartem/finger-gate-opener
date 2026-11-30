#pragma once

#include "device_ota/boot_health.hpp"

namespace fg {
using OtaHealthDecision = device_ota::OtaHealthDecision;

class OtaBootHealth : public device_ota::OtaBootHealth {
public:
    static constexpr uint32_t kStorage = 1U << 0;
    static constexpr uint32_t kAudit = 1U << 1;
    static constexpr uint32_t kGate = 1U << 2;
    static constexpr uint32_t kNetwork = 1U << 3;
    static constexpr uint32_t kAdmin = 1U << 4;
    static constexpr uint32_t kRequired = kStorage | kAudit | kGate | kNetwork | kAdmin;
    static constexpr uint64_t kDeadlineMs = 60000;

    explicit OtaBootHealth(uint64_t started_ms) : device_ota::OtaBootHealth(started_ms, kRequired, kDeadlineMs) {}
};
}
