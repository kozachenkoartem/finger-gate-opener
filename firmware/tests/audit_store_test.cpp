#include "audit_store.hpp"
#include "event_journal/events.hpp"
#include "gate_event_catalog.hpp"

#include <cstdlib>
#include <algorithm>
#include <array>
#include <iostream>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void test_empty_store_accepts_first_event()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "empty store initializes");

    fg::AuditRecord event{};
    event.type = fg::AuditType::Access;
    event.result = fg::AuditResultCode::Granted;
    event.source = fg::AuditSource::Fingerprint;
    event.slot = 7;
    event.elapsed_ms = 42;
    require(audit.append(event) == fg::AuditResult::Ok, "first event commits");

    fg::AuditPage page;
    require(audit.read_after({}, 1, &page) == fg::AuditResult::Ok, "first page reads");
    require(page.events.size() == 1 && page.events.front().slot == 7, "stored event is returned");
}

uint32_t crc32(const uint8_t* data, size_t size)
{
    uint32_t crc = 0xffffffffU;
    for (size_t index = 0; index < size; ++index) {
        crc ^= data[index];
        for (unsigned bit = 0; bit < 8; ++bit) crc = (crc >> 1U) ^ (0xedb88320U & static_cast<uint32_t>(-(crc & 1U)));
    }
    return ~crc;
}

template <typename T>
void put(std::array<uint8_t, fg::AuditStore::kRecordSize>* bytes, size_t offset, T value)
{
    for (size_t index = 0; index < sizeof(T); ++index) (*bytes)[offset + index] = static_cast<uint8_t>(value >> (index * 8U));
}

std::array<uint8_t, fg::AuditStore::kRecordSize> legacy_record(uint64_t elapsed)
{
    std::array<uint8_t, fg::AuditStore::kRecordSize> bytes{};
    bytes.fill(0xff);
    put<uint32_t>(&bytes, 0, 0x46474152);
    put<uint16_t>(&bytes, 4, 1);
    bytes[6] = static_cast<uint8_t>(fg::AuditType::Access);
    bytes[7] = static_cast<uint8_t>(fg::AuditResultCode::Granted);
    bytes[8] = static_cast<uint8_t>(fg::AuditSource::Fingerprint);
    put<uint32_t>(&bytes, 12, 1);
    put<uint64_t>(&bytes, 16, 1);
    put<uint64_t>(&bytes, 24, elapsed);
    put<uint32_t>(&bytes, fg::AuditStore::kRecordSize - sizeof(uint32_t), crc32(bytes.data(), fg::AuditStore::kRecordSize - sizeof(uint32_t)));
    return bytes;
}

void test_new_writer_matches_frozen_legacy_layout()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "initialize for legacy encoding fixture");
    fg::AuditRecord event{};
    event.type = fg::AuditType::System;
    event.result = fg::AuditResultCode::Accepted;
    event.source = fg::AuditSource::Admin;
    event.slot = 7;
    event.elapsed_ms = 42;
    event.timestamp_ms = 1700000000123;
    event.ota = fg::OtaAuditDetails{123, 4096, {}};
    require(audit.append(event) == fg::AuditResult::Ok, "write new event");
    std::array<uint8_t, fg::AuditStore::kRecordSize> expected{};
    expected.fill(0xff);
    put<uint32_t>(&expected, 0, 0x46474152);
    put<uint16_t>(&expected, 4, 1);
    expected[6] = 6; expected[7] = 2; expected[8] = 1;
    put<uint16_t>(&expected, 10, 7);
    put<uint32_t>(&expected, 12, 1);
    put<uint64_t>(&expected, 16, 1);
    put<uint64_t>(&expected, 24, 42);
    std::fill(expected.begin() + 32, expected.begin() + 160, 0);
    put<uint32_t>(&expected, 160, 0x46544754);
    put<uint16_t>(&expected, 164, 1);
    expected[166] = 1;
    put<uint64_t>(&expected, 168, 1700000000123ULL);
    put<uint32_t>(&expected, 176, 0x41544f46);
    put<uint16_t>(&expected, 180, 1);
    expected[182] = 1;
    put<uint64_t>(&expected, 184, 123);
    put<uint32_t>(&expected, 192, 4096);
    std::fill(expected.begin() + 196, expected.begin() + 228, 0);
    put<uint32_t>(&expected, fg::AuditStore::kRecordSize - 4, crc32(expected.data(), fg::AuditStore::kRecordSize - 4));
    std::array<uint8_t, fg::AuditStore::kRecordSize> actual{};
    require(storage.read(fg::AuditStore::kDataOffset, actual.data(), actual.size()) == fg::AuditResult::Ok,
            "read new record as legacy bytes");
    require(actual == expected, "new writer preserves exact legacy record bytes");
}

