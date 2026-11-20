#include <cstdlib>
#include <limits>
#include <iostream>
#include <memory>

#include "audit_events.hpp"
#include "config_store.hpp"
#include "door_sensor.hpp"

namespace {
void require(bool value, const char* message)
{
    if (!value) { std::cerr << message << '\n'; std::exit(EXIT_FAILURE); }
}

void test_nc_and_no_debounce_without_false_baseline()
{
    fg::DoorStateTracker sensor({true, true});
    require(!sensor.sample(false, 0).has_value(), "boot sample starts baseline");
    require(!sensor.sample(false, 75).has_value(), "closed baseline emits no event");
    require(!sensor.sample(true, 100).has_value(), "open candidate waits");
    require(!sensor.sample(false, 150).has_value(), "bounce resets candidate");
    require(!sensor.sample(true, 200).has_value(), "second open candidate waits");
    const auto opened = sensor.sample(true, 275);
    require(opened && *opened == fg::DoorState::Open, "stable NC high must open");

    sensor.configure({true, false});
    require(!sensor.sample(true, 300).has_value(), "polarity change resets baseline");
    require(!sensor.sample(true, 375).has_value(), "polarity baseline emits no event");
    require(!sensor.sample(false, 400).has_value(), "NO open candidate waits");
    const auto no_opened = sensor.sample(false, 475);
    require(no_opened && *no_opened == fg::DoorState::Open, "stable NO low must open");
}

void test_disabled_sensor_is_unknown()
{
    fg::DoorStateTracker sensor({false, true});
    require(sensor.state() == fg::DoorState::Unknown, "disabled state is unknown");
    require(!sensor.sample(false, 0).has_value() && sensor.state() == fg::DoorState::Unknown, "disabled sensor has no events");
}

void test_owner_applies_one_persisted_command_and_retains_terminal_receipts()
{
    fg::MemoryKeyValueStore settings_storage;
    fg::ConfigStore settings(settings_storage);
    fg::MemoryAuditStorage audit_storage;
    fg::AuditStore store(audit_storage);
    require(store.initialize() == fg::AuditResult::Ok, "initialize audit storage");
    fg::AuditPublisher audit(store);
    fg::DoorSensorOwner owner(settings, audit);
    require(owner.initialize() == fg::StoreResult::Ok, "owner loads default configuration");

    const uint64_t first = owner.submit({true, true});
    require(first != 0, "ready owner accepts first command");
    require(owner.submit({true, false}) == 0, "one-slot queue never overwrites an accepted command");
    owner.process(false, 0);
    const auto applied = owner.snapshot();
    require(applied.enabled && applied.normally_closed && applied.state == fg::DoorState::Unknown,
            "owner applies persisted settings and waits for a new baseline");
    require(!applied.outstanding && applied.receipts.size() == 1 && applied.receipts.front().id == first &&
                applied.receipts.front().result == fg::DoorCommandResult::Applied,
            "terminal receipt is published only after application");

    const uint64_t identical = owner.submit({true, true});
    owner.process(false, 75);
    owner.process(false, 150);
    require(owner.snapshot().state == fg::DoorState::Closed, "identical save preserves the valid baseline");
    require(owner.snapshot().receipts.back().id == identical, "later terminal receipt remains queryable");

    owner.process(true, 160);
    const uint64_t disable = owner.submit({false, true});
    owner.process(true, 235);
    require(owner.snapshot().receipts.back().id == disable && owner.snapshot().state == fg::DoorState::Unknown,
            "disabling during a pending candidate discards it without a synthetic movement edge");
    const uint64_t reenable = owner.submit({true, false});
    owner.process(true, 240);
    owner.process(true, 315);
    require(owner.snapshot().receipts.back().id == reenable && owner.snapshot().state == fg::DoorState::Closed,
            "NC/NO reconfiguration establishes a fresh baseline without a synthetic edge");

    for (unsigned index = 0; index != 8; ++index) {
        const uint64_t id = owner.submit({true, index % 2 == 0});
        require(id != 0, "terminal receipt pressure accepts a new idle command");
        owner.process(false, 200 + index);
    }
    const auto retained = owner.snapshot();
    require(retained.receipts.size() == 8 && retained.oldest_retained_command_id > first,
            "only eight terminal receipts remain and their expiration boundary advances");
}

void test_owner_reports_persistence_and_append_failures_without_retrying()
{
    class FailingStore final : public fg::KeyValueStore {
    public:
        fg::MemoryKeyValueStore memory;
        bool fail_put = false;
        fg::StoreResult get(const std::string& key, std::vector<uint8_t>* value) const override { return memory.get(key, value); }
        fg::StoreResult put(const std::string& key, const std::vector<uint8_t>& value) override
        { return fail_put ? fg::StoreResult::Failed : memory.put(key, value); }
        fg::StoreResult erase(const std::string& key) override { return memory.erase(key); }
    } settings_storage;
    fg::ConfigStore settings(settings_storage);
    fg::MemoryAuditStorage audit_storage;
    fg::AuditStore store(audit_storage);
    require(store.initialize() == fg::AuditResult::Ok, "initialize audit storage");
    fg::AuditPublisher audit(store);
    fg::DoorSensorOwner owner(settings, audit);
    require(owner.initialize() == fg::StoreResult::Ok, "owner initializes");

    settings_storage.fail_put = true;
    const uint64_t failed = owner.submit({true, false});
    owner.process(false, 0);
    const auto failed_snapshot = owner.snapshot();
    require(!failed_snapshot.enabled && failed_snapshot.receipts.back().id == failed &&
                failed_snapshot.receipts.back().result == fg::DoorCommandResult::StorageFailed,
            "failed save leaves the old active configuration in effect");
    settings_storage.fail_put = false;

    const uint64_t success = owner.submit({true, true});
    owner.process(false, 10);
    owner.process(false, 85);
    audit_storage.fail_after_write_bytes(8);
    owner.process(true, 100);
    owner.process(true, 175);
    const auto snapshot = owner.snapshot();
    require(snapshot.event_failures == 1 && snapshot.state == fg::DoorState::Open,
            "ambiguous append failure records degraded delivery but retains physical state");
    fg::AuditPage page;
    require(store.read_after({}, 8, &page) == fg::AuditResult::Ok && page.events.size() <= 1,
            "failed append is not automatically retried");
    require(owner.snapshot().receipts.back().id == success, "successful command receipt survives later audit failure");
}

void test_owner_delivers_durable_open_and_close_events_across_reboot()
{
    class RecordingSubscriber final : public fg::AuditSubscriber {
    public:
        bool on_audit_record(const fg::AuditRecord& record) override
        {
            records.push_back(record);
            return true;
        }
        std::vector<fg::AuditRecord> records;
    };
    fg::MemoryKeyValueStore settings_storage;
    fg::ConfigStore settings(settings_storage);
    fg::MemoryAuditStorage audit_storage;
    fg::AuditStore store(audit_storage);
    require(store.initialize() == fg::AuditResult::Ok, "initialize audit storage");
    fg::AuditPublisher audit(store, 1);
    auto subscriber = std::make_shared<RecordingSubscriber>();
    require(audit.subscribe(subscriber), "live subscriber opens");
    fg::DoorSensorOwner owner(settings, audit);
    require(owner.initialize() == fg::StoreResult::Ok, "owner initializes");
    require(owner.submit({true, true}) != 0, "enable sensor");
    owner.process(false, 0);
    owner.process(false, 75);
    owner.process(true, 100);
    owner.process(true, 175);
    owner.process(false, 200);
    owner.process(false, 275);

    fg::AuditPage history;
    require(store.read_after({}, 8, &history) == fg::AuditResult::Ok && history.events.size() == 2,
            "door edges append to retained history even without a best-effort queue consumer");
    require(history.events[0].result == fg::AuditResultCode::Opened && history.events[1].result == fg::AuditResultCode::Closed &&
                history.events[0].id.sequence != history.events[1].id.sequence,
            "open and closed edges have unique durable IDs");
    require(subscriber->records.size() == 2 && subscriber->records[0].result == fg::AuditResultCode::Opened &&
                subscriber->records[1].result == fg::AuditResultCode::Closed,
            "ordered publisher append delivers door edges live as well as retaining history");
    fg::AuditStore rebooted(audit_storage);
    require(rebooted.initialize() == fg::AuditResult::Ok, "recreated audit store initializes");
    require(rebooted.read_after({}, 8, &history) == fg::AuditResult::Ok && history.events.size() == 2,
            "door history survives recreation after reboot");
}

void test_owner_rejects_unready_exhausted_and_corrupt_configuration()
{
    fg::MemoryKeyValueStore settings_storage;
    fg::ConfigStore settings(settings_storage);
    fg::MemoryAuditStorage audit_storage;
    fg::AuditStore store(audit_storage);
    require(store.initialize() == fg::AuditResult::Ok, "initialize audit storage");
    fg::AuditPublisher audit(store);
    fg::DoorSensorOwner unready(settings, audit);
    require(unready.submit({true, true}) == 0, "unready owner rejects settings visibly");

    fg::DoorSensorOwner exhausted(settings, audit, std::numeric_limits<uint64_t>::max());
    require(exhausted.initialize() == fg::StoreResult::Ok, "exhaustion fixture initializes");
    const uint64_t last = exhausted.submit({true, true});
    require(last == std::numeric_limits<uint64_t>::max(), "last nonzero command ID is admitted once");
    exhausted.process(false, 0);
    require(exhausted.submit({true, false}) == 0, "wrapped command IDs are never reused");

    settings_storage.put("door_sensor", {99, 1, 1});
    fg::DoorSensorOwner corrupt(settings, audit);
    require(corrupt.initialize() == fg::StoreResult::Corrupt, "corrupt boot configuration is reported");
    const auto snapshot = corrupt.snapshot();
    require(snapshot.ready && !snapshot.enabled && snapshot.state == fg::DoorState::Unknown && snapshot.storage_failure,
            "corrupt boot configuration leaves an operational but disabled unknown sensor");
}
}

int main()
{
    test_nc_and_no_debounce_without_false_baseline();
    test_disabled_sensor_is_unknown();
    test_owner_applies_one_persisted_command_and_retains_terminal_receipts();
    test_owner_reports_persistence_and_append_failures_without_retrying();
    test_owner_delivers_durable_open_and_close_events_across_reboot();
    test_owner_rejects_unready_exhausted_and_corrupt_configuration();
    return EXIT_SUCCESS;
}
