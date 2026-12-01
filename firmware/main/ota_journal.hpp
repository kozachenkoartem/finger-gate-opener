#pragma once

#include "device_ota/journal.hpp"
#include "device_ota/kv_storage.hpp"
#include "user_store.hpp"

namespace fg {
using OtaJournalPhase = device_ota::JournalPhase;
using OtaJournalEntry = device_ota::JournalEntry;
using OtaBootState = device_ota::BootState;
using OtaRecoveryAction = device_ota::RecoveryAction;
using OtaJournalFaultLatch = device_ota::JournalFaultLatch;
inline constexpr device_ota::JournalPolicy kOtaJournalPolicy{0x1d0000, 0x10, 0x11};

OtaRecoveryAction ota_recovery_action(const OtaJournalEntry& entry, uint8_t running_subtype,
                                      uint8_t selected_subtype, OtaBootState target_state);

class OtaJournal final {
public:
    explicit OtaJournal(KeyValueStore& storage) : OtaJournal(storage, boot_latch()) {}
    OtaJournal(KeyValueStore& storage, OtaJournalFaultLatch& latch);
    OtaJournal(const OtaJournal&) = delete;
    OtaJournal& operator=(const OtaJournal&) = delete;
    StoreResult load(OtaJournalEntry* entry) const;
    StoreResult save(const OtaJournalEntry& entry);
    StoreResult clear();
    device_ota::Journal& core() { return journal_; }
private:
    static OtaJournalFaultLatch& boot_latch();
    device_ota::KvJournalStorage storage_;
    device_ota::Journal journal_;
};
}
