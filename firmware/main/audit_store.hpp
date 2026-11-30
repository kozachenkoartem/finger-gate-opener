#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>
#include "event_journal/store.hpp"

#ifdef ESP_PLATFORM
#include "esp_partition.h"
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
    static constexpr size_t kSectorSize = 4096;
    static constexpr size_t kRecordSize = 512;
    static constexpr size_t kRecordSectors = 64;
    static constexpr size_t kRecordCapacity = 512;
    static constexpr size_t kDataOffset = 2 * kSectorSize;
    static constexpr size_t kPartitionSize = 67 * kSectorSize;
    static constexpr size_t kTimestampExtensionOffset = 160;

    explicit AuditStore(AuditStorage& storage) : journal_(storage) {}

    AuditResult initialize();
    AuditResult append(AuditRecord event);
    AuditResult append_with_record(AuditRecord* event);
    AuditResult append_ota_once(AuditRecord* event, bool* inserted);
    AuditResult read_after(AuditCursor after, size_t limit, AuditPage* page);
    AuditResult clear();

private:
    event_journal::Store journal_;
};

#ifdef ESP_PLATFORM
class EspAuditStorage final : public AuditStorage {
public:
    EspAuditStorage();

    size_t size() const override;
    AuditResult read(size_t offset, void* data, size_t size) const override;
    AuditResult write(size_t offset, const void* data, size_t size) override;
    AuditResult erase(size_t offset, size_t size) override;

private:
    const ::esp_partition_t* partition_ = nullptr;
};
#endif

}
