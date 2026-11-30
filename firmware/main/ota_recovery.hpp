#pragma once

#include "audit_events.hpp"
#include "ota_journal.hpp"
#include "device_ota/recovery.hpp"

namespace fg {

using OtaRecoveryResult = device_ota::RecoveryResult;

OtaRecoveryResult reconcile_ota(OtaJournal& journal, AuditPublisher& audit, uint8_t running_subtype,
                                uint8_t selected_subtype, OtaBootState target_state, uint64_t now_ms);

}
