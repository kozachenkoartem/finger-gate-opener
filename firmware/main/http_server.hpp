#pragma once

#include "fingerprint_task.hpp"
#include "auth.hpp"
#include "audit_events.hpp"
#include "esp_http_server.h"
#include "provisioning.hpp"
#include "tls_identity.hpp"
#include "hub_auth.hpp"
#include "door_sensor.hpp"
#include "time_service.hpp"
#include "ota_restart_coordinator.hpp"
#include "device_web/auth_http.hpp"
#include "device_web/network_http.hpp"
#include "device_web/settings_http.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
#include "mqtt_settings.hpp"
#endif
#if defined(CONFIG_FG_EVENT_TRANSPORT_SSE)
#include "sse_transport_adapter.hpp"
#endif

namespace fg {
class AdminServer : private device_web::NetworkPort, private device_web::TimePort
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
                  , private device_web::MqttPort
#endif
{
public:
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
    AdminServer(KeyValueStore& storage, ConfigStore& config, MqttSettings active_mqtt, Provisioning& provisioning,
#else
    AdminServer(KeyValueStore& storage, ConfigStore& config, Provisioning& provisioning,
#endif
                FingerprintTask& fingerprints, DoorSensor& door_sensor, AuditPublisher& audit, HubAuth& hub_auth,
                HubCommandLedger& hub_ledger, TimeService& time_service
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
                , MqttStatusProvider mqtt_status = {}
#endif
                );
    void start();

private:
    static void task_entry(void* context);
    static esp_err_t handler(httpd_req_t* request);
    static void auth_observer(void* context, device_web::AuthEvent event, AuthResult result);
    std::string maintenance_json() override;
    bool maintenance_allowed(httpd_req_t* request) override;
    uint32_t reserve(device_network::NetworkOperation operation, const device_network::WifiCredentials& credentials,
                     const std::string& password) override;
    void finish_response(uint32_t id, bool sent) override;
    void report(bool accepted) override;
    device_web::TimeStatus time_status() override;
    device_web::TimeSaveResult save(const std::string& server) override;
    void finish_response(bool sent) override;
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
    device_web::MqttStatus mqtt_status() override;
    device_web::MqttSaveResult save(const device_web::MqttUpdate& update) override;
#endif
    esp_err_t handle(httpd_req_t* request);
    esp_err_t initialize();
    esp_err_t handle_ota_upload(httpd_req_t* request);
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
    MqttSettingsRestartPort settings_restart_port_;
    SettingsRestartCoordinator settings_restart_;
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
    MqttSettingsController mqtt_settings_;
    MqttStatusProvider mqtt_status_;
#endif
    enum class PendingSettings { None, Time, Mqtt };
    PendingSettings pending_settings_ = PendingSettings::None;
    AuthService auth_;
    device_web::AuthHttp auth_http_;
    device_web::NetworkHttp network_http_;
    device_web::SettingsHttp settings_http_;
    TlsIdentity identity_;
    httpd_handle_t server_ = nullptr;
#if defined(CONFIG_FG_EVENT_TRANSPORT_SSE)
    SseTransportAdapter sse_transport_;
#endif
};
}
