#include "audit_store.hpp"
#include "audit_event_catalog.hpp"

#include <cstring>

namespace fg {
namespace {
constexpr uint32_t kTimestampMagic = 0x46544754;
constexpr uint32_t kOtaMagic = 0x41544f46;
constexpr uint16_t kExtensionVersion = 1;
constexpr size_t kTimestampOffset = 160;
constexpr size_t kOtaOffset = 176;
constexpr uint32_t kEventMagic = 0x56454746;
constexpr uint16_t kEventVersion = 1;
constexpr uint16_t kEventSize = 4;
constexpr size_t kEventOffset = 228;

template <typename T> void put(uint8_t* bytes, size_t offset, T value)
{
    for (size_t index = 0; index < sizeof(T); ++index) bytes[offset + index] = static_cast<uint8_t>(value >> (index * 8U));
}

template <typename T> T get(const uint8_t* bytes, size_t offset)
{
    T value = 0;
    for (size_t index = 0; index < sizeof(T); ++index) value |= static_cast<T>(bytes[offset + index]) << (index * 8U);
    return value;
}

event_journal::Record encode(const AuditRecord& event)
{
    event_journal::Record raw;
    raw.bytes.fill(0xff);
    auto* bytes = raw.bytes.data();
    bytes[6] = static_cast<uint8_t>(event.type);
    bytes[7] = static_cast<uint8_t>(event.result);
    bytes[8] = static_cast<uint8_t>(event.source);
    put<uint16_t>(bytes, 10, event.slot);
    put<uint64_t>(bytes, 24, event.elapsed_ms);
    std::memcpy(bytes + 32, event.name.data(), event.name.size());
    std::memcpy(bytes + 96, event.request_id.data(), event.request_id.size());
    if (event.timestamp_ms) {
        put<uint32_t>(bytes, kTimestampOffset, kTimestampMagic);
        put<uint16_t>(bytes, kTimestampOffset + 4, kExtensionVersion);
        bytes[kTimestampOffset + 6] = 1;
        put<uint64_t>(bytes, kTimestampOffset + 8, static_cast<uint64_t>(*event.timestamp_ms));
    }
    if (event.ota) {
        put<uint32_t>(bytes, kOtaOffset, kOtaMagic);
        put<uint16_t>(bytes, kOtaOffset + 4, kExtensionVersion);
        bytes[kOtaOffset + 6] = event.ota->digest_valid ? 1 : 0;
        put<uint64_t>(bytes, kOtaOffset + 8, event.ota->attempt_id);
        put<uint32_t>(bytes, kOtaOffset + 16, event.ota->image_size);
        std::memcpy(bytes + kOtaOffset + 20, event.ota->sha256.data(), event.ota->sha256.size());
    }
    if (event.event_code) {
        put<uint32_t>(bytes, kEventOffset, kEventMagic);
        put<uint16_t>(bytes, kEventOffset + 4, kEventVersion);
        put<uint16_t>(bytes, kEventOffset + 6, kEventSize);
        put<uint16_t>(bytes, kEventOffset + 8, event.event_code);
        put<uint16_t>(bytes, kEventOffset + 10, event.reason_code);
    }
    return raw;
}

AuditRecord decode(const event_journal::Record& raw)
{
    const auto* bytes = raw.bytes.data();
    AuditRecord event;
    event.id = raw.id;
    event.type = static_cast<AuditType>(bytes[6]);
    event.result = static_cast<AuditResultCode>(bytes[7]);
    event.source = static_cast<AuditSource>(bytes[8]);
    event.slot = get<uint16_t>(bytes, 10);
    event.elapsed_ms = get<uint64_t>(bytes, 24);
    if (get<uint32_t>(bytes, kTimestampOffset) == kTimestampMagic &&
        get<uint16_t>(bytes, kTimestampOffset + 4) == kExtensionVersion && bytes[kTimestampOffset + 6] == 1)
        event.timestamp_ms = static_cast<int64_t>(get<uint64_t>(bytes, kTimestampOffset + 8));
    if (get<uint32_t>(bytes, kOtaOffset) == kOtaMagic && get<uint16_t>(bytes, kOtaOffset + 4) == kExtensionVersion) {
        OtaAuditDetails details;
        details.attempt_id = get<uint64_t>(bytes, kOtaOffset + 8);
        details.image_size = get<uint32_t>(bytes, kOtaOffset + 16);
        details.digest_valid = bytes[kOtaOffset + 6] == 1;
        std::memcpy(details.sha256.data(), bytes + kOtaOffset + 20, details.sha256.size());
        if (details.attempt_id && details.image_size) event.ota = details;
    }
    if (get<uint32_t>(bytes, kEventOffset) == kEventMagic &&
        get<uint16_t>(bytes, kEventOffset + 4) == kEventVersion && get<uint16_t>(bytes, kEventOffset + 6) == kEventSize) {
        event.event_code = get<uint16_t>(bytes, kEventOffset + 8);
        event.reason_code = get<uint16_t>(bytes, kEventOffset + 10);
    }
    std::memcpy(event.name.data(), bytes + 32, event.name.size());
    std::memcpy(event.request_id.data(), bytes + 96, event.request_id.size());
    return event;
}

bool same_ota(const event_journal::Record& left, const event_journal::Record& right)
{
    const auto* a = left.bytes.data();
    const auto* b = right.bytes.data();
    return a[8] == b[8] && audit_event_code(decode(left)) == audit_event_code(decode(right)) &&
        get<uint32_t>(a, kOtaOffset) == kOtaMagic && get<uint16_t>(a, kOtaOffset + 4) == kExtensionVersion &&
        get<uint64_t>(a, kOtaOffset + 8) == get<uint64_t>(b, kOtaOffset + 8);
}
}

AuditResult AuditStore::initialize() { return journal_.initialize(); }
AuditResult AuditStore::append(AuditRecord event) { return append_with_record(&event); }
AuditResult AuditStore::append_with_record(AuditRecord* event)
{
    if (!event) return AuditResult::Invalid;
    auto raw = encode(*event);
    const auto result = journal_.append(&raw);
    event->id = raw.id;
    return result;
}
AuditResult AuditStore::append_ota_once(AuditRecord* event, bool* inserted)
{
    if (!event || !event->ota || !event->ota->attempt_id || !inserted) return AuditResult::Invalid;
    auto raw = encode(*event);
    const auto result = journal_.append_once(&raw, same_ota, inserted);
    event->id = raw.id;
    return result;
}
AuditResult AuditStore::read_after(AuditCursor after, size_t limit, AuditPage* page)
{
    if (!page) return AuditResult::Invalid;
    page->events.clear();
    const auto sink = [](const event_journal::Record& raw, void* context) {
        static_cast<AuditPage*>(context)->events.push_back(decode(raw));
    };
    const auto reserve = [](size_t count, void* context) { static_cast<AuditPage*>(context)->events.reserve(count); };
    return journal_.visit_after(after, limit, sink, reserve, page, &page->next_after, &page->has_more);
}
AuditResult AuditStore::clear() { return journal_.clear(); }

#ifdef ESP_PLATFORM
EspAuditStorage::EspAuditStorage()
    : partition_(esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "audit")) {}
size_t EspAuditStorage::size() const { return partition_ == nullptr ? 0 : partition_->size; }
AuditResult EspAuditStorage::read(size_t offset, void* data, size_t size) const
{
    return partition_ != nullptr && esp_partition_read(partition_, offset, data, size) == ESP_OK ? AuditResult::Ok : AuditResult::Unavailable;
}
AuditResult EspAuditStorage::write(size_t offset, const void* data, size_t size)
{
    return partition_ != nullptr && esp_partition_write(partition_, offset, data, size) == ESP_OK ? AuditResult::Ok : AuditResult::Unavailable;
}
AuditResult EspAuditStorage::erase(size_t offset, size_t size)
{
    return partition_ != nullptr && esp_partition_erase_range(partition_, offset, size) == ESP_OK ? AuditResult::Ok : AuditResult::Unavailable;
}
#endif
}