void test_event_extension_round_trip_and_old_reader_fields()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "initialize for extension round trip");
    fg::AuditRecord event{};
    event.type = fg::AuditType::System;
    event.result = fg::AuditResultCode::Failed;
    event.source = fg::AuditSource::Admin;
    event.event_code = static_cast<uint16_t>(event_journal::CommonEvent::OtaFailed);
    event.reason_code = static_cast<uint16_t>(event_journal::OtaReason::SizeMismatch);
    event.ota = fg::OtaAuditDetails{55, 4096, {}};
    require(audit.append(event) == fg::AuditResult::Ok, "write event extension");
    fg::AuditPage page;
    require(audit.read_after({}, 1, &page) == fg::AuditResult::Ok && page.events.size() == 1 &&
            page.events[0].event_code == event.event_code && page.events[0].reason_code == event.reason_code,
            "event extension survives readback");
    std::array<uint8_t, fg::AuditStore::kRecordSize> bytes{};
    require(storage.read(fg::AuditStore::kDataOffset, bytes.data(), bytes.size()) == fg::AuditResult::Ok,
            "read record with frozen reader");
    require(bytes[6] == 6 && bytes[7] == 3 && bytes[8] == 1 &&
            crc32(bytes.data(), bytes.size() - 4) == static_cast<uint32_t>(bytes[508] | (uint32_t{bytes[509]} << 8) |
                (uint32_t{bytes[510]} << 16) | (uint32_t{bytes[511]} << 24)),
            "legacy reader still sees type, result, source and valid checksum");
    require(static_cast<uint16_t>(fg::GateEvent::Access) > static_cast<uint16_t>(event_journal::CommonEvent::OtaRecoveryUnconfirmed),
            "project and shared event ranges are distinct");
}

void test_unknown_event_extension_does_not_hide_record()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "initialize for unknown extension fixture");
    auto bytes = legacy_record(42);
    put<uint32_t>(&bytes, 228, 0x56454746);
    put<uint16_t>(&bytes, 232, 2);
    put<uint16_t>(&bytes, 234, 4);
    put<uint16_t>(&bytes, 236, 0xffff);
    put<uint32_t>(&bytes, bytes.size() - 4, crc32(bytes.data(), bytes.size() - 4));
    require(storage.write(fg::AuditStore::kDataOffset, bytes.data(), bytes.size()) == fg::AuditResult::Ok,
            "write unknown version fixture");
    fg::AuditPage page;
    require(audit.read_after({}, 1, &page) == fg::AuditResult::Ok && page.events.size() == 1 &&
            page.events[0].event_code == 0 && page.events[0].elapsed_ms == 42,
            "unknown extension remains an accessible legacy event");
}

void test_legacy_and_unrecognized_timestamp_extensions_remain_unknown()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes before legacy fixture");
    auto bytes = legacy_record(42);
    require(storage.write(fg::AuditStore::kDataOffset, bytes.data(), bytes.size()) == fg::AuditResult::Ok, "legacy fixture writes");
    fg::AuditPage page;
    require(audit.read_after({}, 1, &page) == fg::AuditResult::Ok && page.events.size() == 1, "legacy fixture reads");
    require(page.events.front().elapsed_ms == 42 && !page.events.front().timestamp_ms, "legacy record retains elapsed time and unknown UTC");

    bytes = legacy_record(43);
    bytes[160] = 0x00;
    put<uint32_t>(&bytes, fg::AuditStore::kRecordSize - sizeof(uint32_t), crc32(bytes.data(), fg::AuditStore::kRecordSize - sizeof(uint32_t)));
    fg::MemoryAuditStorage unknown_storage;
    fg::AuditStore unknown(unknown_storage);
    require(unknown.initialize() == fg::AuditResult::Ok, "store initializes before unknown extension fixture");
    require(unknown_storage.write(fg::AuditStore::kDataOffset, bytes.data(), bytes.size()) == fg::AuditResult::Ok, "unknown extension fixture writes");
    require(unknown.read_after({}, 1, &page) == fg::AuditResult::Ok && !page.events.front().timestamp_ms,
            "unrecognized extension with valid CRC remains unknown");
}

