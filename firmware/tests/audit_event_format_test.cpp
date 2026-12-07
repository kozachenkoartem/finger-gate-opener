#include "audit_event_format.hpp"
#include "event_journal/events.hpp"
#include "gate_event_catalog.hpp"

#include <cstdlib>
#include <algorithm>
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

void test_mqtt_event_envelope_is_public_and_preserves_the_journal_id()
{
    AuditRecord record = access_record();
    const std::string secret = "mqtt-password";
    std::copy(secret.begin(), secret.end(), record.request_id.begin());
    const std::string mqtt = audit_event_mqtt_json(record);

    require(mqtt.find("\"id\":\"7:42\"") != std::string::npos, "MQTT event ID uses the persisted cursor");
    require(mqtt.find("\"event\":\"access.granted\"") != std::string::npos, "MQTT event keeps the access meaning");
    require(mqtt.find("\"timestamp_ms\":null") != std::string::npos, "MQTT unknown UTC stays null");
    require(mqtt.find(secret) == std::string::npos, "MQTT event redacts irrelevant private fields");
}

void test_mqtt_distinguishes_fingerprint_access_from_accepted_hub_gate_command()
{
    AuditRecord access = access_record();
    AuditRecord hub;
    hub.type = AuditType::Gate;
    hub.result = AuditResultCode::Accepted;
    hub.source = AuditSource::Hub;

    const std::string access_mqtt = audit_event_mqtt_json(access);
    const std::string hub_mqtt = audit_event_mqtt_json(hub);
    require(access_mqtt.find("\"event\":\"access.granted\"") != std::string::npos,
            "fingerprint recognition remains an access event");
    require(hub_mqtt.find("\"event\":\"gate.accepted\"") != std::string::npos,
            "hub gate acceptance remains distinct from fingerprint recognition");
    require(hub_mqtt.find("passage") == std::string::npos,
            "accepted gate command does not claim a physical passage without contact confirmation");
}

void test_mqtt_envelope_has_public_semantic_schema_for_known_and_unknown_events()
{
    AuditRecord known = access_record();
    const std::string known_json = audit_event_mqtt_json(known);
    require(known_json.find("\"type\":\"access\"") != std::string::npos, "known MQTT event has public type");
    require(known_json.find("\"result\":\"granted\"") != std::string::npos, "known MQTT event has public result");
    require(known_json.find("\"source\":\"fingerprint\"") != std::string::npos, "known MQTT event has public source");

    AuditRecord unknown = known;
    unknown.event_code = 0xeeee;
    unknown.type = static_cast<AuditType>(255);
    unknown.result = static_cast<AuditResultCode>(255);
    unknown.source = static_cast<AuditSource>(255);
    const std::string unknown_json = audit_event_mqtt_json(unknown);
    require(unknown_json.find("\"type\":\"unknown\"") != std::string::npos, "unknown MQTT event keeps unknown type");
    require(unknown_json.find("\"result\":\"unknown\"") != std::string::npos, "unknown MQTT event keeps unknown result");
    require(unknown_json.find("\"source\":\"unknown\"") != std::string::npos, "unknown MQTT event keeps unknown source");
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
    record.type = AuditType::System;
    record.result = AuditResultCode::Failed;
    record.source = AuditSource::Admin;
    record.ota = OtaAuditDetails{9, 2048, {}, false};
    require(store.append(record) == AuditResult::Ok, "persist interrupted OTA event");
    AuditPage page;
    require(store.read_after({}, 1, &page) == AuditResult::Ok && page.events.size() == 1 &&
            page.events[0].ota && !page.events[0].ota->digest_valid, "incomplete digest stays invalid after reboot storage read");
    require(audit_event_rest_json(page.events[0]).find("\"sha256\":null") != std::string::npos,
            "incomplete transfer cannot report a full-image SHA-256");
}

void test_unknown_fields_are_redacted_from_rest_and_sse()
{
    AuditRecord record = access_record();
    record.event_code = 0xeeee;
    const std::string secret = "<img src=x onerror=alert(1)>secret";
    std::copy(secret.begin(), secret.end(), record.name.begin());
    std::copy(secret.begin(), secret.end(), record.request_id.begin());
    record.ota = OtaAuditDetails{9, 2048, {}};
    for (const auto& json : {audit_event_rest_json(record), audit_event_sse_frame(record)}) {
        require(json.find(secret) == std::string::npos, "unknown event private fields are redacted");
        require(json.find("\"ota\":null") != std::string::npos, "unknown event OTA fields are redacted");
        require(json.find("\"event_code\":61166") != std::string::npos, "unknown event code remains visible");
    }
}

void test_known_name_is_escaped_and_invalid_utf8_is_redacted()
{
    AuditRecord record = access_record();
    const std::string unsafe = "\"<img src=x onerror=alert(1)>";
    std::copy(unsafe.begin(), unsafe.end(), record.name.begin());
    require(audit_event_rest_json(record).find("\\\"<img") != std::string::npos, "known field is JSON-escaped");
    record.name.fill(0);
    record.name[0] = static_cast<char>(0xff);
    require(audit_event_rest_json(record).find("\"name\":\"\"") != std::string::npos, "invalid UTF-8 is redacted");
}

void test_unknown_values_are_not_given_a_known_meaning()
{
    AuditRecord record;
    record.event_code = 0xeeee;
    record.type = static_cast<AuditType>(255);
    record.result = static_cast<AuditResultCode>(255);
    record.source = static_cast<AuditSource>(255);
    const auto json = audit_event_rest_json(record);
    require(json.find("\"type_name\":\"unknown\"") != std::string::npos, "unknown type stays unknown");
    require(json.find("\"result_name\":\"unknown\"") != std::string::npos, "unknown result stays unknown");
    require(json.find("\"source_name\":\"unknown\"") != std::string::npos, "unknown source stays unknown");
    record.type = AuditType::Door;
    record.result = AuditResultCode::Opened;
    const auto unknown = audit_event_rest_json(record);
    require(unknown.find("\"door_state\":\"unknown\"") != std::string::npos,
            "unknown event is not asserted to be a door opening");
    require(unknown.find("\"event\":\"unknown\"") != std::string::npos,
            "unknown code is not assigned a known event name");
}
}

int main()
{
    test_existing_access_fields_keep_their_wire_types();
    test_timestamp_is_additive_and_numeric_when_known();
    test_mqtt_event_envelope_is_public_and_preserves_the_journal_id();
    test_mqtt_distinguishes_fingerprint_access_from_accepted_hub_gate_command();
    test_mqtt_envelope_has_public_semantic_schema_for_known_and_unknown_events();
    test_door_fields_include_persisted_elapsed_time();
    test_gate_pulse_event_is_distinct();
    test_incomplete_ota_has_no_complete_image_digest();
    test_unknown_fields_are_redacted_from_rest_and_sse();
    test_known_name_is_escaped_and_invalid_utf8_is_redacted();
    test_unknown_values_are_not_given_a_known_meaning();
    return EXIT_SUCCESS;
}
