#include "audit_events.hpp"
#include "audit_system_event.hpp"
#include "event_journal/events.hpp"
#include "time_service.hpp"

#include <cstdlib>
#include <iostream>

namespace {
using namespace fg;

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void test_publisher_persists_queued_events_and_drops_without_blocking()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store, 1);

    AuditRecord first;
    first.type = AuditType::Access;
    first.result = AuditResultCode::Granted;
    first.source = AuditSource::Fingerprint;
    first.slot = 7;
    require(publisher.publish(first), "first event must enter queue");
    require(!publisher.publish(first), "full queue must reject without storage I/O");
    require(publisher.dropped_count() == 1, "full queue must count dropped events");
    require(publisher.drain(1) == 1, "storage owner must persist queued event");

    AuditPage page;
    require(store.read_after({}, 8, &page) == AuditResult::Ok, "read persisted event");
    require(page.events.size() == 1, "one queued event persisted");
    require(page.events[0].slot == 7 && page.events[0].type == AuditType::Access,
            "persisted event fields");
}

void test_publisher_counts_store_failure_without_rejecting_local_producer()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store, 2);
    storage.fail_next_append();

    require(publisher.publish({}), "producer must accept event before deferred store failure");
    require(publisher.drain(1) == 0, "failed append must not be reported as persisted");
    require(publisher.failed_count() == 1, "failed append must be counted");
}

void test_drain_limit_counts_failed_attempts()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store, 3);
    require(publisher.publish({}), "first record enters queue");
    require(publisher.publish({}), "second record enters queue");
    require(publisher.publish({}), "third record enters queue");
    storage.fail_next_append();

    require(publisher.drain(2) == 1, "drain stops after two attempted records including a failed append");
    AuditPage page;
    require(store.read_after({}, 8, &page) == AuditResult::Ok && page.events.size() == 1,
            "only the successful attempt is durable before the drain limit");
    require(publisher.drain(2) == 1, "unattempted record remains available to a later drain");
}

void test_pre_sync_queue_record_keeps_unknown_utc_after_first_sync()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize store before time capture test");
    TimeService time;
    AuditPublisher publisher(store, 1, &time);
    require(publisher.publish({}), "pre-sync event enters queue");
    time.mark_synchronized_at(1, 1700000000001);
    require(publisher.drain(1) == 1, "pre-sync event persists after first sync");
    AuditPage page;
    require(store.read_after({}, 1, &page) == AuditResult::Ok && page.events.size() == 1, "pre-sync event reads back");
    require(!page.events.front().timestamp_ms, "drain must not assign UTC to a pre-sync occurrence");
}

class AuditTestClock final : public device_time::Clock {
public:
    uint64_t elapsed_ms() const override { return elapsed; }
    int64_t utc_ms() const override { return utc; }
    uint64_t elapsed = 100;
    int64_t utc = 1700000000100;
};

void test_audit_captures_time_at_publication_and_keeps_explicit_time()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize time capture store");
    AuditTestClock clock;
    TimeService time(clock);
    AuditPublisher publisher(store, 3, &time);
    require(publisher.publish({}), "pre-sync event queued");
    time.mark_synchronized_at(100, clock.utc);
    require(publisher.publish({}), "post-sync event queued");
    AuditRecord explicit_time;
    explicit_time.timestamp_ms = 123;
    require(publisher.publish(explicit_time), "explicit timestamp queued");
    clock.elapsed = 500;
    clock.utc += 400;
    require(publisher.drain(3) == 3, "all time records persisted");
    AuditPage page;
    require(store.read_after({}, 3, &page) == AuditResult::Ok && page.events.size() == 3,
            "time capture records read back");
    require(!page.events[0].timestamp_ms && page.events[1].timestamp_ms == 1700000000100 &&
            page.events[2].timestamp_ms == 123, "timestamps captured at publication, not drain");
}

void test_ota_audit_metadata_and_idempotent_retry()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    AuditRecord record;
    record.type = AuditType::System;
    record.result = AuditResultCode::Accepted;
    record.source = AuditSource::Admin;
    record.timestamp_ms = 1700000000123;
    record.ota = OtaAuditDetails{42, 12345, {}};
    record.ota->sha256[31] = 0xaa;
    require(publisher.append_ota_once(record), "OTA record appended");
    require(publisher.append_ota_once(record), "retry acknowledged");
    AuditStore rebooted(storage);
    require(rebooted.initialize() == AuditResult::Ok, "reopen journal");
    AuditPage page;
    require(rebooted.read_after({}, 8, &page) == AuditResult::Ok && page.events.size() == 1,
            "retry does not create duplicate after persistent readback");
    require(page.events[0].ota && page.events[0].ota->attempt_id == 42 &&
            page.events[0].ota->image_size == 12345 && page.events[0].ota->sha256[31] == 0xaa &&
            page.events[0].timestamp_ms == record.timestamp_ms, "OTA metadata and UTC survive together");
}

