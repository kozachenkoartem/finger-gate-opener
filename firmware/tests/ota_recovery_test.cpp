#include "ota_recovery.hpp"
#include "event_journal/events.hpp"

#include <cstdlib>
#include <iostream>

namespace {
void require(bool ok, const char* message)
{
    if (!ok) { std::cerr << message << '\n'; std::exit(EXIT_FAILURE); }
}

class FaultStore final : public fg::KeyValueStore {
public:
    fg::StoreResult get(const std::string& key, std::vector<uint8_t>* out) const override { return backing.get(key, out); }
    fg::StoreResult put(const std::string& key, const std::vector<uint8_t>& value) override { return backing.put(key, value); }
    fg::StoreResult erase(const std::string& key) override
    {
        if (fail_erase) { fail_erase = false; return fg::StoreResult::Failed; }
        return backing.erase(key);
    }
    bool fail_erase = false;
    fg::MemoryKeyValueStore backing;
};
}

int main()
{
    using namespace fg;
    FaultStore kv;
    OtaJournalFaultLatch boot;
    OtaJournal journal(kv, boot);
    MemoryAuditStorage flash;
    AuditStore store(flash);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    OtaJournalEntry entry;
    entry.phase = OtaJournalPhase::SelectionAttempted;
    entry.attempt_id = 42;
    entry.image_size = 1024;
    entry.target_subtype = 0x11;
    require(journal.save(entry) == StoreResult::Ok, "save attempt");
    require(reconcile_ota(journal, publisher, 0x11, 0x11, OtaBootState::PendingVerification, 1) == OtaRecoveryResult::Pending,
            "pending image cannot be recorded successful");
    flash.fail_next_append();
    require(reconcile_ota(journal, publisher, 0x11, 0x11, OtaBootState::Valid, 2) == OtaRecoveryResult::Unavailable,
            "audit failure preserves journal");
    OtaJournalEntry saved;
    require(journal.load(&saved) == StoreResult::Ok, "journal retained after failure");
    kv.fail_erase = true;
    require(reconcile_ota(journal, publisher, 0x11, 0x11, OtaBootState::Valid, 3) == OtaRecoveryResult::Unavailable,
            "journal erase failure leaves an uncertain result");
    require(reconcile_ota(journal, publisher, 0x11, 0x11, OtaBootState::Valid, 4) == OtaRecoveryResult::Unavailable,
            "retry remains blocked until reboot");
    OtaJournalFaultLatch reboot;
    OtaJournal after_reboot(kv, reboot);
    require(reconcile_ota(after_reboot, publisher, 0x11, 0x11, OtaBootState::Valid, 4) == OtaRecoveryResult::Recorded,
            "reboot reconciles the surviving attempt");
    require(after_reboot.load(&saved) == StoreResult::NotFound, "journal cleared after durable audit");
    AuditPage page;
    require(store.read_after({}, 8, &page) == AuditResult::Ok && page.events.size() == 1 &&
            page.events[0].ota && page.events[0].ota->attempt_id == 42 &&
            page.events[0].event_code == static_cast<uint16_t>(event_journal::CommonEvent::OtaConfirmed),
            "confirmed outcome recorded once using the common catalog");

    entry.attempt_id = 43;
    require(after_reboot.save(entry) == StoreResult::Ok, "save second attempt");
    require(reconcile_ota(after_reboot, publisher, 0x10, 0x10, OtaBootState::Invalid, 5) == OtaRecoveryResult::Recorded,
            "recovery outcome is recorded");
    require(store.read_after({}, 8, &page) == AuditResult::Ok && page.events.size() == 2 &&
            page.events[1].event_code == static_cast<uint16_t>(event_journal::CommonEvent::OtaRecoveryUnconfirmed) &&
            page.events[1].reason_code == static_cast<uint16_t>(event_journal::OtaReason::RecoveryUndetermined),
            "recovery never invents a specific rollback cause");
}
