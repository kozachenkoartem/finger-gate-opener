#include "ota_boot_health.hpp"

namespace fg {

OtaHealthDecision OtaBootHealth::evaluate(uint64_t now_ms) const
{
    if (failed_ || now_ms < started_ms_ || now_ms - started_ms_ >= kDeadlineMs) return OtaHealthDecision::Reject;
    if ((ready_ & kRequired) == kRequired) return OtaHealthDecision::Confirm;
    return OtaHealthDecision::Wait;
}

}
