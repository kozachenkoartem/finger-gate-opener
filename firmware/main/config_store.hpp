#pragma once

#include "provisioning_state.hpp"
#include "door_sensor.hpp"
#include "gate_pulse.hpp"
#include "user_store.hpp"
#include "device_network/persistent_settings.hpp"

namespace fg {

struct MqttSettings;

bool should_start_provisioning(StoreResult credentials_result);
bool valid_ntp_server(const std::string& server);
using device_network::valid_wifi_credentials;
using device_network::valid_ap_password;

class ConfigStore {
public:
    explicit ConfigStore(KeyValueStore& storage);

    StoreResult save_wifi(const WifiCredentials& credentials);
    StoreResult load_wifi(WifiCredentials* credentials) const;
    StoreResult save_ap_password(const std::string& password);
    StoreResult load_ap_password(std::string* password, bool* custom) const;
    StoreResult save_door_sensor(const DoorSensorConfig& config);
    StoreResult load_door_sensor(DoorSensorConfig* config) const;
    StoreResult save_gate_pulse_ms(uint32_t milliseconds);
    StoreResult load_gate_pulse_ms(uint32_t* milliseconds) const;
    StoreResult save_ntp_server(const std::string& server);
    StoreResult load_ntp_server(std::string* server) const;
    StoreResult save_mqtt(const MqttSettings& settings);
    StoreResult load_mqtt(MqttSettings* settings) const;

private:
    KeyValueStore& storage_;
    device_network::StorageFaultLatch network_latch_;
    mutable device_network::PersistentSettings network_;
};

}
