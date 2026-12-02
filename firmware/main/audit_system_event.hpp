#pragma once

#include "audit_store.hpp"
#include "event_journal/events.hpp"

namespace fg {
inline AuditRecord system_audit_event(event_journal::CommonEvent code, uint16_t reason, uint64_t elapsed_ms)
{
    AuditRecord event;
    event.type = AuditType::System;
    event.result = AuditResultCode::Accepted;
    event.source = AuditSource::Device;
    event.event_code = static_cast<uint16_t>(code);
    event.reason_code = reason;
    event.elapsed_ms = elapsed_ms;
    return event;
}
}
