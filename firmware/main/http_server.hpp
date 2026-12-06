#pragma once

#include "fingerprint_task.hpp"
#include "auth.hpp"
#include "audit_events.hpp"
#include "esp_http_server.h"
#include "provisioning.hpp"
#include "sse_session_state.hpp"
#include "tls_identity.hpp"
#include "hub_auth.hpp"
#include "door_sensor.hpp"
#include "time_service.hpp"
#include "mqtt_settings.hpp"
#include "ota_restart_coordinator.hpp"
#include "device_web/auth_http.hpp"
#include "device_web/network_http.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <atomic>
#include <memory>
#include <mutex>

namespace fg {
struct SseWakeTarget;

class AdminServer : private device_web::NetworkPort {
public:
    AdminServer(KeyValueStore& storage, ConfigStore& config, MqttSettings active_mqtt, Provisioning& provisioning,
                FingerprintTask& fingerprints, DoorSensor& door_sensor, AuditPublisher& audit, HubAuth& hub_auth,
                HubCommandLedger& hub_ledger, TimeService& time_service);
    void start();

private:
    static void task_entry(void* context);
    static esp_err_t handler(httpd_req_t* request);
    static esp_err_t stream_handler(httpd_req_t* request);
    static void auth_observer(void* context, device_web::AuthEvent event, AuthResult result);
    std::string maintenance_json() override;
    bool maintenance_allowed(httpd_req_t* request) override;
    uint32_t reserve(device_network::NetworkOperation operation, const device_network::WifiCredentials& credentials,
                     const std::string& password) override;
    void finish_response(uint32_t id, bool sent) override;
    void report(bool accepted) override;
    esp_err_t handle(httpd_req_t* request);
    esp_err_t initialize();
    esp_err_t handle_stream(httpd_req_t* request);
    esp_err_t handle_ota_upload(httpd_req_t* request);
    void close_stream();
    void stop_servers();
    void publish(AuditType type, AuditResultCode result, AuditSource source = AuditSource::Admin);
    KeyValueStore& storage_;
    ConfigStore& config_;
    Provisioning& provisioning_;
    FingerprintTask& fingerprints_;
    DoorSensor& door_sensor_;
    AuditPublisher& audit_;
    HubAuth& hub_auth_;
    HubCommandLedger& hub_ledger_;
    TimeService& time_service_;
    MqttSettingsRestartPort mqtt_restart_;
    MqttSettingsController mqtt_settings_;
    AuthService auth_;
    device_web::AuthHttp auth_http_;
    device_web::NetworkHttp network_http_;
    TlsIdentity identity_;
    httpd_handle_t server_ = nullptr;
    httpd_handle_t sse_server_ = nullptr;
    SseSessionOwner stream_;
    std::atomic<bool> stopping_{false};
    std::mutex sse_wake_mutex_;
    std::shared_ptr<SseWakeTarget> sse_wake_target_;
};
}
