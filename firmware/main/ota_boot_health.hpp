#pragma once

#include <cstdint>

namespace fg {

enum class OtaHealthDecision { Wait, Confirm, Reject };

class OtaBootHealth {
public:
    static constexpr uint32_t kStorage = 1U << 0;
    static constexpr uint32_t kAudit = 1U << 1;
    static constexpr uint32_t kGate = 1U << 2;
    static constexpr uint32_t kNetwork = 1U << 3;
    static constexpr uint32_t kAdmin = 1U << 4;
    static constexpr uint32_t kRequired = kStorage | kAudit | kGate | kNetwork | kAdmin;
    static constexpr uint64_t kDeadlineMs = 60000;

    explicit OtaBootHealth(uint64_t started_ms) : started_ms_(started_ms) {}
    void ready(uint32_t flags) { ready_ |= flags; }
    void fail() { failed_ = true; }
    OtaHealthDecision evaluate(uint64_t now_ms) const;

private:
    uint64_t started_ms_;
    uint32_t ready_ = 0;
    bool failed_ = false;
};

}