void test_ota_append_and_small_page_on_full_journal()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize full journal");
    for (size_t i = 0; i < AuditStore::kRecordCapacity; ++i) {
        AuditRecord record;
        record.slot = static_cast<uint16_t>(i);
        require(store.append(record) == AuditResult::Ok, "fill journal");
    }
    AuditPublisher publisher(store);
    AuditRecord ota;
    ota.type = AuditType::System;
    ota.result = AuditResultCode::Accepted;
    ota.source = AuditSource::Admin;
    ota.ota = OtaAuditDetails{99, 1234, {}};
    require(publisher.append_ota_once(ota) && publisher.append_ota_once(ota), "rotate and deduplicate OTA record");
    AuditPage first;
    require(store.read_after({}, 1, &first) == AuditResult::Ok && first.events.size() == 1 && first.has_more,
            "small page works at full capacity");
    AuditPage all;
    require(store.read_after({}, AuditStore::kRecordCapacity, &all) == AuditResult::Ok &&
            all.events.size() == AuditStore::kRecordCapacity && all.events.back().ota &&
            all.events.back().ota->attempt_id == 99, "rotation preserves capacity and OTA record");
}

void test_ota_dedup_matches_legacy_and_distinguishes_event_codes()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize OTA dedup store");
    AuditRecord legacy;
    legacy.type = AuditType::System;
    legacy.result = AuditResultCode::Accepted;
    legacy.source = AuditSource::Admin;
    legacy.ota = OtaAuditDetails{77, 100, {}};
    require(store.append(legacy) == AuditResult::Ok, "persist pre-catalog event");
    AuditPublisher publisher(store);
    AuditRecord current = legacy;
    current.event_code = static_cast<uint16_t>(event_journal::CommonEvent::OtaPrepared);
    require(publisher.append_ota_once(current), "new catalog retry matches old retained event");
    current.event_code = static_cast<uint16_t>(event_journal::CommonEvent::OtaConfirmed);
    require(publisher.append_ota_once(current), "distinct event of same attempt is retained");
    AuditPage page;
    require(store.read_after({}, 8, &page) == AuditResult::Ok && page.events.size() == 2,
            "dedup keys include event identity and accept legacy records");
}

void test_startup_reason_and_network_events_survive_storage()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize system event store");
    AuditPublisher publisher(store);
    require(publisher.append(system_audit_event(event_journal::CommonEvent::Startup, 9, 123)), "record startup");
    require(publisher.publish(system_audit_event(event_journal::CommonEvent::NetworkLost, 0, 456)), "queue network loss");
    require(publisher.drain(1) == 1, "persist network loss");
    AuditPage page;
    require(store.read_after({}, 8, &page) == AuditResult::Ok && page.events.size() == 2, "system events read");
    require(page.events[0].event_code == static_cast<uint16_t>(event_journal::CommonEvent::Startup) &&
            page.events[0].reason_code == 9 && page.events[0].elapsed_ms == 123 && !page.events[0].timestamp_ms,
            "startup retains raw reset reason and unknown UTC");
    require(page.events[1].event_code == static_cast<uint16_t>(event_journal::CommonEvent::NetworkLost) &&
            page.events[1].elapsed_ms == 456, "network transition retains occurrence time");
}
}

int main()
{
    test_publisher_persists_queued_events_and_drops_without_blocking();
    test_publisher_counts_store_failure_without_rejecting_local_producer();
    test_drain_limit_counts_failed_attempts();
    test_pre_sync_queue_record_keeps_unknown_utc_after_first_sync();
    test_audit_captures_time_at_publication_and_keeps_explicit_time();
    test_ota_audit_metadata_and_idempotent_retry();
    test_ota_append_and_small_page_on_full_journal();
    test_ota_dedup_matches_legacy_and_distinguishes_event_codes();
    test_startup_reason_and_network_events_survive_storage();
    return EXIT_SUCCESS;
}
