#include "ota_journal.hpp"

namespace fg {
namespace {
constexpr char kKey[] = "ota_attempt";

device_ota::StorageResult to_shared(StoreResult result)
{
    switch (result) {
    case StoreResult::Ok: return device_ota::StorageResult::Ok;
    case StoreResult::NotFound: return device_ota::StorageResult::NotFound;
    case StoreResult::Corrupt: return device_ota::StorageResult::Corrupt;
    case StoreResult::Failed: return device_ota::StorageResult::Failed;
    }
    return device_ota::StorageResult::Failed;
}

StoreResult from_shared(device_ota::StorageResult result)
{
    switch (result) {
    case device_ota::StorageResult::Ok: return StoreResult::Ok;
    case device_ota::StorageResult::NotFound: return StoreResult::NotFound;
    case device_ota::StorageResult::Corrupt: return StoreResult::Corrupt;
    case device_ota::StorageResult::Failed: return StoreResult::Failed;
    }
    return StoreResult::Failed;
}
}

OtaRecoveryAction ota_recovery_action(const OtaJournalEntry& entry, uint8_t running_subtype,
                                      uint8_t selected_subtype, OtaBootState target_state)
{
    return device_ota::recovery_action(kOtaJournalPolicy, entry, running_subtype, selected_subtype, target_state);
}

OtaJournalFaultLatch& OtaJournal::boot_latch()
{
    static OtaJournalFaultLatch latch;
    return latch;
}

OtaJournal::OtaJournal(KeyValueStore& storage, OtaJournalFaultLatch& latch)
    : storage_(storage), journal_(*this, latch, kOtaJournalPolicy) {}

device_ota::StorageResult OtaJournal::read(std::vector<uint8_t>* bytes) const { return to_shared(storage_.get(kKey, bytes)); }
device_ota::StorageResult OtaJournal::write(const std::vector<uint8_t>& bytes) { return to_shared(storage_.put(kKey, bytes)); }
device_ota::StorageResult OtaJournal::erase() { return to_shared(storage_.erase(kKey)); }
StoreResult OtaJournal::load(OtaJournalEntry* entry) const { return from_shared(journal_.load(entry)); }
StoreResult OtaJournal::save(const OtaJournalEntry& entry) { return from_shared(journal_.save(entry)); }
StoreResult OtaJournal::clear() { return from_shared(journal_.clear()); }
}
