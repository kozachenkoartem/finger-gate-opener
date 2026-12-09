#include "http_server.hpp"
#include "api_router.hpp"
#include "audit_event_format.hpp"
#include "audit_event_catalog.hpp"
#include "event_journal/codec.hpp"
#include "ota_boot_guard.hpp"
#include "ota_boot_health.hpp"
#include "ota_target_esp.hpp"
#include "ota_transaction.hpp"
#include "ota_restart_safety.hpp"
#include "ota_restart_coordinator.hpp"
#include "device_web/ota_upload.hpp"
#include "device_web/mdns_esp.hpp"
#include "device_web/default_page.hpp"
#include "device_web/journal.hpp"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <string>
#include "esp_check.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_app_desc.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "mdns.h"

namespace fg {
namespace {
const char* hub_command_state_name(HubCommandState state)
{
    switch (state) {
    case HubCommandState::Reserved: return "reserved";
    case HubCommandState::Executable: return "accepted";
    case HubCommandState::Running: return "running";
    case HubCommandState::Granted: return "granted";
    case HubCommandState::Rejected: return "rejected";
    case HubCommandState::Interrupted: return "interrupted";
    case HubCommandState::Cancelled: return "cancelled";
    case HubCommandState::Failed: return "failed";
    }
    return "failed";
}
constexpr char kLogTag[] = "admin_https";
constexpr size_t kMaxHeader = 1024;
constexpr uint32_t kServerStartupStack = 12288;
constexpr size_t kAdminCommonRouteCount = 39;
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
constexpr size_t kAdminTransportRouteCount = 2;
#else
constexpr size_t kAdminTransportRouteCount = 0;
#endif
constexpr size_t kAdminRouteLimit = kAdminCommonRouteCount + kAdminTransportRouteCount;
constexpr uint16_t kAdminControlPort = 32768;
constexpr uint64_t kOtaTotalTimeoutMs = 300000;
constexpr uint64_t kOtaIdleTimeoutMs = 10000;
constexpr uint32_t kOtaRestartStack = 4096;
constexpr size_t kOtaBufferSize = 4096;
constexpr size_t kAuditReadPageSize = 32;
extern const unsigned char kExtensionStart[] asm("_binary_finger_gate_extension_js_start");
extern const unsigned char kExtensionEnd[] asm("_binary_finger_gate_extension_js_end");

uint64_t now_ms() { return esp_timer_get_time() / 1000; }

class AuditWebPort final : public device_web::JournalPort {
public:
    explicit AuditWebPort(AuditStore& store) : store_(store) {}
    device_web::JournalResult read(device_web::JournalCursor after, size_t limit, device_web::JournalPage* page) override
    {
        return read_page(after, limit, page, false);
    }
    device_web::JournalResult read_before(device_web::JournalCursor before, size_t limit, device_web::JournalPage* page) override
    {
        return read_page(before, limit, page, true);
    }
private:
    device_web::JournalResult read_page(device_web::JournalCursor cursor, size_t limit, device_web::JournalPage* page, bool reverse)
    {
        if (!page || !store_.ready()) return device_web::JournalResult::Unavailable;
        AuditPage source;
        const auto result = reverse ? store_.read_before({cursor.epoch, cursor.sequence}, limit, &source) :
                                      store_.read_after({cursor.epoch, cursor.sequence}, limit, &source);
        if (result == AuditResult::Invalid)
            return store_.ready() ? device_web::JournalResult::InvalidCursor : device_web::JournalResult::Unavailable;
        if (result != AuditResult::Ok) return device_web::JournalResult::Unavailable;
        page->events.clear();
        page->events.reserve(source.events.size());
        for (const auto& event : source.events) {
            device_web::JournalRecord record;
            record.cursor = {event.id.epoch, event.id.sequence};
            if (event.elapsed_ms != event_journal::kUnknownElapsedMs) record.elapsed_ms = event.elapsed_ms;
            record.timestamp_ms = event.timestamp_ms;
            record.event_code = audit_event_code(event);
            record.reason_code = event.reason_code;
            record.result = static_cast<uint8_t>(event.result);
            record.source = static_cast<uint8_t>(event.source);
            if (event.ota) {
                record.ota_attempt_id = event.ota->attempt_id;
                record.ota_image_size = event.ota->image_size;
            }
            if (record.event_code == static_cast<uint16_t>(GateEvent::Access) ||
                record.event_code == static_cast<uint16_t>(GateEvent::Enrollment) ||
                record.event_code == static_cast<uint16_t>(GateEvent::User) ||
                (record.event_code == static_cast<uint16_t>(GateEvent::Gate) && event.source == AuditSource::Fingerprint))
                record.slot = event.slot;
            record.subject.assign(event.name.begin(), std::find(event.name.begin(), event.name.end(), '\0'));
            page->events.push_back(std::move(record));
        }
        page->next = {source.next_after.epoch, source.next_after.sequence};
        page->has_more = source.has_more;
        return device_web::JournalResult::Ok;
    }
    AuditStore& store_;
};

class GateOtaPort final : public device_web::OtaPort {
public:
    GateOtaPort(Provisioning& provisioning, FingerprintTask& fingerprints, OtaTarget& target)
        : provisioning_(provisioning), fingerprints_(fingerprints), target_(target) {}
    bool pending_verification() override { return ota_boot_guard_pending(); }
    bool acquire_hold() override { return provisioning_.begin_ota(); }
    void release_hold() override { provisioning_.end_ota(); }
    device_ota::OtaTarget& ota_target() override { return target_; }
    uint64_t now_ms() override { return static_cast<uint64_t>(esp_timer_get_time() / 1000); }
    void inhibit(bool state) override { fingerprints_.inhibit_gate(state); }
    bool start_restart() override { return xTaskCreate(ota_restart_task, "ota_restart", kOtaRestartStack, nullptr, 4, &restart_) == pdPASS; }
    void cancel_restart() override { notify(OtaRestartCommand::Cancel); }
    void finalized() override { notify(OtaRestartCommand::Finalized); }
    void response_finished() override { notify(OtaRestartCommand::ResponseSent); }
private:
    void notify(OtaRestartCommand command) { xTaskNotify(restart_, static_cast<uint32_t>(command), eSetValueWithOverwrite); }
    Provisioning& provisioning_;
    FingerprintTask& fingerprints_;
    OtaTarget& target_;
    TaskHandle_t restart_ = nullptr;
};

bool request_from_ap_subnet(httpd_req_t* request)
{
    sockaddr_in peer = {};
    socklen_t size = sizeof(peer);
    if (getpeername(httpd_req_to_sockfd(request), reinterpret_cast<sockaddr*>(&peer), &size) != 0 ||
        peer.sin_family != AF_INET) return false;
    return (ntohl(peer.sin_addr.s_addr) & 0xffffff00U) == 0xc0a80400U;
}

std::string device_status_json(Provisioning& provisioning, const DoorSensor& door_sensor, const TimeService& time_service,
                               const AuditPublisher& audit)
{
    std::string status = provisioning.status_json();
    if (!status.empty() && status.back() == '}') status.pop_back();
    return status + ",\"door\":" + door_sensor.status_json() + ",\"time\":" + time_service.status_json() +
           ",\"audit\":{\"dropped\":" + std::to_string(audit.dropped_count()) +
           ",\"failed\":" + std::to_string(audit.failed_count()) + "}}";
}

std::string header(httpd_req_t* request, const char* name)
{
    const size_t size = httpd_req_get_hdr_value_len(request, name);
    if (!size || size > kMaxHeader) return {};
    std::string value(size + 1, '\0');
    if (httpd_req_get_hdr_value_str(request, name, value.data(), value.size()) != ESP_OK) return {};
    value.resize(size);
    return value;
}

std::string audit_event_json(const AuditRecord& event)
{
    return audit_event_rest_json(event);
}

esp_err_t json_response(httpd_req_t* request, const char* status, const std::string& body)
{
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request, body.data(), body.size());
}

esp_err_t stream_audit(httpd_req_t* request, AuditStore& store, AuditCursor after, size_t limit, bool hub)
{
    AuditStore::Snapshot snapshot;
    if (store.snapshot(&snapshot) != AuditResult::Ok)
        return json_response(request, "503 Service Unavailable", "{\"error\":\"Audit storage unavailable\"}");
    const auto first = snapshot.first();
    const auto last = snapshot.last();
    const auto cursor_string = [](AuditCursor cursor) { return std::to_string(cursor.epoch) + ":" + std::to_string(cursor.sequence); };
    AuditPage page;
    auto result = store.read_snapshot(snapshot, after, std::min(limit, kAuditReadPageSize), &page);
    if (hub && result == AuditResult::Invalid)
        return json_response(request, "409 Conflict", "{\"error\":\"Event cursor requires reset\",\"retained_from\":" +
                             json_quote(cursor_string(first)) + ",\"retained_to\":" + json_quote(cursor_string(last)) + "}");
    if (result != AuditResult::Ok)
        return json_response(request, "503 Service Unavailable", "{\"error\":\"Audit storage unavailable\"}");
    httpd_resp_set_status(request, "200 OK");
    httpd_resp_set_type(request, "application/json");
    if (httpd_resp_sendstr_chunk(request, hub ? "{\"api_version\":1,\"events\":[" : "{\"events\":[") != ESP_OK) return ESP_FAIL;
    bool comma = false;
    size_t sent = 0;
    while (true) {
        for (const auto& event : page.events) {
            const auto body = (comma ? std::string(",") : std::string{}) + audit_event_json(event);
            if (httpd_resp_send_chunk(request, body.data(), body.size()) != ESP_OK) return ESP_FAIL;
            comma = true;
            ++sent;
        }
        after = page.next_after;
        if (!page.has_more || sent == limit) break;
        result = store.read_snapshot(snapshot, after, std::min(limit - sent, kAuditReadPageSize), &page);
        if (result != AuditResult::Ok) return ESP_FAIL;
    }
    const auto suffix = hub ? "],\"next_after\":" + json_quote(cursor_string(after)) +
        ",\"has_more\":" + (page.has_more ? "true" : "false") + ",\"retained_from\":" + json_quote(cursor_string(first)) +
        ",\"retained_to\":" + json_quote(cursor_string(last)) + "}" : std::string("]}");
    if (httpd_resp_send_chunk(request, suffix.data(), suffix.size()) != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(request, nullptr, 0);
}

esp_err_t auth_response(httpd_req_t* request, AuthResult result)
{
    switch (result) {
    case AuthResult::Ok: return json_response(request, "200 OK", "{\"ok\":true}");
    case AuthResult::Unauthorized: return json_response(request, "401 Unauthorized", "{\"error\":\"Authentication required or invalid credentials\"}");
    case AuthResult::Forbidden: return json_response(request, "403 Forbidden", "{\"error\":\"Invalid CSRF token\"}");
    case AuthResult::PasswordChangeRequired: return json_response(request, "403 Forbidden", "{\"error\":\"Password change required\"}");
    case AuthResult::RateLimited:
        httpd_resp_set_hdr(request, "Retry-After", "60");
        return json_response(request, "429 Too Many Requests", "{\"error\":\"Too many attempts or active sessions. Try later.\"}");
    case AuthResult::InvalidInput: return json_response(request, "400 Bad Request", "{\"error\":\"Invalid input; new password must be 12 to 128 bytes\"}");
    case AuthResult::Unavailable: return json_response(request, "503 Service Unavailable", "{\"error\":\"Secure storage or cryptography unavailable\"}");
    }
    return ESP_FAIL;
}

}

#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
AdminServer::AdminServer(KeyValueStore& storage, ConfigStore& config, MqttSettings active_mqtt, Provisioning& provisioning,
#else
AdminServer::AdminServer(KeyValueStore& storage, ConfigStore& config, Provisioning& provisioning,
#endif
                           FingerprintTask& fingerprints, DoorSensor& door_sensor, AuditPublisher& audit, HubAuth& hub_auth,
                           HubCommandLedger& hub_ledger, TimeService& time_service
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
                           , MqttStatusProvider mqtt_status
#endif
                           )
    : storage_(storage), config_(config), provisioning_(provisioning), fingerprints_(fingerprints), door_sensor_(door_sensor), audit_(audit),
      hub_auth_(hub_auth), hub_ledger_(hub_ledger), time_service_(time_service), settings_restart_(settings_restart_port_),
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
      mqtt_settings_(config_, settings_restart_, std::move(active_mqtt)), mqtt_status_(std::move(mqtt_status)),
#endif
      auth_(storage), auth_http_(auth_.core(), {kSessionCookie, kMaxHeader, kMaxAdminBody}, auth_observer, this),
      network_http_(auth_http_, *this, {kMaxHeader, kMaxAdminBody, "Maintenance mode requires the active FingerGate access point"}),
      settings_http_({kMaxAdminBody}, this,
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
                     this
#else
                     nullptr
#endif
                     )
#if defined(CONFIG_FG_EVENT_TRANSPORT_SSE)
      , sse_transport_(audit_, hub_auth_)
#endif
      {}

std::string AdminServer::maintenance_json() { return provisioning_.maintenance_json(); }
bool AdminServer::maintenance_allowed(httpd_req_t* request) { return provisioning_.ap_active() && request_from_ap_subnet(request); }
uint32_t AdminServer::reserve(device_network::NetworkOperation operation, const device_network::WifiCredentials& credentials,
                              const std::string& password) { return provisioning_.reserve(operation, credentials, password); }
void AdminServer::finish_response(uint32_t id, bool sent) { provisioning_.finish_response(id, sent); }
void AdminServer::report(bool accepted) { publish(AuditType::Network, accepted ? AuditResultCode::Accepted : AuditResultCode::Failed); }

device_web::TimeStatus AdminServer::time_status()
{
    std::string server;
    const StoreResult result = config_.load_ntp_server(&server);
    const auto snapshot = time_service_.snapshot();
    return {server, time_service_.available(), static_cast<bool>(snapshot.timestamp_ms), result != StoreResult::Ok && result != StoreResult::NotFound,
            pending_settings_ == PendingSettings::Time, snapshot.timestamp_ms, {}, snapshot.last_sync_age_ms};
}

device_web::TimeSaveResult AdminServer::save(const std::string& server)
{
    if (settings_restart_.busy()) return device_web::TimeSaveResult::Busy;
    if (!settings_restart_.reserve()) return device_web::TimeSaveResult::Failed;
    if (!valid_ntp_server(server)) { settings_restart_.cancel(); return device_web::TimeSaveResult::Invalid; }
    if (config_.save_ntp_server(server) != StoreResult::Ok) { settings_restart_.cancel(); return device_web::TimeSaveResult::Failed; }
    pending_settings_ = PendingSettings::Time;
    settings_restart_.finalize();
    return device_web::TimeSaveResult::RestartRequired;
}

void AdminServer::finish_response(bool)
{
    if (pending_settings_ == PendingSettings::Time) settings_restart_.response_finished();
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
    if (pending_settings_ == PendingSettings::Mqtt) mqtt_settings_.response_finished();
#endif
}

#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
device_web::MqttStatus AdminServer::mqtt_status()
{
    const auto view = redact_mqtt_settings(mqtt_settings_.active_settings());
    const auto runtime = mqtt_status_ ? mqtt_status_() : MqttRuntimeStatus{};
    return {view.enabled, view.host, view.port, view.username, view.password_configured, view.topic_prefix, runtime.configured,
            runtime.connected, runtime.last_error, runtime.reconnect_count, runtime.delivery_errors, runtime.dropped};
}

device_web::MqttSaveResult AdminServer::save(const device_web::MqttUpdate& update)
{
    const MqttSettingsUpdate local{update.enabled, update.host, update.port, update.username, update.password, update.topic_prefix};
    switch (mqtt_settings_.update(local)) {
    case MqttSettingsUpdateResult::RestartRequired: pending_settings_ = PendingSettings::Mqtt; return device_web::MqttSaveResult::RestartRequired;
    case MqttSettingsUpdateResult::Invalid: return device_web::MqttSaveResult::Invalid;
    case MqttSettingsUpdateResult::Busy: return device_web::MqttSaveResult::Busy;
    case MqttSettingsUpdateResult::RestartUnavailable:
    case MqttSettingsUpdateResult::PersistenceFailed: return device_web::MqttSaveResult::Failed;
    }
    return device_web::MqttSaveResult::Failed;
}
#endif

void AdminServer::auth_observer(void* context, device_web::AuthEvent event, AuthResult result)
{
    const auto successful = result == AuthResult::Ok;
    const bool authentication = event == device_web::AuthEvent::Login || event == device_web::AuthEvent::Denied;
    const auto code = successful ? (authentication ? AuditResultCode::Granted : AuditResultCode::Accepted)
                                 : (authentication ? AuditResultCode::Rejected : AuditResultCode::Failed);
    static_cast<AdminServer*>(context)->publish(AuditType::Authentication, code);
}

void AdminServer::publish(AuditType type, AuditResultCode result, AuditSource source)
{
    AuditRecord event;
    event.type = type;
    event.result = result;
    event.source = source;
    event.elapsed_ms = now_ms();
    audit_.publish(event);
}

void AdminServer::start()
{
    if (xTaskCreate(task_entry, "admin_init", kServerStartupStack, this, 2, nullptr) != pdPASS) {
        ESP_LOGE(kLogTag, "Cannot create HTTPS startup task");
        ota_boot_guard_fail();
    }
}

void AdminServer::task_entry(void* context)
{
    auto* server = static_cast<AdminServer*>(context);
    if (server->initialize() != ESP_OK) {
        ESP_LOGE(kLogTag, "HTTPS unavailable; fingerprint task remains active");
        ota_boot_guard_fail();
    }
    vTaskDelete(nullptr);
}

esp_err_t AdminServer::initialize()
{
    if (auth_.initialize() != AuthResult::Ok || !identity_.initialize(storage_, provisioning_.hostname())) return ESP_FAIL;
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
    config.httpd.ctrl_port = kAdminControlPort;
    config.httpd.max_uri_handlers = kAdminRouteLimit;
    config.httpd.max_open_sockets = 2;
    config.httpd.send_wait_timeout = 1;
    config.httpd.recv_wait_timeout = 1;
    config.httpd.max_resp_headers = 12;
    config.httpd.stack_size = 12288;
    config.tls_handshake_timeout_ms = 5000;
    config.servercert = identity_.certificate().data();
    config.servercert_len = identity_.certificate().size();
    config.prvtkey_pem = identity_.private_key().data();
    config.prvtkey_len = identity_.private_key().size();
    ESP_RETURN_ON_ERROR(httpd_ssl_start(&server_, &config), kLogTag, "TLS server start failed");
    struct Route { const char* uri; httpd_method_t method; };
    for (const Route route : {Route{"/", HTTP_GET}, {"/device/style.css", HTTP_GET}, {"/device/extension.js", HTTP_GET}, {"/api/login", HTTP_POST}, {"/api/session", HTTP_GET},
                              {"/api/password", HTTP_POST}, {"/api/logout", HTTP_POST}, {"/api/status", HTTP_GET},
                              {"/api/time", HTTP_GET}, {"/api/time", HTTP_POST},
                              {"/api/ntp", HTTP_GET}, {"/api/ntp", HTTP_POST},
                            {"/api/wifi", HTTP_POST}, {"/api/acknowledge", HTTP_POST},
                            {"/api/fingerprints", HTTP_GET}, {"/api/enrollment/start", HTTP_POST},
                            {"/api/enrollment/cancel", HTTP_POST}, {"/api/users/rename", HTTP_POST},
                             {"/api/users/role", HTTP_POST}, {"/api/users/delete", HTTP_POST},
                                {"/api/network/recovery", HTTP_POST}, {"/api/network/ap-password", HTTP_POST},
                             {"/api/door-sensor", HTTP_POST}, {"/api/gate-pulse", HTTP_GET},
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
                             {"/api/mqtt", HTTP_GET}, {"/api/mqtt", HTTP_POST},
#endif
                               {"/api/gate-pulse", HTTP_POST}, {"/api/maintenance", HTTP_GET},
                               {"/api/maintenance", HTTP_POST}, {"/api/maintenance", HTTP_DELETE},
                               {"/api/ota/upload", HTTP_POST}, {"/api/ota", HTTP_GET},
                               {"/api/ota/baseline", HTTP_POST}}) {
        const httpd_uri_t uri = {.uri = route.uri, .method = route.method, .handler = handler, .user_ctx = this};
        const esp_err_t result = httpd_register_uri_handler(server_, &uri);
        if (result != ESP_OK) { httpd_ssl_stop(server_); server_ = nullptr; return result; }
    }
    for (const Route route : {Route{"/api/hub/token", HTTP_POST}, Route{"/api/hub/token", HTTP_DELETE},
                               Route{"/api/audit", HTTP_GET}, Route{"/api/audit/clear", HTTP_POST},
                               Route{"/api/device/events", HTTP_GET},
                               Route{"/api/v1/status", HTTP_GET}, Route{"/api/v1/events", HTTP_GET},
                               Route{"/api/v1/gate/open", HTTP_POST}}) {
        const httpd_uri_t uri = {.uri = route.uri, .method = route.method, .handler = handler, .user_ctx = this};
        const esp_err_t result = httpd_register_uri_handler(server_, &uri);
        if (result != ESP_OK) { httpd_ssl_stop(server_); server_ = nullptr; return result; }
    }
    ota_boot_guard_ready(OtaBootHealth::kAdmin);
#if defined(CONFIG_FG_EVENT_TRANSPORT_SSE)
    if (sse_transport_.start(identity_) != ESP_OK)
        ESP_LOGE(kLogTag, "SSE HTTPS unavailable; administration remains active");
#endif
    ESP_LOGI(kLogTag, "HTTPS ready: https://%s.local/ (or device IP)", provisioning_.hostname().c_str());
    // Объявляем только реально работающий HTTPS-сервис, один раз на загрузку.
    const esp_err_t result = device_web::announce_https(provisioning_.hostname(), "Finger Gate", 443);
    if (result != ESP_OK) ESP_LOGE(kLogTag, "mDNS unavailable: %s; HTTPS still accessible by IP", esp_err_to_name(result));
    return ESP_OK;
}

esp_err_t AdminServer::handler(httpd_req_t* request)
{
    return static_cast<AdminServer*>(request->user_ctx)->handle(request);
}

void AdminServer::stop_servers()
{
#if defined(CONFIG_FG_EVENT_TRANSPORT_SSE)
    sse_transport_.stop();
#endif
    if (server_) {
        httpd_ssl_stop(server_);
        server_ = nullptr;
    }
}

esp_err_t AdminServer::handle_ota_upload(httpd_req_t* request)
{
    EspOtaTarget target(storage_, audit_);
    GateOtaPort port(provisioning_, fingerprints_, target);
    const device_web::OtaUploadConfig config{OtaTransaction::kMaximumSize, kOtaBufferSize, kMaxHeader,
                                              kOtaTotalTimeoutMs, kOtaIdleTimeoutMs};
    return device_web::handle_ota_upload(request, port, config);
}

esp_err_t AdminServer::handle(httpd_req_t* request)
{
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(request, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(request, "Referrer-Policy", "no-referrer");
    const std::string uri = request->uri;
    const size_t query_start = uri.find('?');
    const std::string path = uri.substr(0, query_start);
    const std::string query = query_start == std::string::npos ? "" : uri.substr(query_start + 1);
    if (path == "/") {
        const auto page = device_web::default_page();
        httpd_resp_set_type(request, "text/html; charset=utf-8");
        httpd_resp_set_hdr(request, "Content-Security-Policy", "default-src 'none'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'");
        return httpd_resp_send(request, page.data(), page.size());
    }
    if (path == "/device/style.css" && request->method == HTTP_GET) {
        const auto stylesheet = device_web::default_stylesheet();
        httpd_resp_set_type(request, "text/css; charset=utf-8");
        return httpd_resp_send(request, stylesheet.data(), stylesheet.size());
    }
    if (path == "/device/extension.js" && request->method == HTTP_GET) {
        httpd_resp_set_type(request, "application/javascript; charset=utf-8");
        return httpd_resp_send(request, reinterpret_cast<const char*>(kExtensionStart), kExtensionEnd - kExtensionStart - 1);
    }
    const bool hub_api = path.rfind("/api/v1/", 0) == 0;
    if (hub_api) {
        if (!header(request, "Cookie").empty() || !header(request, "X-CSRF-Token").empty())
            return json_response(request, "400 Bad Request", "{\"error\":\"Hub routes do not accept session credentials\"}");
        const HubAuthResult access = hub_auth_.authorize_bearer(header(request, "Authorization"), now_ms());
        if (access != HubAuthResult::Ok) {
            publish(AuditType::Authentication, AuditResultCode::Rejected, AuditSource::Hub);
            if (access == HubAuthResult::RateLimited) {
                httpd_resp_set_hdr(request, "Retry-After", "60");
                return json_response(request, "429 Too Many Requests", "{\"error\":\"Too many token attempts\"}");
            }
            return json_response(request, access == HubAuthResult::Malformed ? "400 Bad Request" : "401 Unauthorized", "{\"error\":\"Invalid Bearer token\"}");
        }
    }
    if (!hub_api && device_web::AuthHttp::handles(path)) return auth_http_.handle(request, path, now_ms());
    if (!hub_api && device_web::NetworkHttp::handles(path)) return network_http_.handle(request, path, now_ms());
    const bool mutation = request->method == HTTP_POST || request->method == HTTP_DELETE;
    if (mutation && !auth_http_.same_origin(request))
        return json_response(request, "403 Forbidden", "{\"error\":\"Cross-origin request denied\"}");
    Session session;
    if (!hub_api) {
        const AuthResult access = auth_http_.authorize(request, mutation, false, now_ms(), &session);
        if (access != AuthResult::Ok) {
            publish(AuditType::Authentication, AuditResultCode::Rejected);
            return auth_response(request, access);
        }
    }
    if (path == "/api/device/events" && request->method == HTTP_GET) {
        AuditWebPort journal(audit_.store());
        const auto result = device_web::journal_response(uri, &journal,
            {static_cast<uint16_t>(GateEvent::Access), static_cast<uint16_t>(GateEvent::Enrollment),
             static_cast<uint16_t>(GateEvent::User), static_cast<uint16_t>(GateEvent::Gate)});
        const char* status = result.status == 200 ? "200 OK" : result.status == 400 ? "400 Bad Request" :
                             result.status == 409 ? "409 Conflict" : "503 Service Unavailable";
        return json_response(request, status, result.body);
    }
    if (path == "/api/ota/upload") return handle_ota_upload(request);
    if (device_web::SettingsHttp::handles(path)) return settings_http_.handle(request, path);
    std::map<std::string, std::string> fields;
    if (mutation && request->method == HTTP_POST) {
        if (request->content_len <= 0 || request->content_len > kMaxAdminBody) {
            httpd_resp_set_hdr(request, "Connection", "close");
            json_response(request, "413 Payload Too Large", "{\"error\":\"Request body must be 1 to 1024 bytes\"}");
            return ESP_FAIL;
        }
        std::string body(request->content_len, '\0');
        size_t received = 0;
        while (received < body.size()) {
            const int count = httpd_req_recv(request, body.data() + received, body.size() - received);
            if (count <= 0) return ESP_FAIL;
            received += count;
        }
        std::vector<std::string> allowed;
        if (path == "/api/v1/gate/open") allowed = {"request_id"};
        if (path == "/api/enrollment/start") allowed = {"name"};
        if (path == "/api/enrollment/cancel") allowed = {"operation_id"};
        if (path == "/api/users/rename") allowed = {"slot", "name"};
        if (path == "/api/users/role") allowed = {"slot", "role"};
        if (path == "/api/users/delete") allowed = {"slot"};
        if (path == "/api/door-sensor") allowed = {"enabled", "contact"};
        if (path == "/api/gate-pulse") allowed = {"milliseconds"};
        if (path == "/api/ntp") allowed = {"server"};
        if (!parse_admin_json(header(request, "Content-Type"), body, allowed, &fields)) {
            return json_response(request, "400 Bad Request", "{\"error\":\"Expected a JSON object with known string fields\"}");
        }
    }
    if (path == "/api/hub/token") {
        if (request->method == HTTP_DELETE) {
            const HubAuthResult result = hub_auth_.revoke();
#if defined(CONFIG_FG_EVENT_TRANSPORT_SSE)
            if (result == HubAuthResult::Ok) sse_transport_.close();
#endif
            publish(AuditType::Authentication, result == HubAuthResult::Ok ? AuditResultCode::Accepted : AuditResultCode::Failed);
            return json_response(request, result == HubAuthResult::Ok ? "200 OK" : "503 Service Unavailable", "{\"ok\":true}");
        }
        std::string token;
        const HubAuthResult result = hub_auth_.create_or_rotate(&token);
#if defined(CONFIG_FG_EVENT_TRANSPORT_SSE)
        if (result == HubAuthResult::Ok) sse_transport_.close();
#endif
        publish(AuditType::Authentication, result == HubAuthResult::Ok ? AuditResultCode::Accepted : AuditResultCode::Failed);
        return result == HubAuthResult::Ok ? json_response(request, "200 OK", "{\"token\":" + json_quote(token) + ",\"api_version\":1}") :
            json_response(request, "503 Service Unavailable", "{\"error\":\"Hub token storage unavailable\"}");
    }
    if (path == "/api/audit") {
        return stream_audit(request, audit_.store(), {}, AuditStore::kRecordCapacity, false);
    }
    if (path == "/api/audit/clear") {
        const bool cleared = audit_.clear();
        publish(AuditType::System, cleared ? AuditResultCode::Cleared : AuditResultCode::Failed);
        return json_response(request, cleared ? "200 OK" : "503 Service Unavailable", "{\"ok\":true}");
    }
    if (path == "/api/v1/status")
        return json_response(request, "200 OK", "{\"api_version\":1,\"schema_version\":1,\"device\":" + device_status_json(provisioning_, door_sensor_, time_service_, audit_) + "}");
    if (path == "/api/v1/events") {
        EventQuery event_query;
        if (!parse_event_query(query, &event_query))
            return json_response(request, "400 Bad Request", "{\"error\":\"Invalid events query\"}");
        return stream_audit(request, audit_.store(), event_query.after, event_query.limit, true);
    }
    if (path == "/api/v1/gate/open") {
        const std::string& request_id = fields["request_id"];
        const HubLedgerResult reserved = hub_ledger_.reserve(request_id);
        if (reserved == HubLedgerResult::Duplicate) {
            HubCommand command;
            hub_ledger_.get(request_id, &command);
            return json_response(request, "202 Accepted", "{\"request_id\":" + json_quote(request_id) + ",\"state\":" + json_quote(hub_command_state_name(command.state)) + "}");
        }
        if (reserved != HubLedgerResult::Ok) return json_response(request, reserved == HubLedgerResult::Invalid ? "400 Bad Request" : "503 Service Unavailable", "{\"error\":\"Command unavailable\"}");
        AuditRecord event;
        event.type = AuditType::Gate;
        event.result = AuditResultCode::Accepted;
        event.source = AuditSource::Hub;
        event.elapsed_ms = now_ms();
        std::memcpy(event.request_id.data(), request_id.data(), std::min(request_id.size(), event.request_id.size()));
        if (!audit_.append(event) || hub_ledger_.mark_executable(request_id) != HubLedgerResult::Ok) {
            hub_ledger_.complete(request_id, HubCommandState::Failed);
            return json_response(request, "503 Service Unavailable", "{\"error\":\"Command was not accepted\"}");
        }
        FingerprintCommand command{FingerprintCommandType::HubOpen, 0, {}, Role::User, 0, AuditSource::Hub, request_id};
        if (!fingerprints_.submit(command).id) {
            hub_ledger_.complete(request_id, HubCommandState::Failed);
            return json_response(request, "503 Service Unavailable", "{\"error\":\"Gate queue unavailable\"}");
        }
        return json_response(request, "202 Accepted", "{\"request_id\":" + json_quote(request_id) + ",\"state\":\"accepted\"}");
    }
    if (path == "/api/ota/baseline") {
        if (!ota_boot_guard_baseline_ready() || !provisioning_.begin_ota())
            return json_response(request, "403 Forbidden", "{\"error\":\"Healthy firmware and stable network required\"}");
        const auto* running = esp_ota_get_running_partition();
        const auto* selected = esp_ota_get_boot_partition();
        esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
        const auto state_result = running ? esp_ota_get_state_partition(running, &state) : ESP_FAIL;
        bool success = state_result == ESP_OK && state == ESP_OTA_IMG_VALID;
        if (!success && running && selected && running == selected &&
            (state_result == ESP_ERR_NOT_FOUND || (state_result == ESP_OK && state == ESP_OTA_IMG_UNDEFINED))) {
            success = esp_ota_set_boot_partition(running) == ESP_OK && esp_ota_mark_app_valid_cancel_rollback() == ESP_OK;
        }
        if (success) ota_boot_guard_baseline_confirmed();
        provisioning_.end_ota();
        return json_response(request, success ? "200 OK" : "503 Service Unavailable", success ?
            "{\"status\":\"baseline_ready\"}" : "{\"error\":\"Unable to confirm baseline; USB recovery may be required\"}");
    }
    if (path == "/api/ota") {
        OtaJournal journal(storage_);
        OtaJournalEntry entry;
        const auto result = journal.load(&entry);
        const auto* running = esp_ota_get_running_partition();
        const auto* selected = esp_ota_get_boot_partition();
        const auto* app = esp_app_get_description();
        esp_ota_img_states_t running_state = ESP_OTA_IMG_UNDEFINED;
        const bool baseline = running && esp_ota_get_state_partition(running, &running_state) == ESP_OK &&
            running_state == ESP_OTA_IMG_VALID;
        const std::string status = result == StoreResult::NotFound ? "idle" : result == StoreResult::Ok ? "reconciling" : "unavailable";
        return json_response(request, "200 OK", "{\"status\":" + json_quote(status) +
            ",\"version\":" + json_quote(app ? app->version : "unknown") +
            ",\"running\":" + json_quote(running ? running->label : "unknown") +
            ",\"selected\":" + json_quote(selected ? selected->label : "unknown") +
            ",\"baseline_ready\":" + (baseline ? "true" : "false") +
            ",\"pending_verification\":" + (ota_boot_guard_pending() ? "true}" : "false}"));
    }
    if (path == "/api/status") return json_response(request, "200 OK", device_status_json(provisioning_, door_sensor_, time_service_, audit_));
    if (path == "/api/ntp" && request->method == HTTP_GET) {
        std::string server;
        const StoreResult result = config_.load_ntp_server(&server);
        if (result != StoreResult::Ok && result != StoreResult::NotFound)
            return json_response(request, "503 Service Unavailable", "{\"error\":\"NTP settings unavailable\"}");
        return json_response(request, "200 OK", "{\"server\":" + json_quote(server) + "}");
    }
    if (path == "/api/ntp") {
        if (settings_restart_.busy())
            return json_response(request, "409 Conflict", "{\"error\":\"NTP settings reboot is pending\"}");
        if (!settings_restart_.reserve())
            return json_response(request, "503 Service Unavailable", "{\"error\":\"NTP settings unavailable\"}");
        if (!valid_ntp_server(fields["server"])) {
            settings_restart_.cancel();
            return json_response(request, "400 Bad Request", "{\"error\":\"Invalid NTP server\"}");
        }
        if (config_.save_ntp_server(fields["server"]) != StoreResult::Ok) {
            settings_restart_.cancel();
            return json_response(request, "503 Service Unavailable", "{\"error\":\"NTP settings unavailable\"}");
        }
        settings_restart_.finalize();
        const esp_err_t response = json_response(request, "202 Accepted", "{\"reboot_required\":true}");
        settings_restart_.response_finished();
        return response;
    }
    if (path == "/api/fingerprints") return json_response(request, "200 OK", fingerprints_.snapshot_json());
    if (path == "/api/gate-pulse" && request->method == HTTP_GET)
        return json_response(request, "200 OK", fingerprints_.gate_pulse_json());
    if (path == "/api/gate-pulse") {
        uint32_t milliseconds = 0;
        if (!parse_unsigned(fields["milliseconds"], kMaxGatePulseMs, &milliseconds) || !valid_gate_pulse_ms(milliseconds))
            return json_response(request, "400 Bad Request", "{\"error\":\"Pulse must be an integer from 50 to 1000 milliseconds\"}");
        const CommandReceipt receipt = fingerprints_.set_gate_pulse(milliseconds);
        if (!receipt.id) return json_response(request, "503 Service Unavailable", "{\"error\":\"Fingerprint command queue is full or unavailable\"}");
        return json_response(request, "202 Accepted", "{\"command_id\":" + std::to_string(receipt.id) + "}");
    }
    if (path == "/api/door-sensor") {
        if ((fields["enabled"] != "true" && fields["enabled"] != "false") ||
            (fields["contact"] != "nc" && fields["contact"] != "no"))
            return json_response(request, "400 Bad Request", "{\"error\":\"enabled must be true/false and contact must be nc/no\"}");
        const DoorSensorConfig config{fields["enabled"] == "true", fields["contact"] == "nc"};
        const uint64_t command_id = door_sensor_.configure(config);
        if (!command_id)
            return json_response(request, "503 Service Unavailable", "{\"error\":\"Door sensor command queue is busy or unavailable\"}");
        return json_response(request, "202 Accepted", "{\"command_id\":" + std::to_string(command_id) +
                             ",\"command_boot_id\":" + std::to_string(door_sensor_.command_boot_id()) + "}");
    }
    if (path == "/api/enrollment/start" || path == "/api/enrollment/cancel" ||
        path == "/api/users/rename" || path == "/api/users/role" || path == "/api/users/delete") {
        FingerprintCommand command{};
        uint32_t parsed = 0;
        if (path == "/api/enrollment/start") {
            command.type = FingerprintCommandType::Enroll;
            command.name = fields["name"];
            if (command.name.size() > 64) return json_response(request, "400 Bad Request", "{\"error\":\"Name exceeds 64 bytes\"}");
        } else if (path == "/api/enrollment/cancel") {
            command.type = FingerprintCommandType::Cancel;
            if (!parse_unsigned(fields["operation_id"], UINT32_MAX, &parsed) || !parsed)
                return json_response(request, "400 Bad Request", "{\"error\":\"Invalid enrollment operation ID\"}");
            command.operation_id = parsed;
        } else {
            if (!parse_unsigned(fields["slot"], UserRegistry::kSlotCount - 1, &parsed))
                return json_response(request, "400 Bad Request", "{\"error\":\"Invalid slot\"}");
            command.slot = parsed;
            if (path == "/api/users/rename") {
                command.type = FingerprintCommandType::Rename;
                command.name = fields["name"];
                if (command.name.empty() || command.name.size() > 64)
                    return json_response(request, "400 Bad Request", "{\"error\":\"Name must be 1 to 64 bytes\"}");
            } else if (path == "/api/users/role") {
                command.type = FingerprintCommandType::SetRole;
                if (fields["role"] != "User" && fields["role"] != "Master")
                    return json_response(request, "400 Bad Request", "{\"error\":\"Role must be User or Master\"}");
                command.role = fields["role"] == "Master" ? Role::Master : Role::User;
            } else command.type = FingerprintCommandType::Delete;
        }
        const CommandReceipt receipt = fingerprints_.submit(command);
        if (!receipt.id) return json_response(request, "503 Service Unavailable", "{\"error\":\"Fingerprint command queue is full or unavailable\"}");
        return json_response(request, "202 Accepted", "{\"command_id\":" + std::to_string(receipt.id) + "}");
    }
    return json_response(request, "404 Not Found", "{\"error\":\"Unknown endpoint\"}");
}
}
