#include "audit_event_format.hpp"
#include "audit_event_catalog.hpp"

#include <algorithm>

namespace fg {
namespace {

std::string json_string(const std::string& value)
{
    std::string escaped{"\""};
    constexpr char kHex[] = "0123456789abcdef";
    for (const unsigned char character : value) {
        if (character == '\\') escaped += "\\\\";
        else if (character == '"') escaped += "\\\"";
        else if (character < 0x20) {
            escaped += "\\u00";
            escaped += kHex[character >> 4];
            escaped += kHex[character & 0x0f];
        } else escaped += static_cast<char>(character);
    }
    return escaped + '"';
}

const char* type_name(AuditType type)
{
    constexpr const char* kTypes[] = {"access", "enrollment", "user", "authentication", "network", "gate", "system", "door", "gate_pulse"};
    const size_t index = static_cast<size_t>(type);
    return index < std::size(kTypes) ? kTypes[index] : "system";
}

const char* result_name(AuditResultCode result)
{
    constexpr const char* kResults[] = {"granted", "rejected", "accepted", "failed", "cleared", "opened", "closed"};
    const size_t index = static_cast<size_t>(result);
    return index < std::size(kResults) ? kResults[index] : "failed";
}

const char* source_name(AuditSource source)
{
    constexpr const char* kSources[] = {"fingerprint", "admin", "hub", "device", "door_sensor"};
    const size_t index = static_cast<size_t>(source);
    return index < std::size(kSources) ? kSources[index] : "device";
}

std::string text(const std::array<char, 64>& value)
{
    return {value.data(), std::find(value.begin(), value.end(), '\0')};
}

std::string id(const AuditRecord& record)
{
    return std::to_string(record.id.epoch) + ":" + std::to_string(record.id.sequence);
}

const char* door_state(const AuditRecord& record)
{
    if (record.type != AuditType::Door) return "unknown";
    return record.result == AuditResultCode::Opened ? "open" : "closed";
}

std::string event_name(const AuditRecord& record)
{
    return std::string(type_name(record.type)) + "." + result_name(record.result);
}

std::string common_json(const AuditRecord& record)
{
    std::string ota = "null";
    if (record.ota) {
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
        ",\"event_code\":" + std::to_string(audit_event_code(record)) +
        ",\"reason_code\":" + std::to_string(record.reason_code) +
        ",\"source_name\":" + json_string(source_name(record.source)) + ",\"door_state\":" +
        json_string(door_state(record)) + ",\"elapsed_ms\":" + std::to_string(record.elapsed_ms) +
        ",\"timestamp_ms\":" + (record.timestamp_ms ? std::to_string(*record.timestamp_ms) : "null") +
        ",\"slot\":" + std::to_string(record.slot) + ",\"name\":" + json_string(text(record.name)) +
        ",\"request_id\":" + json_string(text(record.request_id)) + ",\"ota\":" + ota;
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

}
