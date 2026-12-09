#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>
#include "event_journal/store.hpp"

#ifdef ESP_PLATFORM
#include "event_journal/esp_storage.hpp"
#endif

namespace fg {

using AuditResult = event_journal::Result;
enum class AuditType : uint8_t { Access, Enrollment, User, Authentication, Network, Gate, System, Door, GatePulse };
enum class AuditResultCode : uint8_t { Granted, Rejected, Accepted, Failed, Cleared, Opened, Closed };
enum class AuditSource : uint8_t { Fingerprint, Admin, Hub, Device, DoorSensor };

using AuditCursor = event_journal::Cursor;

struct OtaAuditDetails {
    uint64_t attempt_id = 0;
    uint32_t image_size = 0;
    std::array<uint8_t, 32> sha256{};
    bool digest_valid = true;
};

struct AuditRecord {
    AuditType type = AuditType::Access;
    AuditResultCode result = AuditResultCode::Granted;
    AuditSource source = AuditSource::Fingerprint;
    uint16_t slot = 0;
    uint64_t elapsed_ms = 0;
    std::optional<int64_t> timestamp_ms;
    std::optional<OtaAuditDetails> ota;
    AuditCursor id;
    std::array<char, 64> name{};
    std::array<char, 64> request_id{};
    uint16_t event_code = 0;
    uint16_t reason_code = 0;
};

struct AuditPage {
    std::vector<AuditRecord> events;
    AuditCursor next_after;
    bool has_more = false;
};

using AuditStorage = event_journal::Storage;
using MemoryAuditStorage = event_journal::MemoryStorage;

class AuditStore {
public:
    using Snapshot = event_journal::Store::Snapshot;
    static constexpr size_t kSectorSize = 4096;
    static constexpr size_t kRecordSize = 512;
    static constexpr size_t kRecordSectors = 64;
    static constexpr size_t kRecordCapacity = 512;
    static constexpr size_t kDataOffset = 2 * kSectorSize;
    static constexpr size_t kPartitionSize = 67 * kSectorSize;
    static constexpr size_t kTimestampExtensionOffset = 160;

    explicit AuditStore(AuditStorage& storage) : journal_(storage) {}

    bool ready() const { return journal_.ready(); }
    AuditResult initialize();
    AuditResult append(AuditRecord event);
    AuditResult append_with_record(AuditRecord* event);
    AuditResult append_ota_once(AuditRecord* event, bool* inserted);
    AuditResult read_after(AuditCursor after, size_t limit, AuditPage* page);
    AuditResult read_before(AuditCursor before, size_t limit, AuditPage* page);
    AuditResult tail_cursor(AuditCursor* tail) { return journal_.tail_cursor(tail); }
    AuditResult retained_bounds(AuditCursor* first, AuditCursor* last) { return journal_.retained_bounds(first, last); }
    AuditResult snapshot(Snapshot* snapshot) { return journal_.snapshot(snapshot); }
    AuditResult read_snapshot(const Snapshot& snapshot, AuditCursor after, size_t limit, AuditPage* page);
    AuditResult clear();

private:
    AuditResult read_page(AuditCursor cursor, size_t limit, AuditPage* page, bool reverse);
    event_journal::Store journal_;
};

#ifdef ESP_PLATFORM
using EspAuditStorage = event_journal::EspStorage;
#endif

}
