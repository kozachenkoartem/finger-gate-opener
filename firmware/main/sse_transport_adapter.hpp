#pragma once

#include "audit_events.hpp"
#include "hub_auth.hpp"
#include "sse_session_state.hpp"
#include "tls_identity.hpp"
#include "esp_http_server.h"

#include <atomic>
#include <memory>
#include <mutex>

namespace fg {
struct SseWakeTarget;

class SseTransportAdapter {
public:
    SseTransportAdapter(AuditPublisher& audit, HubAuth& hub_auth);
    esp_err_t start(TlsIdentity& identity);
    void stop();
    void close();

private:
    static esp_err_t handler(httpd_req_t* request);
    esp_err_t handle(httpd_req_t* request);
    AuditPublisher& audit_;
    HubAuth& hub_auth_;
    httpd_handle_t server_ = nullptr;
    SseSessionOwner stream_;
    std::atomic<bool> stopping_{false};
    std::mutex wake_mutex_;
    std::shared_ptr<SseWakeTarget> wake_target_;
};
}