void test_timestamp_extension_survives_reboot_rotation_and_crc_recovery()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes before timestamp extension test");
    for (uint64_t value = 1; value <= 513; ++value) {
        fg::AuditRecord event{};
        event.elapsed_ms = value;
        event.timestamp_ms = 1700000000000 + static_cast<int64_t>(value);
        require(audit.append(event) == fg::AuditResult::Ok, "timestamped event commits through rotation");
    }
    fg::AuditStore rebooted(storage);
    require(rebooted.initialize() == fg::AuditResult::Ok, "timestamped rotation reboots");
    fg::AuditPage page;
    require(rebooted.read_after({}, 512, &page) == fg::AuditResult::Ok && page.events.size() == 512, "timestamped rotation history reads");
    require(page.events.front().elapsed_ms == 2 && page.events.front().timestamp_ms &&
                *page.events.front().timestamp_ms == 1700000000002,
            "rotation preserves event occurrence UTC");
    size_t live_record_offset = fg::AuditStore::kPartitionSize;
    std::array<uint8_t, 4> magic{};
    for (size_t offset = fg::AuditStore::kDataOffset; offset < fg::AuditStore::kPartitionSize; offset += fg::AuditStore::kRecordSize) {
        require(storage.read(offset, magic.data(), magic.size()) == fg::AuditResult::Ok, "scan timestamped records");
        if (magic == std::array<uint8_t, 4>{0x52, 0x41, 0x47, 0x46}) {
            live_record_offset = offset;
            break;
        }
    }
    require(live_record_offset != fg::AuditStore::kPartitionSize, "timestamped rotation has a live record to corrupt");
    storage.corrupt_byte(live_record_offset + fg::AuditStore::kRecordSize - 1);
    fg::AuditStore recovered(storage);
    require(recovered.initialize() == fg::AuditResult::Ok, "CRC-invalid extension record recovers as invalid record");
    require(recovered.read_after({}, 512, &page) == fg::AuditResult::Ok && page.events.size() == 511,
            "CRC protects timestamp extension with the complete record");
}

void test_clear_discards_timestamp_extension_without_changing_record_layout()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes before timestamped clear");
    fg::AuditRecord before{};
    before.timestamp_ms = 1700000000000;
    require(audit.append(before) == fg::AuditResult::Ok, "timestamped event commits before clear");
    require(audit.clear() == fg::AuditResult::Ok, "clear succeeds with timestamp extension records");
    fg::AuditRecord after{};
    after.timestamp_ms = 1700000000001;
    require(audit.append(after) == fg::AuditResult::Ok, "timestamped event commits after clear");
    fg::AuditPage page;
    require(audit.read_after({}, 1, &page) == fg::AuditResult::Ok && page.events.size() == 1 &&
                page.events.front().timestamp_ms && *page.events.front().timestamp_ms == 1700000000001,
            "clear retains only the new timestamped record");
}

void test_rotation_preserves_latest_512_events()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes before rotation");
    for (uint64_t sequence = 1; sequence <= 513; ++sequence) {
        fg::AuditRecord event{};
        event.elapsed_ms = sequence;
        require(audit.append(event) == fg::AuditResult::Ok, "event commits before rotation");
    }
    fg::AuditPage page;
    require(audit.read_after({}, 512, &page) == fg::AuditResult::Ok, "rotation page reads");
    require(page.events.size() == 512, "rotation retains exactly 512 events");
    require(page.events.front().elapsed_ms == 2 && page.events.back().elapsed_ms == 513,
            "rotation drops only the oldest event");
    fg::AuditPage newest;
    require(audit.read_before({}, 32, &newest) == fg::AuditResult::Ok && newest.events.size() == 32 &&
            newest.events.front().elapsed_ms == 513 && newest.events.back().elapsed_ms == 482 && newest.has_more,
            "full journal opens with the latest page");
    const auto cursor = newest.next_after;
    fg::AuditRecord later{};
    later.elapsed_ms = 514;
    require(audit.append(later) == fg::AuditResult::Ok, "append during reverse pagination");
    require(audit.read_before(cursor, 32, &newest) == fg::AuditResult::Ok && newest.events.size() == 32 &&
            newest.events.front().elapsed_ms == 481 && newest.events.back().elapsed_ms == 450,
            "rotation between pages keeps the exclusive cursor and ordering");
}

