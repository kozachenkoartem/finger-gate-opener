#pragma once

#include "config_store.hpp"
#include "device_network/settings.hpp"

namespace fg {
class NetworkSettingsAdapter final : public device_network::NetworkSettings {
public:
    explicit NetworkSettingsAdapter(KeyValueStore& storage) : config_(storage) {}
    device_network::SettingsResult load_wifi(WifiCredentials* value) override { return convert(config_.load_wifi(value)); }
    device_network::SettingsResult save_wifi(const WifiCredentials& value) override { return convert(config_.save_wifi(value)); }
    device_network::SettingsResult load_ap_password(std::string* value, bool* custom) override
    { return convert(config_.load_ap_password(value, custom)); }
    device_network::SettingsResult save_ap_password(const std::string& value) override { return convert(config_.save_ap_password(value)); }
private:
    static device_network::SettingsResult convert(StoreResult result)
    {
        switch (result) {
        case StoreResult::Ok: return device_network::SettingsResult::Ok;
        case StoreResult::NotFound: return device_network::SettingsResult::NotFound;
        case StoreResult::Corrupt: return device_network::SettingsResult::Corrupt;
        case StoreResult::Failed: return device_network::SettingsResult::Failed;
        }
        return device_network::SettingsResult::Failed;
    }
    ConfigStore config_;
};
}
