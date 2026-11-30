#include "ota_recovery.hpp"

namespace fg {

OtaRecoveryResult reconcile_ota(OtaJournal& journal, AuditPublisher& audit, uint8_t running_subtype,
                                uint8_t selected_subtype, OtaBootState target_state, uint64_t now_ms)
{
    OtaJournalEntry entry;
    const auto loaded = journal.load(&entry);
    if (loaded == StoreResult::NotFound) return OtaRecoveryResult::None;
    if (loaded != StoreResult::Ok) return OtaRecoveryResult::Unavailable;
    const auto action = ota_recovery_action(entry, running_subtype, selected_subtype, target_state);
    if (action == OtaRecoveryAction::WaitForValidation) return OtaRecoveryResult::Pending;
    if (action == OtaRecoveryAction::Restart) return OtaRecoveryResult::RestartRequired;
    if (action == OtaRecoveryAction::Unavailable) return OtaRecoveryResult::Unavailable;

    AuditRecord event;
    event.type = AuditType::System;
    event.result = action == OtaRecoveryAction::RecordSuccess ? AuditResultCode::Accepted : AuditResultCode::Failed;
    event.source = AuditSource::Device;
    event.elapsed_ms = now_ms;
    event.ota = OtaAuditDetails{entry.attempt_id, entry.image_size, entry.sha256};
    if (!audit.append_ota_once(event) || journal.clear() != StoreResult::Ok) return OtaRecoveryResult::Unavailable;
    return OtaRecoveryResult::Recorded;
}

}