void test_snapshot_survives_retained_record_relocation()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "snapshot store initializes");
    for (uint64_t value = 1; value <= 513; ++value) {
        fg::AuditRecord event{};
        event.elapsed_ms = value;
        require(audit.append(event) == fg::AuditResult::Ok, "append snapshot fixture");
    }
    fg::AuditStore::Snapshot snapshot;
    require(audit.snapshot(&snapshot) == fg::AuditResult::Ok, "capture full journal snapshot");
    fg::AuditPage page;
    require(audit.read_snapshot(snapshot, {1, 480}, 32, &page) == fg::AuditResult::Ok &&
            page.events.size() == 32 && page.events.back().id.sequence == 512 && page.has_more,
            "read first snapshot page");
    fg::AuditRecord later{};
    later.elapsed_ms = 514;
    require(audit.append(later) == fg::AuditResult::Ok, "rotate while streaming snapshot");
    require(audit.read_snapshot(snapshot, page.next_after, 32, &page) == fg::AuditResult::Ok &&
            page.events.size() == 1 && page.events.front().id.sequence == 513 && !page.has_more,
            "read relocated snapshot record without including the later append");
}

void test_reboot_preserves_committed_events()
{
    fg::MemoryAuditStorage storage;
    {
        fg::AuditStore audit(storage);
        require(audit.initialize() == fg::AuditResult::Ok, "first boot initializes");
        fg::AuditRecord event{};
        event.elapsed_ms = 99;
        require(audit.append(event) == fg::AuditResult::Ok, "event commits before reboot");
    }
    fg::AuditStore rebooted(storage);
    require(rebooted.initialize() == fg::AuditResult::Ok, "reboot initializes");
    fg::AuditPage page;
    require(rebooted.read_after({}, 1, &page) == fg::AuditResult::Ok && page.events.size() == 1,
            "reboot reads committed event");
    require(page.events.front().elapsed_ms == 99, "reboot preserves event data");
}

void test_clear_invalidates_old_cursor()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes before clear");
    fg::AuditRecord event{};
    require(audit.append(event) == fg::AuditResult::Ok, "event commits before clear");
    fg::AuditPage before;
    require(audit.read_after({}, 1, &before) == fg::AuditResult::Ok, "cursor source reads");
    require(audit.clear() == fg::AuditResult::Ok, "clear commits");
    fg::AuditPage after;
    require(audit.read_after(before.events.front().id, 1, &after) == fg::AuditResult::Invalid,
            "old cursor is rejected after clear");
}

void test_future_cursor_is_rejected()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes before future cursor");
    fg::AuditRecord event{};
    require(audit.append(event) == fg::AuditResult::Ok, "event commits before future cursor");
    fg::AuditPage page;
    require(audit.read_after({1, 2}, 1, &page) == fg::AuditResult::Invalid,
            "future cursor cannot hide events");
}

void test_failed_append_is_not_visible_after_reboot()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes before write fault");
    storage.fail_next_append();
    fg::AuditRecord event{};
    require(audit.append(event) == fg::AuditResult::Unavailable, "write fault rejects event");
    fg::AuditStore rebooted(storage);
    require(rebooted.initialize() == fg::AuditResult::Ok, "reboot after failed write initializes");
    fg::AuditPage page;
    require(rebooted.read_after({}, 1, &page) == fg::AuditResult::Ok && page.events.empty(),
            "failed append is absent after reboot");
}

void test_page_returns_next_cursor()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes before pagination");
    for (uint64_t value = 1; value <= 3; ++value) {
        fg::AuditRecord event{};
        event.elapsed_ms = value;
        require(audit.append(event) == fg::AuditResult::Ok, "pagination fixture commits");
    }
    fg::AuditPage first;
    require(audit.read_after({}, 2, &first) == fg::AuditResult::Ok, "first page reads");
    require(first.has_more && first.next_after.sequence == 2, "first page exposes continuation");
    fg::AuditPage second;
    require(audit.read_after(first.next_after, 2, &second) == fg::AuditResult::Ok, "second page reads");
    require(second.events.size() == 1 && !second.has_more && second.events.front().elapsed_ms == 3,
            "continuation returns remaining event");
}

