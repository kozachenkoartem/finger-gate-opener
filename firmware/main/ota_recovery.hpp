#pragma once

#include "audit_events.hpp"
#include "ota_journal.hpp"

namespace fg {

enum class OtaRecoveryResult { None, Pending, Recorded, RestartRequired, Unavailable };

OtaRecoveryResult reconcile_ota(OtaJournal& journal, AuditPublisher& audit, uint8_t running_subtype,
                                uint8_t selected_subtype, OtaBootState target_state, uint64_t now_ms);

}
