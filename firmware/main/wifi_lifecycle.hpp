#pragma once

#include "network_settings_adapter.hpp"
#include "network_observer.hpp"
#include "device_network/wifi_lifecycle.hpp"

namespace fg {
using NetworkPort = device_network::NetworkPort;
using NetworkResult = device_network::NetworkResult;
using WifiStatus = device_network::WifiStatus;

class WifiLifecycle {
public:
    WifiLifecycle(KeyValueStore& storage, NetworkPort& port) : settings_(storage), lifecycle_(settings_, port) {}
    bool initialize(uint64_t now) { return lifecycle_.initialize(now); }
    NetworkResult open_recovery(uint64_t now) { return lifecycle_.open_recovery(now); }
    NetworkResult configure_wifi(const WifiCredentials& credentials, uint64_t now) { return lifecycle_.configure_wifi(credentials, now); }
    NetworkResult set_ap_password(const std::string& password) { return lifecycle_.set_ap_password(password); }
    NetworkResult acknowledge(uint64_t now) { return lifecycle_.acknowledge(now); }
    NetworkResult enter_maintenance(uint64_t now) { return lifecycle_.enter_maintenance(now); }
    NetworkResult exit_maintenance(uint64_t now) { return lifecycle_.exit_maintenance(now); }
    void got_ip(uint32_t attempt, const std::string& ip, uint64_t now) { lifecycle_.got_ip(attempt, ip, now); }
    void disconnected(uint32_t attempt, uint64_t now) { lifecycle_.disconnected(attempt, now); }
    void event_loss(uint64_t now) { lifecycle_.event_loss(now); }
    void poll(uint64_t now) { lifecycle_.poll(now); }
    void extend_ap_deadline(uint64_t elapsed) { lifecycle_.extend_ap_deadline(elapsed); }
    bool station_transition_complete() const { return lifecycle_.station_transition_complete(); }
    const WifiStatus& status() const { return lifecycle_.status(); }
private:
    NetworkSettingsAdapter settings_;
    device_network::WifiLifecycle lifecycle_;
};
}
