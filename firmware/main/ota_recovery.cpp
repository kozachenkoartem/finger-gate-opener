#include "ota_recovery.hpp"
#include "event_journal/events.hpp"

namespace fg {
namespace {
class RecoveryAuditAdapter final : public device_ota::RecoveryAudit {
public:
    explicit RecoveryAuditAdapter(AuditPublisher& audit) : audit_(audit) {}
    bool record_once(const device_ota::JournalEntry& entry, bool confirmed, uint64_t now_ms) override
    {
        AuditRecord event;
        event.type = AuditType::System;
        event.result = confirmed ? AuditResultCode::Accepted : AuditResultCode::Failed;
        event.source = AuditSource::Device;
        event.event_code = static_cast<uint16_t>(confirmed ? event_journal::CommonEvent::OtaConfirmed :
                                                              event_journal::CommonEvent::OtaRecoveryUnconfirmed);
        if (!confirmed) event.reason_code = static_cast<uint16_t>(event_journal::OtaReason::RecoveryUndetermined);
        event.elapsed_ms = now_ms;
        event.ota = OtaAuditDetails{entry.attempt_id, entry.image_size, entry.sha256};
        return audit_.append_ota_once(event);
    }
private:
    AuditPublisher& audit_;
};
}

OtaRecoveryResult reconcile_ota(OtaJournal& journal, AuditPublisher& audit, uint8_t running_subtype,
                                uint8_t selected_subtype, OtaBootState target_state, uint64_t now_ms)
{
    RecoveryAuditAdapter adapter(audit);
    return device_ota::reconcile(journal.core(), adapter, running_subtype, selected_subtype, target_state, now_ms);
}
}
