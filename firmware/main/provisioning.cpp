#include "provisioning.hpp"
#include "api_router.hpp"

#include <cstdio>
#include "esp_mac.h"
#include "esp_wifi.h"

namespace fg {
esp_err_t Provisioning::start()
{
    uint8_t mac[6] = {};
    const auto result = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    if (result != ESP_OK) return result;
    char hostname[sizeof("finger-gate-0000")] = {};
    char ssid[sizeof("FingerGate-0000")] = {};
    std::snprintf(hostname, sizeof(hostname), "finger-gate-%02x%02x", mac[4], mac[5]);
    std::snprintf(ssid, sizeof(ssid), "FingerGate-%02X%02X", mac[4], mac[5]);
    hostname_ = hostname;
    return owner_.start({hostname, ssid});
}

bool Provisioning::begin_ota()
{
    const auto token = owner_.begin_hold();
    if (!token) return false;
    hold_token_.store(token);
    return true;
}

void Provisioning::end_ota()
{
    owner_.end_hold(hold_token_.exchange(0));
}

std::string Provisioning::maintenance_json()
{
    const auto state = owner_.snapshot().status;
    return std::string("{\"active\":") + (state.maintenance ? "true" : "false") +
        ",\"entering\":" + (state.maintenance_entering ? "true" : "false") + "}";
}

std::string Provisioning::status_json()
{
    const auto snapshot = owner_.snapshot();
    const auto& status = snapshot.status;
    wifi_ap_record_t ap = {};
    const bool signal_available = status.connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
    return "{\"state\":" + json_quote(status.state) + ",\"message\":" + json_quote(status.message) +
        ",\"sta_ip\":" + json_quote(status.sta_ip) + ",\"ssid\":" + json_quote(status.ssid) +
        ",\"hostname\":" + json_quote(snapshot.hostname) + ",\"ap_ip\":" +
        json_quote(status.ap_active ? device_network::NetworkOwner::kApAddress : "") +
        ",\"ap_ssid\":" + json_quote(snapshot.ap_ssid) + ",\"rssi_dbm\":" + (signal_available ? std::to_string(ap.rssi) : "null") +
        ",\"ap_active\":" + (status.ap_active ? "true" : "false") +
        ",\"recovery\":" + (status.recovery ? "true" : "false") + ",\"trial\":" + (status.trial ? "true" : "false") +
        ",\"ap_closing\":" + (status.ap_closing ? "true" : "false") + ",\"maintenance\":" + (status.maintenance ? "true" : "false") +
        ",\"maintenance_entering\":" + (status.maintenance_entering ? "true" : "false") +
        ",\"last_trial\":" + json_quote(status.last_trial) + ",\"ap_password_custom\":" + (status.custom_ap_password ? "true" : "false") +
        ",\"ap_remaining_ms\":" + std::to_string(snapshot.ap_remaining_ms) + ",\"ota_restoring\":false" +
        ",\"network_command\":{\"id\":" + std::to_string(snapshot.command_id) +
        ",\"result\":" + json_quote(snapshot.command_result) + "}}";
}
}
