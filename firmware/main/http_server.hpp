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
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <atomic>
#include <memory>
#include <mutex>

namespace fg {
struct SseWakeTarget;

class AdminServer {
public:
    AdminServer(KeyValueStore& storage, Provisioning& provisioning, FingerprintTask& fingerprints, DoorSensor& door_sensor, AuditPublisher& audit,
                  HubAuth& hub_auth, HubCommandLedger& hub_ledger, TimeService& time_service)
        : storage_(storage), provisioning_(provisioning), fingerprints_(fingerprints), door_sensor_(door_sensor), audit_(audit), hub_auth_(hub_auth), hub_ledger_(hub_ledger), time_service_(time_service), auth_(storage) {}
    void start();

private:
    static void task_entry(void* context);
    static esp_err_t handler(httpd_req_t* request);
    static esp_err_t stream_handler(httpd_req_t* request);
    esp_err_t handle(httpd_req_t* request);
    esp_err_t initialize();
    esp_err_t handle_stream(httpd_req_t* request);
    esp_err_t handle_ota_upload(httpd_req_t* request);
    void close_stream();
    void stop_servers();
    void publish(AuditType type, AuditResultCode result, AuditSource source = AuditSource::Admin);
    KeyValueStore& storage_;
    Provisioning& provisioning_;
    FingerprintTask& fingerprints_;
    DoorSensor& door_sensor_;
    AuditPublisher& audit_;
    HubAuth& hub_auth_;
    HubCommandLedger& hub_ledger_;
    TimeService& time_service_;
    AuthService auth_;
    TlsIdentity identity_;
    httpd_handle_t server_ = nullptr;
    httpd_handle_t sse_server_ = nullptr;
    SseSessionOwner stream_;
    std::atomic<bool> stopping_{false};
    std::mutex sse_wake_mutex_;
    std::shared_ptr<SseWakeTarget> sse_wake_target_;
};
}