void test_store_uses_raw_storage_interface()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStorage& raw = storage;
    fg::AuditStore audit(raw);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes through raw storage interface");
}

void test_storage_commit_failure_does_not_publish_event()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStorage& raw = storage;
    fg::AuditStore audit(raw);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes before durable failure");
    storage.fail_next_commit();
    fg::AuditRecord event{};
    require(audit.append(event) == fg::AuditResult::Unavailable, "durable commit failure is returned");
    fg::AuditPage page;
    require(audit.read_after({}, 1, &page) == fg::AuditResult::Ok && page.events.empty(),
            "uncommitted event is not published");
}

void test_recovery_ignores_torn_and_corrupt_records_without_reusing_ids()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "store initializes before recovery fixture");

    fg::AuditRecord first{};
    first.elapsed_ms = 1;
    require(audit.append(first) == fg::AuditResult::Ok, "first recovery fixture commits");

    storage.fail_after_write_bytes(100);
    fg::AuditRecord torn{};
    torn.elapsed_ms = 2;
    require(audit.append(torn) == fg::AuditResult::Unavailable, "torn record reports unavailable");

    fg::AuditStore rebooted(storage);
    require(rebooted.initialize() == fg::AuditResult::Ok, "reboot recovers torn record");
    fg::AuditRecord replacement{};
    replacement.elapsed_ms = 3;
    require(rebooted.append(replacement) == fg::AuditResult::Ok, "append after torn record succeeds");

    fg::AuditPage page;
    require(rebooted.read_after({}, 8, &page) == fg::AuditResult::Ok, "recovered page reads");
    require(page.events.size() == 2 && page.events[0].elapsed_ms == 1 && page.events[1].elapsed_ms == 3,
            "torn record is not returned");
    require(page.events[1].id.sequence > page.events[0].id.sequence + 1,
            "reserved sequence is not reused after torn record");

    storage.corrupt_byte(fg::AuditStore::kDataOffset + fg::AuditStore::kRecordSize - 1);
    fg::AuditStore after_corruption(storage);
    require(after_corruption.initialize() == fg::AuditResult::Ok, "reboot ignores bad CRC");
    require(after_corruption.read_after({}, 8, &page) == fg::AuditResult::Ok && page.events.size() == 1,
            "bad CRC record is not returned");
}

void test_interrupted_rotation_recovers_before_the_next_append()
{
    fg::MemoryAuditStorage complete;
    fg::AuditStore seed(complete);
    require(seed.initialize() == fg::AuditResult::Ok, "rotation seed initializes");
    for (uint64_t value = 1; value <= 512; ++value) {
        fg::AuditRecord event{};
        event.elapsed_ms = value;
        require(seed.append(event) == fg::AuditResult::Ok, "rotation seed commits");
    }
    fg::AuditRecord first_rotation{};
    first_rotation.elapsed_ms = 513;
    require(seed.append(first_rotation) == fg::AuditResult::Ok, "rotation seed creates a spare sector");

    for (size_t bytes : {size_t{0}, size_t{512}, size_t{3584}}) {
        fg::MemoryAuditStorage storage = complete;
        fg::AuditStore interrupted(storage);
        require(interrupted.initialize() == fg::AuditResult::Ok, "interrupted rotation initializes");
        storage.fail_after_write_bytes(bytes);
        fg::AuditRecord event{};
        event.elapsed_ms = 514;
        require(interrupted.append(event) == fg::AuditResult::Unavailable, "rotation write interruption is reported");

        fg::AuditStore rebooted(storage);
        require(rebooted.initialize() == fg::AuditResult::Ok, "interrupted rotation reboots");
        event.elapsed_ms = 515;
        require(rebooted.append(event) == fg::AuditResult::Ok, "append completes after interrupted rotation");
        fg::AuditPage page;
        require(rebooted.read_after({}, 512, &page) == fg::AuditResult::Ok && page.events.size() == 512,
                "interrupted rotation retains a full recoverable journal");
    }

    fg::MemoryAuditStorage storage = complete;
    fg::AuditStore interrupted(storage);
    require(interrupted.initialize() == fg::AuditResult::Ok, "erase interruption initializes");
    storage.fail_next_erase();
    fg::AuditRecord event{};
    event.elapsed_ms = 514;
    require(interrupted.append(event) == fg::AuditResult::Unavailable, "rotation erase interruption is reported");
    fg::AuditStore rebooted(storage);
    require(rebooted.initialize() == fg::AuditResult::Ok, "erase interruption reboots");
    event.elapsed_ms = 515;
    require(rebooted.append(event) == fg::AuditResult::Ok, "append completes after erase interruption");
}

