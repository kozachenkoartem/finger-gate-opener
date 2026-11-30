#include "ota_target_esp.hpp"
#include "event_journal/events.hpp"

namespace fg {
namespace {
event_journal::OtaReason audit_reason(device_ota::FailureReason reason)
{
    switch (reason) {
    case device_ota::FailureReason::Aborted: return event_journal::OtaReason::Aborted;
    case device_ota::FailureReason::BeginFailed: return event_journal::OtaReason::BeginFailed;
    case device_ota::FailureReason::WriteFailed: return event_journal::OtaReason::WriteFailed;
    case device_ota::FailureReason::FinalizeFailed: return event_journal::OtaReason::FinalizeFailed;
    case device_ota::FailureReason::SizeMismatch: return event_journal::OtaReason::SizeMismatch;
    case device_ota::FailureReason::JournalFailed: return event_journal::OtaReason::JournalFailed;
    case device_ota::FailureReason::AuditFailed: return event_journal::OtaReason::AuditFailed;
    }
    return event_journal::OtaReason::Aborted;
}
}

EspOtaTarget::EspOtaTarget(KeyValueStore& storage, AuditPublisher& audit)
    : journal_(storage), audit_(audit), target_(journal_.core(), *this) {}

bool EspOtaTarget::prepared(const device_ota::JournalEntry& entry, uint64_t now_ms)
{
    AuditRecord event;
    event.type = AuditType::System;
    event.result = AuditResultCode::Accepted;
    event.source = AuditSource::Admin;
    event.event_code = static_cast<uint16_t>(event_journal::CommonEvent::OtaPrepared);
    event.elapsed_ms = now_ms;
    event.ota = OtaAuditDetails{entry.attempt_id, entry.image_size, entry.sha256};
    return audit_.append_ota_once(event);
}

bool EspOtaTarget::failed(const device_ota::JournalEntry& entry, bool digest_complete,
                          device_ota::FailureReason reason, uint64_t now_ms)
{
    AuditRecord event;
    event.type = AuditType::System;
    event.result = AuditResultCode::Failed;
    event.source = AuditSource::Admin;
    event.event_code = static_cast<uint16_t>(event_journal::CommonEvent::OtaFailed);
    event.reason_code = static_cast<uint16_t>(audit_reason(reason));
    event.elapsed_ms = now_ms;
    event.ota = OtaAuditDetails{entry.attempt_id, entry.image_size, entry.sha256, digest_complete};
    return audit_.append_ota_once(event);
}
}
