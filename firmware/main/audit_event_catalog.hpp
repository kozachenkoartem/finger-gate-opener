#pragma once

#include "audit_store.hpp"
#include "event_journal/events.hpp"
#include "gate_event_catalog.hpp"

namespace fg {
inline uint16_t audit_event_code(const AuditRecord& event)
{
    if (event.event_code) return event.event_code;
    using event_journal::CommonEvent;
    if (event.ota && event.type == AuditType::System) {
        if (event.source == AuditSource::Admin && event.result == AuditResultCode::Accepted)
            return static_cast<uint16_t>(CommonEvent::OtaPrepared);
        if (event.source == AuditSource::Admin && event.result == AuditResultCode::Failed)
            return static_cast<uint16_t>(CommonEvent::OtaFailed);
        if (event.source == AuditSource::Device && event.result == AuditResultCode::Accepted)
            return static_cast<uint16_t>(CommonEvent::OtaConfirmed);
        if (event.source == AuditSource::Device && event.result == AuditResultCode::Failed)
            return static_cast<uint16_t>(CommonEvent::OtaRecoveryUnconfirmed);
    }
    switch (event.type) {
    case AuditType::Authentication: return static_cast<uint16_t>(CommonEvent::Authentication);
    case AuditType::Network: return static_cast<uint16_t>(CommonEvent::Network);
    case AuditType::System: return static_cast<uint16_t>(CommonEvent::System);
    case AuditType::Access: return static_cast<uint16_t>(GateEvent::Access);
    case AuditType::Enrollment: return static_cast<uint16_t>(GateEvent::Enrollment);
    case AuditType::User: return static_cast<uint16_t>(GateEvent::User);
    case AuditType::Gate: return static_cast<uint16_t>(GateEvent::Gate);
    case AuditType::Door: return static_cast<uint16_t>(GateEvent::Door);
    case AuditType::GatePulse: return static_cast<uint16_t>(GateEvent::GatePulse);
    }
    return static_cast<uint16_t>(CommonEvent::Unknown);
}
}
