#include "audit_store.hpp"
#include "audit_event_catalog.hpp"
#include "event_journal/codec.hpp"

namespace fg {
namespace {
constexpr uint32_t kOtaMagic = 0x41544f46;
constexpr uint16_t kExtensionVersion = 1;
constexpr size_t kOtaOffset = 176;

template <typename T> T get(const uint8_t* bytes, size_t offset)
{
    T value = 0;
    for (size_t index = 0; index < sizeof(T); ++index) value |= static_cast<T>(bytes[offset + index]) << (index * 8U);
    return value;
}

event_journal::Record encode(const AuditRecord& event)
{
    event_journal::Event value;
    value.type = static_cast<uint8_t>(event.type);
    value.result = static_cast<uint8_t>(event.result);
    value.source = static_cast<uint8_t>(event.source);
    value.slot = event.slot;
    value.elapsed_ms = event.elapsed_ms;
    value.timestamp_ms = event.timestamp_ms;
    if (event.ota) value.ota = event_journal::OtaDetails{event.ota->attempt_id, event.ota->image_size,
                                                         event.ota->sha256, event.ota->digest_valid};
    value.name = event.name;
    value.request_id = event.request_id;
    value.event_code = event.event_code;
    value.reason_code = event.reason_code;
    return event_journal::encode_event(value);
}

AuditRecord decode(const event_journal::Record& raw)
{
    const auto value = event_journal::decode_event(raw);
    AuditRecord event;
    event.id = value.id;
    event.type = static_cast<AuditType>(value.type);
    event.result = static_cast<AuditResultCode>(value.result);
    event.source = static_cast<AuditSource>(value.source);
    event.slot = value.slot;
    event.elapsed_ms = value.elapsed_ms;
    event.timestamp_ms = value.timestamp_ms;
    if (value.ota) event.ota = OtaAuditDetails{value.ota->attempt_id, value.ota->image_size,
                                               value.ota->sha256, value.ota->digest_valid};
    event.name = value.name;
    event.request_id = value.request_id;
    event.event_code = value.event_code;
    event.reason_code = value.reason_code;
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
    return read_page(after, limit, page, false);
}
AuditResult AuditStore::read_before(AuditCursor before, size_t limit, AuditPage* page)
{
    return read_page(before, limit, page, true);
}
AuditResult AuditStore::read_snapshot(const Snapshot& snapshot, AuditCursor after, size_t limit, AuditPage* page)
{
    if (!page) return AuditResult::Invalid;
    page->events.clear();
    const auto sink = [](const event_journal::Record& raw, void* context) {
        static_cast<AuditPage*>(context)->events.push_back(decode(raw));
    };
    const auto reserve = [](size_t count, void* context) { static_cast<AuditPage*>(context)->events.reserve(count); };
    return journal_.visit_snapshot_after(snapshot, after, limit, sink, reserve, page, &page->next_after, &page->has_more);
}
AuditResult AuditStore::read_page(AuditCursor cursor, size_t limit, AuditPage* page, bool reverse)
{
    if (!page) return AuditResult::Invalid;
    page->events.clear();
    const auto sink = [](const event_journal::Record& raw, void* context) {
        static_cast<AuditPage*>(context)->events.push_back(decode(raw));
    };
    const auto reserve = [](size_t count, void* context) { static_cast<AuditPage*>(context)->events.reserve(count); };
    return reverse ? journal_.visit_before(cursor, limit, sink, reserve, page, &page->next_after, &page->has_more) :
                     journal_.visit_after(cursor, limit, sink, reserve, page, &page->next_after, &page->has_more);
}
AuditResult AuditStore::clear() { return journal_.clear(); }

}
