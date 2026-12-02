#pragma once

#include <atomic>
#include <string>
#include "device_network/owner.hpp"
#include "network_settings_adapter.hpp"
#include "network_observer.hpp"

namespace fg {
using NetworkOperation = device_network::NetworkOperation;

class Provisioning final {
public:
    Provisioning(KeyValueStore& storage, NetworkObserver observer = nullptr, void* observer_context = nullptr)
        : settings_(storage), owner_(settings_, observer, observer_context) {}
    esp_err_t start();
    void poll() { owner_.poll(); }
    device_network::NetworkSnapshot snapshot() { return owner_.snapshot(); }
    std::string status_json();
    std::string maintenance_json();
    bool ap_active() { return owner_.snapshot().status.ap_active; }
    bool begin_ota();
    void end_ota();
    bool begin_ota_reconciliation() { return owner_.begin_background_work(); }
    void end_ota_reconciliation() { owner_.end_background_work(); }
    const std::string& hostname() const { return hostname_; }
    uint32_t reserve(NetworkOperation operation, const WifiCredentials& credentials = {}, const std::string& password = {})
    { return owner_.reserve(operation, credentials, password); }
    void finish_response(uint32_t id, bool sent) { owner_.finish_response(id, sent); }
private:
    NetworkSettingsAdapter settings_;
    device_network::NetworkOwner owner_;
    std::atomic<uint32_t> hold_token_{0};
    std::string hostname_;
};
}
