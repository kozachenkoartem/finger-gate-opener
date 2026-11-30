#include "ota_journal.hpp"

#include <cstdlib>
#include <iostream>

namespace {
void require(bool ok, const char* message)
{
    if (!ok) { std::cerr << message << '\n'; std::exit(EXIT_FAILURE); }
}

class AmbiguousStore final : public fg::KeyValueStore {
public:
    fg::StoreResult get(const std::string& key, std::vector<uint8_t>* value) const override { return backing.get(key, value); }
    fg::StoreResult put(const std::string& key, const std::vector<uint8_t>& value) override
    {
        backing.put(key, value);
        return fg::StoreResult::Failed;
    }
    fg::StoreResult erase(const std::string& key) override
    {
        backing.erase(key);
        return fg::StoreResult::Failed;
    }
    fg::MemoryKeyValueStore backing;
};
}

int main()
{
    using namespace fg;
    MemoryKeyValueStore storage;
    OtaJournal journal(storage);
    OtaJournalEntry entry;
    require(journal.load(&entry) == StoreResult::NotFound, "empty journal");
    entry.attempt_id = 42;
    entry.image_size = 1024;
    entry.target_subtype = 0x11;
    entry.sha256[31] = 0xa5;
    require(journal.save(entry) == StoreResult::Ok, "write persisted");
    require(ota_recovery_action(entry, 0x10, 0x10, OtaBootState::Unknown) == OtaRecoveryAction::RecordFailure,
            "prepared upload without selection is incomplete");
    require(ota_recovery_action(entry, 0x10, 0x11, OtaBootState::Unknown) == OtaRecoveryAction::Restart,
            "selected target with old running slot requires restart");
    require(ota_recovery_action(entry, 0x10, 0x11, OtaBootState::Invalid) == OtaRecoveryAction::Unavailable,
            "invalid selected target must not cause an infinite restart loop");
    OtaJournalEntry restored;
    require(journal.load(&restored) == StoreResult::Ok && restored.attempt_id == 42 &&
            restored.image_size == 1024 && restored.sha256[31] == 0xa5, "journal survives reload");
    restored.phase = OtaJournalPhase::SelectionAttempted;
    require(journal.save(restored) == StoreResult::Ok, "selection boundary persists");
    require(ota_recovery_action(restored, 0x11, 0x11, OtaBootState::PendingVerification) == OtaRecoveryAction::WaitForValidation,
            "pending new image waits for health validation");
    require(ota_recovery_action(restored, 0x11, 0x11, OtaBootState::Valid) == OtaRecoveryAction::RecordSuccess,
            "validated image completes update");
    require(ota_recovery_action(restored, 0x10, 0x10, OtaBootState::Invalid) == OtaRecoveryAction::RecordFailure,
            "rollback reports a failure");
    require(ota_recovery_action(restored, 0x10, 0x10, OtaBootState::Unknown) == OtaRecoveryAction::RecordFailure,
            "original running and selected slot means selection was not applied");
    require(ota_recovery_action(restored, 0x11, 0x11, OtaBootState::Unknown) == OtaRecoveryAction::Unavailable,
            "unknown state is not reported as success");
    restored.image_size = 0;
    require(journal.save(restored) == StoreResult::Corrupt, "invalid entry rejected");
    require(journal.clear() == StoreResult::Ok && journal.load(&restored) == StoreResult::NotFound,
            "erase persisted");
    storage.put("ota_attempt", {1, 2});
    require(journal.load(&restored) == StoreResult::Corrupt, "truncated journal rejected");

    AmbiguousStore uncertain;
    OtaJournalFaultLatch boot;
    OtaJournal first(uncertain, boot);
    OtaJournal another(uncertain, boot);
    require(first.save(entry) == StoreResult::Failed, "readback cannot confirm durability of failed write");
    require(another.load(&restored) == StoreResult::Failed && another.save(entry) == StoreResult::Failed &&
            another.clear() == StoreResult::Failed, "ambiguous write blocks all instances until reboot");
    OtaJournalFaultLatch reboot;
    OtaJournal after_reboot(uncertain, reboot);
    require(after_reboot.load(&restored) == StoreResult::Ok, "reboot can observe the surviving record");
    require(after_reboot.clear() == StoreResult::Failed, "readback cannot confirm durability of failed erase");
    require(after_reboot.load(&restored) == StoreResult::Failed, "ambiguous erase blocks the journal until reboot");
    OtaJournalFaultLatch second_reboot;
    OtaJournal after_second_reboot(uncertain, second_reboot);
    require(after_second_reboot.load(&restored) == StoreResult::NotFound, "reboot can observe surviving erase");
}
