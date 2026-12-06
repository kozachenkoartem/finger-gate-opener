#include "config_store.hpp"
#include "mqtt_settings.hpp"

namespace fg {
namespace {
constexpr char kWifiKey[] = "wifi";
constexpr char kRollbackKey[] = "wifi_rollback";
constexpr char kApPasswordKey[] = "ap_password";
constexpr char kDoorSensorKey[] = "door_sensor";
constexpr char kGatePulseKey[] = "gate_pulse_ms";
constexpr char kMqttKey[] = "mqtt_settings";
constexpr char kDefaultApPassword[] = "fingergate";
constexpr uint8_t kVersion = 1;
constexpr uint8_t kGatePulseVersion = 1;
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
