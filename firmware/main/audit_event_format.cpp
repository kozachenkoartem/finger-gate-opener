#include "audit_event_format.hpp"
#include "audit_event_catalog.hpp"
#include "device_web/json.hpp"

#include <algorithm>

namespace fg {
namespace {

std::string json_string(const std::string& value)
{
    return device_web::json_quote(value);
}

const char* type_name(AuditType type)
{
    constexpr const char* kTypes[] = {"access", "enrollment", "user", "authentication", "network", "gate", "system", "door", "gate_pulse"};
    const size_t index = static_cast<size_t>(type);
    return index < std::size(kTypes) ? kTypes[index] : "unknown";
}

const char* result_name(AuditResultCode result)
{
    constexpr const char* kResults[] = {"granted", "rejected", "accepted", "failed", "cleared", "opened", "closed"};
    const size_t index = static_cast<size_t>(result);
    return index < std::size(kResults) ? kResults[index] : "unknown";
}

const char* source_name(AuditSource source)
{
    constexpr const char* kSources[] = {"fingerprint", "admin", "hub", "device", "door_sensor"};
    const size_t index = static_cast<size_t>(source);
    return index < std::size(kSources) ? kSources[index] : "unknown";
}

std::string text(const std::array<char, 64>& value)
{
    const std::string result{value.data(), std::find(value.begin(), value.end(), '\0')};
    return device_web::valid_utf8(result) ? result : std::string{};
}

std::string id(const AuditRecord& record)
{
    return std::to_string(record.id.epoch) + ":" + std::to_string(record.id.sequence);
}

const char* door_state(const AuditRecord& record)
{
    if (audit_event_code(record) != static_cast<uint16_t>(GateEvent::Door)) return "unknown";
    if (record.result == AuditResultCode::Opened) return "open";
    if (record.result == AuditResultCode::Closed) return "closed";
    return "unknown";
}

std::string event_name(const AuditRecord& record)
{
    const auto code = audit_event_code(record);
    switch (code) {
    case static_cast<uint16_t>(event_journal::CommonEvent::Authentication):
    case static_cast<uint16_t>(event_journal::CommonEvent::Network):
    case static_cast<uint16_t>(event_journal::CommonEvent::System):
    case static_cast<uint16_t>(event_journal::CommonEvent::Startup):
    case static_cast<uint16_t>(event_journal::CommonEvent::NetworkLost):
    case static_cast<uint16_t>(event_journal::CommonEvent::NetworkRestored):
    case static_cast<uint16_t>(event_journal::CommonEvent::OtaPrepared):
    case static_cast<uint16_t>(event_journal::CommonEvent::OtaConfirmed):
    case static_cast<uint16_t>(event_journal::CommonEvent::OtaFailed):
    case static_cast<uint16_t>(event_journal::CommonEvent::OtaRecoveryUnconfirmed):
    case static_cast<uint16_t>(GateEvent::Access):
    case static_cast<uint16_t>(GateEvent::Enrollment):
    case static_cast<uint16_t>(GateEvent::User):
    case static_cast<uint16_t>(GateEvent::Gate):
    case static_cast<uint16_t>(GateEvent::Door):
    case static_cast<uint16_t>(GateEvent::GatePulse):
        break;
    default:
        return "unknown";
    }
    return std::string(type_name(record.type)) + "." + result_name(record.result);
}

std::string common_json(const AuditRecord& record)
{
    const auto code = audit_event_code(record);
    const bool user_event = code == static_cast<uint16_t>(GateEvent::Access) ||
                            code == static_cast<uint16_t>(GateEvent::Enrollment) ||
                            code == static_cast<uint16_t>(GateEvent::User) ||
                            (code == static_cast<uint16_t>(GateEvent::Gate) && record.source == AuditSource::Fingerprint);
    const bool hub_event = code == static_cast<uint16_t>(GateEvent::Gate) && record.source == AuditSource::Hub;
    const bool ota_event = code == static_cast<uint16_t>(event_journal::CommonEvent::OtaPrepared) ||
                           code == static_cast<uint16_t>(event_journal::CommonEvent::OtaConfirmed) ||
                           code == static_cast<uint16_t>(event_journal::CommonEvent::OtaFailed) ||
                           code == static_cast<uint16_t>(event_journal::CommonEvent::OtaRecoveryUnconfirmed);
    std::string ota = "null";
    if (ota_event && record.ota) {
        constexpr char kHex[] = "0123456789abcdef";
        std::string digest;
        digest.reserve(64);
        for (const auto byte : record.ota->sha256) {
            digest += kHex[byte >> 4];
            digest += kHex[byte & 0x0f];
        }
        ota = "{\"attempt_id\":" + json_string(std::to_string(record.ota->attempt_id)) +
            ",\"image_size\":" + std::to_string(record.ota->image_size) + ",\"sha256\":" +
            (record.ota->digest_valid ? json_string(digest) : "null") + "}";
    }
    return "\"id\":" + json_string(id(record)) + ",\"event\":" + json_string(event_name(record)) +
        ",\"event_code\":" + std::to_string(code) +
        ",\"reason_code\":" + std::to_string(record.reason_code) +
        ",\"source_name\":" + json_string(source_name(record.source)) + ",\"door_state\":" +
        json_string(door_state(record)) + ",\"elapsed_ms\":" + std::to_string(record.elapsed_ms) +
        ",\"timestamp_ms\":" + (record.timestamp_ms ? std::to_string(*record.timestamp_ms) : "null") +
        ",\"slot\":" + std::to_string(user_event ? record.slot : 0) + ",\"name\":" + json_string(user_event ? text(record.name) : "") +
        ",\"request_id\":" + json_string(hub_event ? text(record.request_id) : "") + ",\"ota\":" + ota;
}

}

std::string audit_event_rest_json(const AuditRecord& record)
{
    return "{" + common_json(record) + ",\"type\":" + std::to_string(static_cast<unsigned>(record.type)) +
        ",\"type_name\":" + json_string(type_name(record.type)) + ",\"result\":" +
        std::to_string(static_cast<unsigned>(record.result)) + ",\"result_name\":" +
        json_string(result_name(record.result)) + ",\"source\":" + std::to_string(static_cast<unsigned>(record.source)) + "}";
}

std::string audit_event_sse_frame(const AuditRecord& record)
{
    return "id: " + id(record) + "\n" + "event: " + event_name(record) + "\n" + "data: {" + common_json(record) +
        ",\"type\":" + json_string(type_name(record.type)) + ",\"result\":" + json_string(result_name(record.result)) +
        ",\"source\":" + std::to_string(static_cast<unsigned>(record.source)) + "}\n\n";
}

std::string audit_event_mqtt_json(const AuditRecord& record)
{
    return "{" + common_json(record) + ",\"type\":" + json_string(type_name(record.type)) +
        ",\"result\":" + json_string(result_name(record.result)) + ",\"source\":" +
        json_string(source_name(record.source)) + "}";
}

}
