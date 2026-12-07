#include "config_store.hpp"
#include "mqtt_settings.hpp"

#include <algorithm>
#include <cctype>

namespace fg {
namespace {
constexpr char kWifiKey[] = "wifi";
constexpr char kRollbackKey[] = "wifi_rollback";
constexpr char kApPasswordKey[] = "ap_password";
constexpr char kDoorSensorKey[] = "door_sensor";
constexpr char kGatePulseKey[] = "gate_pulse_ms";
constexpr char kNtpServerKey[] = "ntp_server";
constexpr char kMqttKey[] = "mqtt_settings";
constexpr char kDefaultApPassword[] = "fingergate";
constexpr char kDefaultNtpServer[] = "pool.ntp.org";
constexpr uint8_t kVersion = 1;
constexpr uint8_t kGatePulseVersion = 1;
constexpr uint8_t kNtpServerVersion = 1;
constexpr uint8_t kMqttVersion = 1;

StoreResult convert(device_network::SettingsResult result)
{
    switch (result) {
    case device_network::SettingsResult::Ok: return StoreResult::Ok;
    case device_network::SettingsResult::NotFound: return StoreResult::NotFound;
    case device_network::SettingsResult::Corrupt: return StoreResult::Corrupt;
    case device_network::SettingsResult::Failed: return StoreResult::Failed;
    }
    return StoreResult::Failed;
}

bool confirmed_put(KeyValueStore& storage, const char* key, const std::vector<uint8_t>& bytes)
{
    const auto result = storage.put(key, bytes);
    if (result == StoreResult::Ok) return true;
    std::vector<uint8_t> observed;
    return storage.get(key, &observed) == StoreResult::Ok && observed == bytes;
}

bool append_string(std::vector<uint8_t>* bytes, const std::string& value)
{
    if (value.size() > UINT8_MAX) return false;
    bytes->push_back(static_cast<uint8_t>(value.size()));
    bytes->insert(bytes->end(), value.begin(), value.end());
    return true;
}

bool read_string(const std::vector<uint8_t>& bytes, size_t* offset, std::string* value)
{
    if (*offset >= bytes.size()) return false;
    const size_t size = bytes[(*offset)++];
    if (size > bytes.size() - *offset) return false;
    value->assign(reinterpret_cast<const char*>(bytes.data() + *offset), size);
    *offset += size;
    return true;
}

bool valid_hostname(const std::string& server)
{
    size_t label_start = 0;
    while (label_start < server.size()) {
        const size_t label_end = server.find('.', label_start);
        const size_t length = (label_end == std::string::npos ? server.size() : label_end) - label_start;
        if (!length || length > 63 || server[label_start] == '-' || server[label_start + length - 1] == '-') return false;
        for (size_t index = label_start; index < label_start + length; ++index) {
            const unsigned char character = server[index];
            if (!(std::isalnum(character) || character == '-')) return false;
        }
        if (label_end == std::string::npos) return true;
        label_start = label_end + 1;
    }
    return false;
}

bool valid_ipv4(const std::string& server, bool allow_leading_zeroes = true)
{
    size_t offset = 0;
    for (unsigned part = 0; part < 4; ++part) {
        const size_t end = server.find('.', offset);
        const size_t length = (end == std::string::npos ? server.size() : end) - offset;
        if (!length || length > 3 || (!allow_leading_zeroes && length > 1 && server[offset] == '0')) return false;
        unsigned value = 0;
        for (size_t index = offset; index < offset + length; ++index) {
            if (!std::isdigit(static_cast<unsigned char>(server[index]))) return false;
            value = value * 10 + static_cast<unsigned>(server[index] - '0');
        }
        if (value > 255 || (part == 3 ? end != std::string::npos : end == std::string::npos)) return false;
        offset = end + 1;
    }
    return true;
}

bool valid_ipv6(const std::string& server)
{
    const size_t compression = server.find("::");
    if (compression != std::string::npos && server.find("::", compression + 2) != std::string::npos) return false;
    const auto parse_side = [&](size_t offset, size_t limit, bool allow_ipv4, unsigned* groups) {
        while (offset < limit) {
            const size_t end = std::min(server.find(':', offset), limit);
            const size_t length = end - offset;
            if (!length) return false;
            const size_t dot = server.find('.', offset);
            if (dot < end) {
                if (!allow_ipv4 || end != limit || !valid_ipv4(server.substr(offset, length), false)) return false;
                *groups += 2;
            } else {
                if (length > 4) return false;
                for (size_t index = offset; index < end; ++index)
                    if (!std::isxdigit(static_cast<unsigned char>(server[index]))) return false;
                ++*groups;
            }
            offset = end + 1;
        }
        return true;
    };
    unsigned groups = 0;
    if (compression == std::string::npos)
        return server.front() != ':' && server.back() != ':' && parse_side(0, server.size(), true, &groups) && groups == 8;
    if (server.back() == ':' && compression + 2 != server.size()) return false;
    return parse_side(0, compression, false, &groups) &&
           parse_side(compression + 2, server.size(), true, &groups) && groups < 8;
}

}

bool valid_ntp_server(const std::string& server)
{
    if (server.empty() || server.size() > 253) return false;
    if (server.find(':') != std::string::npos) return valid_ipv6(server);
    bool numeric = true;
    for (const unsigned char character : server) {
        if (character != '.' && !std::isdigit(character)) {
            numeric = false;
            break;
        }
    }
    return numeric ? valid_ipv4(server) : valid_hostname(server);
}

bool should_start_provisioning(StoreResult result) { return result == StoreResult::NotFound; }

ConfigStore::ConfigStore(KeyValueStore& storage)
    : storage_(storage), network_(storage, network_latch_, {kWifiKey, kRollbackKey, kApPasswordKey, kDefaultApPassword},
                                 device_network::DurabilityPolicy::LegacyReadback) {}

StoreResult ConfigStore::save_wifi(const WifiCredentials& credentials) { return convert(network_.save_wifi(credentials)); }
StoreResult ConfigStore::load_wifi(WifiCredentials* credentials) const { return convert(network_.load_wifi(credentials)); }
StoreResult ConfigStore::save_ap_password(const std::string& password) { return convert(network_.save_ap_password(password)); }
StoreResult ConfigStore::load_ap_password(std::string* password, bool* custom) const { return convert(network_.load_ap_password(password, custom)); }

StoreResult ConfigStore::save_door_sensor(const DoorSensorConfig& config)
{
    const std::vector<uint8_t> bytes{kVersion, static_cast<uint8_t>(config.enabled), static_cast<uint8_t>(config.normally_closed)};
    return confirmed_put(storage_, kDoorSensorKey, bytes) ? StoreResult::Ok : StoreResult::Failed;
}

StoreResult ConfigStore::load_door_sensor(DoorSensorConfig* config) const
{
    if (!config) return StoreResult::Corrupt;
    std::vector<uint8_t> bytes;
    const StoreResult result = storage_.get(kDoorSensorKey, &bytes);
    if (result == StoreResult::NotFound) {
        *config = {};
        return StoreResult::Ok;
    }
    if (result != StoreResult::Ok) return result;
    if (bytes.size() != 3 || bytes[0] != kVersion || bytes[1] > 1 || bytes[2] > 1) return StoreResult::Corrupt;
    *config = {bytes[1] != 0, bytes[2] != 0};
    return StoreResult::Ok;
}

StoreResult ConfigStore::save_gate_pulse_ms(uint32_t milliseconds)
{
    if (!valid_gate_pulse_ms(milliseconds)) return StoreResult::Corrupt;
    const std::vector<uint8_t> bytes{kGatePulseVersion, static_cast<uint8_t>(milliseconds),
                                     static_cast<uint8_t>(milliseconds >> 8)};
    return confirmed_put(storage_, kGatePulseKey, bytes) ? StoreResult::Ok : StoreResult::Failed;
}

StoreResult ConfigStore::load_gate_pulse_ms(uint32_t* milliseconds) const
{
    if (!milliseconds) return StoreResult::Corrupt;
    *milliseconds = kDefaultGatePulseMs;
    std::vector<uint8_t> bytes;
    const StoreResult result = storage_.get(kGatePulseKey, &bytes);
    if (result == StoreResult::NotFound) return result;
    if (result != StoreResult::Ok) return result;
    if (bytes.size() != 3 || bytes[0] != kGatePulseVersion) return StoreResult::Corrupt;
    const uint32_t loaded = static_cast<uint32_t>(bytes[1]) | (static_cast<uint32_t>(bytes[2]) << 8);
    if (!valid_gate_pulse_ms(loaded)) return StoreResult::Corrupt;
    *milliseconds = loaded;
    return StoreResult::Ok;
}

StoreResult ConfigStore::save_ntp_server(const std::string& server)
{
    if (!valid_ntp_server(server)) return StoreResult::Corrupt;
    std::vector<uint8_t> bytes{kNtpServerVersion};
    if (!append_string(&bytes, server)) return StoreResult::Corrupt;
    return storage_.put(kNtpServerKey, bytes) == StoreResult::Ok ? StoreResult::Ok : StoreResult::Failed;
}

StoreResult ConfigStore::load_ntp_server(std::string* server) const
{
    if (!server) return StoreResult::Corrupt;
    *server = kDefaultNtpServer;
    std::vector<uint8_t> bytes;
    const StoreResult result = storage_.get(kNtpServerKey, &bytes);
    if (result == StoreResult::NotFound) return result;
    if (result != StoreResult::Ok) return result;
    size_t offset = 1;
    std::string candidate;
    if (bytes.empty() || bytes[0] != kNtpServerVersion || !read_string(bytes, &offset, &candidate) ||
        offset != bytes.size() || !valid_ntp_server(candidate)) return StoreResult::Corrupt;
    *server = std::move(candidate);
    return StoreResult::Ok;
}

StoreResult ConfigStore::save_mqtt(const MqttSettings& settings)
{
    if (!valid_mqtt_settings(settings)) return StoreResult::Corrupt;
    std::vector<uint8_t> bytes{kMqttVersion, static_cast<uint8_t>(settings.enabled), static_cast<uint8_t>(settings.port),
                               static_cast<uint8_t>(settings.port >> 8)};
    if (!append_string(&bytes, settings.host) || !append_string(&bytes, settings.username) ||
        !append_string(&bytes, settings.password) || !append_string(&bytes, settings.topic_prefix)) return StoreResult::Corrupt;
    return storage_.put(kMqttKey, bytes) == StoreResult::Ok ? StoreResult::Ok : StoreResult::Failed;
}

StoreResult ConfigStore::load_mqtt(MqttSettings* settings) const
{
    if (!settings) return StoreResult::Corrupt;
    std::vector<uint8_t> bytes;
    const StoreResult result = storage_.get(kMqttKey, &bytes);
    if (result == StoreResult::NotFound) {
        *settings = {};
        return result;
    }
    if (result != StoreResult::Ok) return result;
    if (bytes.size() < 4 || bytes[0] != kMqttVersion || bytes[1] > 1) return StoreResult::Corrupt;
    size_t offset = 4;
    MqttSettings candidate;
    candidate.enabled = bytes[1] != 0;
    candidate.port = static_cast<uint16_t>(bytes[2]) | (static_cast<uint16_t>(bytes[3]) << 8);
    if (!read_string(bytes, &offset, &candidate.host) || !read_string(bytes, &offset, &candidate.username) ||
        !read_string(bytes, &offset, &candidate.password) || !read_string(bytes, &offset, &candidate.topic_prefix) ||
        offset != bytes.size() || !valid_mqtt_settings(candidate)) return StoreResult::Corrupt;
    *settings = std::move(candidate);
    return StoreResult::Ok;
}
}