void test_unrecognized_audit_partition_is_preserved()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore first(storage);
    require(first.initialize() == fg::AuditResult::Ok, "first store initializes");
    fg::AuditRecord event{};
    require(first.append(event) == fg::AuditResult::Ok, "stale-format fixture commits");
    storage.corrupt_byte(0);
    std::array<uint8_t, fg::AuditStore::kRecordSize> before{};
    require(storage.read(fg::AuditStore::kDataOffset, before.data(), before.size()) == fg::AuditResult::Ok,
            "read existing record before initialization");
    fg::AuditStore migrated(storage);
    require(migrated.initialize() == fg::AuditResult::Corrupt, "unknown audit format is rejected");
    std::array<uint8_t, fg::AuditStore::kRecordSize> after{};
    require(storage.read(fg::AuditStore::kDataOffset, after.data(), after.size()) == fg::AuditResult::Ok && before == after,
            "existing record is preserved");
}

void test_interrupted_clear_completes_on_reboot_in_a_new_epoch()
{
    fg::MemoryAuditStorage storage;
    fg::AuditStore audit(storage);
    require(audit.initialize() == fg::AuditResult::Ok, "clear fixture initializes");
    fg::AuditRecord before{};
    before.elapsed_ms = 1;
    require(audit.append(before) == fg::AuditResult::Ok, "clear fixture commits");
    fg::AuditPage page;
    require(audit.read_after({}, 1, &page) == fg::AuditResult::Ok, "clear fixture reads old cursor");
    const fg::AuditCursor old_cursor = page.next_after;

    storage.fail_after_erase_operations(1);
    require(audit.clear() == fg::AuditResult::Unavailable, "interrupted clear reports unavailable");
    fg::AuditStore rebooted(storage);
    require(rebooted.initialize() == fg::AuditResult::Ok, "reboot completes interrupted clear");
    require(rebooted.read_after(old_cursor, 1, &page) == fg::AuditResult::Invalid,
            "old epoch cursor remains invalid after recovery");
    fg::AuditRecord after{};
    after.elapsed_ms = 2;
    require(rebooted.append(after) == fg::AuditResult::Ok, "append succeeds after clear recovery");
    require(rebooted.read_after({}, 1, &page) == fg::AuditResult::Ok && page.events.front().id.epoch != old_cursor.epoch &&
                page.events.front().id.sequence > old_cursor.sequence,
            "new epoch preserves reserved sequence high-water");
}

}

int main()
{
    test_empty_store_accepts_first_event();
    test_new_writer_matches_frozen_legacy_layout();
    test_event_extension_round_trip_and_old_reader_fields();
    test_unknown_event_extension_does_not_hide_record();
    test_legacy_and_unrecognized_timestamp_extensions_remain_unknown();
    test_timestamp_extension_survives_reboot_rotation_and_crc_recovery();
    test_clear_discards_timestamp_extension_without_changing_record_layout();
    test_rotation_preserves_latest_512_events();
    test_snapshot_survives_retained_record_relocation();
    test_reboot_preserves_committed_events();
    test_clear_invalidates_old_cursor();
    test_future_cursor_is_rejected();
    test_failed_append_is_not_visible_after_reboot();
    test_page_returns_next_cursor();
    test_store_uses_raw_storage_interface();
    test_storage_commit_failure_does_not_publish_event();
    test_recovery_ignores_torn_and_corrupt_records_without_reusing_ids();
    test_interrupted_rotation_recovers_before_the_next_append();
    test_unrecognized_audit_partition_is_preserved();
    test_interrupted_clear_completes_on_reboot_in_a_new_epoch();
    std::cout << "Audit store: PASS\n";
}
