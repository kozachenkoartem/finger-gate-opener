#pragma once

#include "user_store.hpp"

#include <array>
#include <cstdint>

namespace fg {

enum class OtaJournalPhase : uint8_t { Prepared = 1, SelectionAttempted = 2 };

struct OtaJournalEntry {
    OtaJournalPhase phase = OtaJournalPhase::Prepared;
    uint64_t attempt_id = 0;
    uint32_t image_size = 0;
    uint8_t target_subtype = 0;
    std::array<uint8_t, 32> sha256{};
};

enum class OtaBootState { PendingVerification, Valid, Invalid, Unknown };
enum class OtaRecoveryAction { WaitForValidation, RecordSuccess, RecordFailure, Restart, Unavailable };

OtaRecoveryAction ota_recovery_action(const OtaJournalEntry& entry, uint8_t running_subtype,
                                      uint8_t selected_subtype, OtaBootState target_state);

class OtaJournal {
public:
    explicit OtaJournal(KeyValueStore& storage) : storage_(storage) {}
    StoreResult load(OtaJournalEntry* entry) const;
    StoreResult save(const OtaJournalEntry& entry);
    StoreResult clear();

private:
    KeyValueStore& storage_;
};

}
