#include "audit_event_format.hpp"
#include "event_journal/events.hpp"
#include "gate_event_catalog.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {
using namespace fg;

static_assert(static_cast<unsigned>(AuditType::Access) == 0);
static_assert(static_cast<unsigned>(AuditType::Door) == 7);
static_assert(static_cast<unsigned>(AuditResultCode::Granted) == 0);
static_assert(static_cast<unsigned>(AuditResultCode::Opened) == 5);
static_assert(static_cast<unsigned>(AuditResultCode::Closed) == 6);
static_assert(static_cast<unsigned>(AuditSource::Fingerprint) == 0);
static_assert(static_cast<unsigned>(AuditSource::DoorSensor) == 4);

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

AuditRecord access_record()
{
    AuditRecord record;
    record.type = AuditType::Access;
    record.result = AuditResultCode::Granted;
    record.source = AuditSource::Fingerprint;
    record.id = {7, 42};
    record.elapsed_ms = 1234;
    record.slot = 9;
    return record;
}

void test_existing_access_fields_keep_their_wire_types()
{
    const AuditRecord record = access_record();
    const std::string rest = audit_event_rest_json(record);
    const std::string sse = audit_event_sse_frame(record);

    require(rest.find("\"id\":\"7:42\"") != std::string::npos, "REST ID remains opaque");
    require(rest.find("\"type\":0") != std::string::npos, "REST type remains numeric");
    require(rest.find("\"result\":0") != std::string::npos, "REST result remains numeric");
    require(rest.find("\"source\":0") != std::string::npos, "REST source remains numeric");
    require(rest.find("\"event_code\":32769") != std::string::npos, "legacy access maps to gate catalog");
    require(rest.find("\"reason_code\":0") != std::string::npos, "unknown reason is explicit");
    require(sse.find("\"type\":\"access\"") != std::string::npos, "SSE type remains string");
    require(sse.find("\"result\":\"granted\"") != std::string::npos, "SSE result remains string");
    require(sse.find("\"source\":0") != std::string::npos, "SSE source remains numeric");
    require(rest.find("\"timestamp_ms\":null") != std::string::npos, "legacy UTC remains nullable in REST");
    require(sse.find("\"timestamp_ms\":null") != std::string::npos, "legacy UTC remains nullable in SSE");
}

void test_timestamp_is_additive_and_numeric_when_known()
{
    AuditRecord record = access_record();
    record.timestamp_ms = 1700000000123;
    const std::string rest = audit_event_rest_json(record);
    const std::string sse = audit_event_sse_frame(record);
    require(rest.find("\"timestamp_ms\":1700000000123") != std::string::npos, "REST emits known UTC timestamp");
    require(sse.find("\"timestamp_ms\":1700000000123") != std::string::npos, "SSE emits known UTC timestamp");
}

void test_door_fields_include_persisted_elapsed_time()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit storage");
    AuditRecord record;
    record.type = AuditType::Door;
    record.result = AuditResultCode::Opened;
    record.source = AuditSource::DoorSensor;
    record.elapsed_ms = 456789;
    require(store.append(record) == AuditResult::Ok, "persist door event");
    AuditPage page;
    require(store.read_after({}, 1, &page) == AuditResult::Ok && page.events.size() == 1, "read persisted door event");

    const std::string rest = audit_event_rest_json(page.events.front());
    const std::string sse = audit_event_sse_frame(page.events.front());
    for (const std::string* json : {&rest, &sse}) {
        require(json->find("\"id\":\"1:1\"") != std::string::npos, "door ID is opaque");
        require(json->find("\"event\":\"door.opened\"") != std::string::npos, "door event is semantic");
        require(json->find("\"source_name\":\"door_sensor\"") != std::string::npos, "door source is semantic");
        require(json->find("\"door_state\":\"open\"") != std::string::npos, "door state is present");
        require(json->find("\"elapsed_ms\":456789") != std::string::npos, "persisted elapsed time is present");
    }
    require(sse.find("event: door.opened\n") != std::string::npos, "SSE event line matches payload");
}

void test_gate_pulse_event_is_distinct()
{
    AuditRecord record;
    record.type = AuditType::GatePulse;
    record.result = AuditResultCode::Accepted;
    require(audit_event_rest_json(record).find("\"event\":\"gate_pulse.accepted\"") != std::string::npos,
            "pulse setting has a distinct retained audit event");
}

void test_incomplete_ota_has_no_complete_image_digest()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit storage");
    AuditRecord record;
    record.ota = OtaAuditDetails{9, 2048, {}, false};
    require(store.append(record) == AuditResult::Ok, "persist interrupted OTA event");
    AuditPage page;
    require(store.read_after({}, 1, &page) == AuditResult::Ok && page.events.size() == 1 &&
            page.events[0].ota && !page.events[0].ota->digest_valid, "incomplete digest stays invalid after reboot storage read");
    require(audit_event_rest_json(page.events[0]).find("\"sha256\":null") != std::string::npos,
            "incomplete transfer cannot report a full-image SHA-256");
}
}

int main()
{
    test_existing_access_fields_keep_their_wire_types();
    test_timestamp_is_additive_and_numeric_when_known();
    test_door_fields_include_persisted_elapsed_time();
    test_gate_pulse_event_is_distinct();
    test_incomplete_ota_has_no_complete_image_digest();
    return EXIT_SUCCESS;
}
