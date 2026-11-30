#include "http_server.hpp"
#include "api_router.hpp"
#include "audit_event_format.hpp"
#include "ota_boot_guard.hpp"
#include "ota_boot_health.hpp"
#include "ota_target_esp.hpp"
#include "ota_transaction.hpp"
#include "ota_restart_safety.hpp"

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
constexpr TickType_t kSseSenderWakePeriod = pdMS_TO_TICKS(1000);
constexpr uint16_t kSsePort = 8443;
constexpr uint16_t kAdminControlPort = 32768;
constexpr uint16_t kSseControlPort = 32769;
constexpr uint64_t kOtaTotalTimeoutMs = 300000;
constexpr uint64_t kOtaIdleTimeoutMs = 10000;
constexpr uint32_t kOtaRestartStack = 4096;
constexpr TickType_t kOtaRestartBound = pdMS_TO_TICKS(30000);
constexpr size_t kOtaBufferSize = 4096;
extern const unsigned char kPageStart[] asm("_binary_index_html_start");
extern const unsigned char kPageEnd[] asm("_binary_index_html_end");

uint64_t now_ms() { return esp_timer_get_time() / 1000; }

bool request_from_ap_subnet(httpd_req_t* request)
{
    sockaddr_in peer = {};
    socklen_t size = sizeof(peer);
    if (getpeername(httpd_req_to_sockfd(request), reinterpret_cast<sockaddr*>(&peer), &size) != 0 ||
        peer.sin_family != AF_INET) return false;
    return (ntohl(peer.sin_addr.s_addr) & 0xffffff00U) == 0xc0a80400U;
}

std::string device_status_json(Provisioning& provisioning, const DoorSensor& door_sensor, const TimeService& time_service)
{
    std::string status = provisioning.status_json();
    if (!status.empty() && status.back() == '}') status.pop_back();
    return status + ",\"door\":" + door_sensor.status_json() + ",\"time\":" + time_service.status_json() + "}";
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

void clear_cookie(httpd_req_t* request)
{
    httpd_resp_set_hdr(request, "Set-Cookie", "__Host-fg_session=; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=0");
}

std::string session_json(const Session& session)
{
    return "{\"csrf\":\"" + session.csrf + "\",\"password_change_required\":" +
        (session.password_change_required ? "true}" : "false}");
}

void ota_restart_task(void*)
{
    uint32_t command = 0;
    const bool notified = xTaskNotifyWait(0, UINT32_MAX, &command, kOtaRestartBound) == pdTRUE;
    if (notified && command == 2) {
        vTaskDelete(nullptr);
        return;
    }
    if (!ota_prepare_safe_restart()) ESP_LOGE(kLogTag, "Failed to force gate outputs inactive before restart");
    esp_restart();
}

}

struct SseWakeTarget {
    explicit SseWakeTarget(uint32_t value) : generation(value) {}

    void wake() const
    {
        if (const TaskHandle_t task = handler.load()) xTaskNotifyGive(task);
    }

    const uint32_t generation;
    std::atomic<TaskHandle_t> handler{nullptr};
};

class HttpSseTransport final : public SseTransport {
public:
    explicit HttpSseTransport(httpd_req_t* request) : request_(request) {}

    bool send(const std::string& frame) override
    {
        return httpd_resp_send_chunk(request_, frame.data(), frame.size()) == ESP_OK;
    }

private:
    httpd_req_t* request_;
};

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
    stopping_.store(false);
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
    config.httpd.ctrl_port = kAdminControlPort;
    config.httpd.max_uri_handlers = 33;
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
    for (const Route route : {Route{"/", HTTP_GET}, {"/api/login", HTTP_POST}, {"/api/session", HTTP_GET},
                            {"/api/password", HTTP_POST}, {"/api/logout", HTTP_POST}, {"/api/status", HTTP_GET},
                            {"/api/wifi", HTTP_POST}, {"/api/acknowledge", HTTP_POST},
                            {"/api/fingerprints", HTTP_GET}, {"/api/enrollment/start", HTTP_POST},
                            {"/api/enrollment/cancel", HTTP_POST}, {"/api/users/rename", HTTP_POST},
                             {"/api/users/role", HTTP_POST}, {"/api/users/delete", HTTP_POST},
                                {"/api/network/recovery", HTTP_POST}, {"/api/network/ap-password", HTTP_POST},
                               {"/api/door-sensor", HTTP_POST}, {"/api/gate-pulse", HTTP_GET},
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
                               Route{"/api/v1/status", HTTP_GET}, Route{"/api/v1/events", HTTP_GET},
                               Route{"/api/v1/gate/open", HTTP_POST}}) {
        const httpd_uri_t uri = {.uri = route.uri, .method = route.method, .handler = handler, .user_ctx = this};
        const esp_err_t result = httpd_register_uri_handler(server_, &uri);
        if (result != ESP_OK) { httpd_ssl_stop(server_); server_ = nullptr; return result; }
    }
    ota_boot_guard_ready(OtaBootHealth::kAdmin);
    httpd_ssl_config_t sse_config = HTTPD_SSL_CONFIG_DEFAULT();
    sse_config.httpd.ctrl_port = kSseControlPort;
    sse_config.port_secure = kSsePort;
    sse_config.httpd.max_uri_handlers = 1;
    sse_config.httpd.max_open_sockets = 1;
    sse_config.httpd.send_wait_timeout = 1;
    sse_config.httpd.max_resp_headers = 12;
    sse_config.httpd.stack_size = 8192;
    sse_config.tls_handshake_timeout_ms = 5000;
    sse_config.servercert = identity_.certificate().data();
    sse_config.servercert_len = identity_.certificate().size();
    sse_config.prvtkey_pem = identity_.private_key().data();
    sse_config.prvtkey_len = identity_.private_key().size();
    if (httpd_ssl_start(&sse_server_, &sse_config) != ESP_OK) {
        sse_server_ = nullptr;
        ESP_LOGE(kLogTag, "SSE HTTPS unavailable; administration remains active");
    } else {
        const httpd_uri_t route = {.uri = "/api/v1/events/stream", .method = HTTP_GET, .handler = stream_handler, .user_ctx = this};
        if (httpd_register_uri_handler(sse_server_, &route) != ESP_OK) {
            stopping_.store(true);
            httpd_ssl_stop(sse_server_);
            sse_server_ = nullptr;
            stopping_.store(false);
            ESP_LOGE(kLogTag, "SSE route unavailable; administration remains active");
        }
    }
    ESP_LOGI(kLogTag, "HTTPS ready: https://%s.local/ (or device IP)", provisioning_.hostname().c_str());
    // Объявляем только реально работающий HTTPS-сервис, один раз на загрузку.
    esp_err_t result = mdns_init();
    if (result == ESP_OK) result = mdns_hostname_set(provisioning_.hostname().c_str());
    if (result == ESP_OK) result = mdns_instance_name_set("Finger Gate");
    if (result == ESP_OK) result = mdns_service_add(nullptr, "_https", "_tcp", 443, nullptr, 0);
    if (result != ESP_OK) ESP_LOGE(kLogTag, "mDNS unavailable: %s; HTTPS still accessible by IP", esp_err_to_name(result));
    return ESP_OK;
}

esp_err_t AdminServer::handler(httpd_req_t* request)
{
    return static_cast<AdminServer*>(request->user_ctx)->handle(request);
}

esp_err_t AdminServer::stream_handler(httpd_req_t* request)
{
    return static_cast<AdminServer*>(request->user_ctx)->handle_stream(request);
}

void AdminServer::close_stream()
{
    stream_.request_close();
    std::shared_ptr<SseWakeTarget> wake_target;
    {
        std::lock_guard<std::mutex> lock(sse_wake_mutex_);
        wake_target = sse_wake_target_;
    }
    if (wake_target) wake_target->wake();
}

void AdminServer::stop_servers()
{
    stopping_.store(true);
    close_stream();
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(sse_wake_mutex_);
            if (!sse_wake_target_) break;
        }
        vTaskDelay(1);
    }
    if (sse_server_) {
        httpd_ssl_stop(sse_server_);
        sse_server_ = nullptr;
    }
    if (server_) {
        httpd_ssl_stop(server_);
        server_ = nullptr;
    }
}

esp_err_t AdminServer::handle_stream(httpd_req_t* request)
{
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(request, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(request, "Referrer-Policy", "no-referrer");
    if (!header(request, "Cookie").empty() || !header(request, "X-CSRF-Token").empty())
        return json_response(request, "400 Bad Request", "{\"error\":\"Hub routes do not accept session credentials\"}");
    uint32_t generation = 0;
    const HubAuthResult access = hub_auth_.authorize_bearer(header(request, "Authorization"), now_ms(), &generation);
    if (access != HubAuthResult::Ok) {
        publish(AuditType::Authentication, AuditResultCode::Rejected, AuditSource::Hub);
        if (access == HubAuthResult::RateLimited) {
            httpd_resp_set_hdr(request, "Retry-After", "60");
            return json_response(request, "429 Too Many Requests", "{\"error\":\"Too many token attempts\"}");
        }
        return json_response(request, access == HubAuthResult::Malformed ? "400 Bad Request" : "401 Unauthorized", "{\"error\":\"Invalid Bearer token\"}");
    }
    AuditCursor cursor;
    if (!parse_event_cursor(header(request, "Last-Event-ID"), &cursor))
        return json_response(request, "400 Bad Request", "{\"error\":\"Invalid Last-Event-ID\"}");
    if (stopping_.load() || !sse_server_)
        return json_response(request, "503 Service Unavailable", "{\"error\":\"Event stream unavailable\"}");
    uint32_t confirmed_generation = 0;
    if (hub_auth_.authorize_bearer(header(request, "Authorization"), now_ms(), &confirmed_generation) != HubAuthResult::Ok ||
        confirmed_generation != generation)
        return json_response(request, "401 Unauthorized", "{\"error\":\"Invalid Bearer token\"}");
    auto event_stream = std::make_shared<AuditEventStream>(audit_, 8);
    auto wake_target = std::shared_ptr<SseWakeTarget>(new (std::nothrow) SseWakeTarget(generation));
    if (!wake_target)
        return json_response(request, "503 Service Unavailable", "{\"error\":\"Event stream unavailable\"}");
    event_stream->set_ready_callback([wake_target] { wake_target->wake(); });
    auto session = std::make_shared<SseSession>(event_stream, generation, now_ms());
    const EventStreamResult result = stream_.admit(session, cursor);
    if (result != EventStreamResult::Ok) {
        event_stream->set_ready_callback({});
        event_stream->close();
        const char* status = result == EventStreamResult::Busy || result == EventStreamResult::Reset ? "409 Conflict" : "503 Service Unavailable";
        return json_response(request, status, "{\"error\":\"Event cursor requires reset or stream is busy\"}");
    }
    wake_target->handler.store(xTaskGetCurrentTaskHandle());
    {
        std::lock_guard<std::mutex> lock(sse_wake_mutex_);
        if (!stopping_.load()) sse_wake_target_ = wake_target;
    }
    httpd_resp_set_type(request, "text/event-stream");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    session->attach(std::make_shared<HttpSseTransport>(request));
    while (!stopping_.load() && !session->completed()) {
        if (session->process([this] { return hub_auth_.generation(); }, now_ms())) continue;
        if (!session->completed()) ulTaskNotifyTake(pdTRUE, kSseSenderWakePeriod);
    }
    esp_err_t terminal_result = ESP_OK;
    if (!session->write_failed()) terminal_result = httpd_resp_send_chunk(request, nullptr, 0);
    event_stream->close();
    event_stream->set_ready_callback({});
    wake_target->handler.store(nullptr);
    {
        std::lock_guard<std::mutex> lock(sse_wake_mutex_);
        if (sse_wake_target_ == wake_target) sse_wake_target_.reset();
    }
    stream_.release(session);
    return session->write_failed() ? ESP_FAIL : terminal_result;
}

esp_err_t AdminServer::handle_ota_upload(httpd_req_t* request)
{
    const auto reject = [request](const char* status, const char* message) {
        httpd_resp_set_hdr(request, "Connection", "close");
        json_response(request, status, message);
        return ESP_FAIL;
    };
    if (ota_boot_guard_pending())
        return reject("403 Forbidden", "{\"error\":\"OTA requires validated firmware\"}");
    if (header(request, "Content-Type") != "application/octet-stream" ||
        !header(request, "Transfer-Encoding").empty() || request->content_len <= 0 ||
        static_cast<size_t>(request->content_len) > OtaTransaction::kMaximumSize)
        return reject("400 Bad Request", "{\"error\":\"Expected a bounded raw firmware image\"}");
    if (!provisioning_.begin_ota())
        return reject("409 Conflict", "{\"error\":\"Network transition or OTA operation in progress\"}");

    OtaLeaseGuard lease([this] { provisioning_.end_ota(); });

    std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[kOtaBufferSize]);
    EspOtaTarget target(storage_, audit_);
    OtaTransaction transaction(target);
    if (!buffer || transaction.begin(request->content_len) != OtaTransactionResult::Ok) {
        return reject("503 Service Unavailable", "{\"error\":\"OTA storage unavailable\"}");
    }
    const uint64_t started = now_ms();
    uint64_t last_progress = started;
    while (transaction.received() < static_cast<size_t>(request->content_len)) {
        const auto now = now_ms();
        if (now - started >= kOtaTotalTimeoutMs || now - last_progress >= kOtaIdleTimeoutMs) {
            return reject("408 Request Timeout", "{\"error\":\"OTA upload timed out\"}");
        }
        const auto remaining = static_cast<size_t>(request->content_len) - transaction.received();
        const int received = httpd_req_recv(request, reinterpret_cast<char*>(buffer.get()), std::min(remaining, kOtaBufferSize));
        if (received == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (received <= 0 || transaction.write(buffer.get(), static_cast<size_t>(received)) != OtaTransactionResult::Ok) {
            return ESP_FAIL;
        }
        last_progress = now_ms();
    }

    TaskHandle_t restart = nullptr;
    fingerprints_.inhibit_gate(true);
    if (xTaskCreate(ota_restart_task, "ota_restart", kOtaRestartStack, nullptr, 4, &restart) != pdPASS) {
        fingerprints_.inhibit_gate(false);
        return reject("503 Service Unavailable", "{\"error\":\"Restart coordinator unavailable\"}");
    }
    const auto outcome = transaction.finish();
    if (outcome != OtaTransactionResult::RestartRequired && outcome != OtaTransactionResult::RestartRequiredUncertain) {
        xTaskNotify(restart, 2, eSetValueWithOverwrite);
        fingerprints_.inhibit_gate(false);
        return reject("400 Bad Request", "{\"error\":\"Firmware validation or preparation failed\"}");
    }
    lease.keep_until_restart();
    const auto sent = json_response(request, "202 Accepted", outcome == OtaTransactionResult::RestartRequired ?
        "{\"status\":\"restarting\",\"selection\":\"selected\"}" :
        "{\"status\":\"restarting\",\"selection\":\"unknown\"}");
    xTaskNotify(restart, 1, eSetValueWithOverwrite);
    return sent;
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
        httpd_resp_set_type(request, "text/html; charset=utf-8");
        httpd_resp_set_hdr(request, "Content-Security-Policy", "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'");
        return httpd_resp_send(request, reinterpret_cast<const char*>(kPageStart), kPageEnd - kPageStart);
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
    const bool mutation = request->method == HTTP_POST || request->method == HTTP_DELETE;
    if (mutation && request->method == HTTP_POST) {
        const std::string origin = header(request, "Origin");
        if (header(request, "Sec-Fetch-Site") == "cross-site" ||
            (!origin.empty() && origin != "https://" + header(request, "Host"))) {
            return json_response(request, "403 Forbidden", "{\"error\":\"Cross-origin request denied\"}");
        }
    }
    const std::string token = session_cookie_token(header(request, "Cookie"));
    const std::string csrf = header(request, "X-CSRF-Token");
    Session session;
    if (!hub_api && path != "/api/login") {
        const bool allow_change = path == "/api/session" || path == "/api/password" || path == "/api/logout";
        const AuthResult access = auth_.authorize(token, csrf, mutation, allow_change, now_ms(), &session);
        if (access != AuthResult::Ok) {
            publish(AuditType::Authentication, AuditResultCode::Rejected);
            return auth_response(request, access);
        }
    }
    if (path == "/api/ota/upload") return handle_ota_upload(request);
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
        if (path == "/api/login") allowed = {"username", "password"};
        if (path == "/api/v1/gate/open") allowed = {"request_id"};
        if (path == "/api/password") allowed = {"new_password"};
        if (path == "/api/wifi") allowed = {"ssid", "password"};
        if (path == "/api/network/ap-password") allowed = {"password"};
        if (path == "/api/enrollment/start") allowed = {"name"};
        if (path == "/api/enrollment/cancel") allowed = {"operation_id"};
        if (path == "/api/users/rename") allowed = {"slot", "name"};
        if (path == "/api/users/role") allowed = {"slot", "role"};
        if (path == "/api/users/delete") allowed = {"slot"};
        if (path == "/api/door-sensor") allowed = {"enabled", "contact"};
        if (path == "/api/gate-pulse") allowed = {"milliseconds"};
        if (!parse_admin_json(header(request, "Content-Type"), body, allowed, &fields)) {
            return json_response(request, "400 Bad Request", "{\"error\":\"Expected a JSON object with known string fields\"}");
        }
    }
    if (path == "/api/hub/token") {
        if (request->method == HTTP_DELETE) {
            const HubAuthResult result = hub_auth_.revoke();
            if (result == HubAuthResult::Ok) close_stream();
            publish(AuditType::Authentication, result == HubAuthResult::Ok ? AuditResultCode::Accepted : AuditResultCode::Failed);
            return json_response(request, result == HubAuthResult::Ok ? "200 OK" : "503 Service Unavailable", "{\"ok\":true}");
        }
        std::string token;
        const HubAuthResult result = hub_auth_.create_or_rotate(&token);
        if (result == HubAuthResult::Ok) close_stream();
        publish(AuditType::Authentication, result == HubAuthResult::Ok ? AuditResultCode::Accepted : AuditResultCode::Failed);
        return result == HubAuthResult::Ok ? json_response(request, "200 OK", "{\"token\":" + json_quote(token) + ",\"api_version\":1}") :
            json_response(request, "503 Service Unavailable", "{\"error\":\"Hub token storage unavailable\"}");
    }
    if (path == "/api/audit") {
        AuditPage page;
        if (audit_.store().read_after({}, AuditStore::kRecordCapacity, &page) != AuditResult::Ok)
            return json_response(request, "503 Service Unavailable", "{\"error\":\"Audit storage unavailable\"}");
        httpd_resp_set_type(request, "application/json");
        if (httpd_resp_sendstr_chunk(request, "{\"events\":[") != ESP_OK) return ESP_FAIL;
        for (size_t index = 0; index < page.events.size(); ++index) {
            if (index && httpd_resp_sendstr_chunk(request, ",") != ESP_OK) return ESP_FAIL;
            const auto body = audit_event_rest_json(page.events[index]);
            if (httpd_resp_send_chunk(request, body.data(), body.size()) != ESP_OK) return ESP_FAIL;
        }
        if (httpd_resp_sendstr_chunk(request, "]}") != ESP_OK) return ESP_FAIL;
        return httpd_resp_send_chunk(request, nullptr, 0);
    }
    if (path == "/api/audit/clear") {
        const bool cleared = audit_.clear();
        publish(AuditType::System, cleared ? AuditResultCode::Cleared : AuditResultCode::Failed);
        return json_response(request, cleared ? "200 OK" : "503 Service Unavailable", "{\"ok\":true}");
    }
    if (path == "/api/v1/status")
        return json_response(request, "200 OK", "{\"api_version\":1,\"schema_version\":1,\"device\":" + device_status_json(provisioning_, door_sensor_, time_service_) + "}");
    if (path == "/api/v1/events") {
        EventQuery event_query;
        if (!parse_event_query(query, &event_query))
            return json_response(request, "400 Bad Request", "{\"error\":\"Invalid events query\"}");
        AuditPage page;
        const AuditResult result = audit_.store().read_after(event_query.after, event_query.limit, &page);
        AuditPage retained;
        const AuditResult retained_result = audit_.store().read_after({}, AuditStore::kRecordCapacity, &retained);
        if (result == AuditResult::Invalid && retained_result == AuditResult::Ok) {
            const std::string first = retained.events.empty() ? "0:0" :
                std::to_string(retained.events.front().id.epoch) + ":" + std::to_string(retained.events.front().id.sequence);
            const std::string last = retained.events.empty() ? "0:0" :
                std::to_string(retained.events.back().id.epoch) + ":" + std::to_string(retained.events.back().id.sequence);
            return json_response(request, "409 Conflict", "{\"error\":\"Event cursor requires reset\",\"retained_from\":" +
                json_quote(first) + ",\"retained_to\":" + json_quote(last) + "}");
        }
        if (result != AuditResult::Ok) return json_response(request, "503 Service Unavailable", "{\"error\":\"Audit storage unavailable\"}");
        if (retained_result != AuditResult::Ok) return json_response(request, "503 Service Unavailable", "{\"error\":\"Audit storage unavailable\"}");
        std::string body = "{\"api_version\":1,\"events\":[";
        bool comma = false;
        for (const auto& event : page.events) {
            if (comma) body += ',';
            comma = true;
            body += audit_event_json(event);
        }
        const std::string first = retained.events.empty() ? "0:0" :
            std::to_string(retained.events.front().id.epoch) + ":" + std::to_string(retained.events.front().id.sequence);
        const std::string last = retained.events.empty() ? "0:0" :
            std::to_string(retained.events.back().id.epoch) + ":" + std::to_string(retained.events.back().id.sequence);
        return json_response(request, "200 OK", body + "],\"next_after\":" +
            json_quote(std::to_string(page.next_after.epoch) + ":" + std::to_string(page.next_after.sequence)) +
            ",\"has_more\":" + (page.has_more ? "true" : "false") + ",\"retained_from\":" +
            json_quote(first) + ",\"retained_to\":" + json_quote(last) + "}");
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
    if (path == "/api/login") {
        const AuthResult result = auth_.login(fields["username"], fields["password"], now_ms(), &session);
        ESP_LOGI(kLogTag, "Audit: login result %d", static_cast<int>(result));
        publish(AuditType::Authentication, result == AuthResult::Ok ? AuditResultCode::Granted : AuditResultCode::Rejected);
        if (result != AuthResult::Ok) return auth_response(request, result);
        const std::string cookie = std::string(kSessionCookie) + "=" + session.token + "; Path=/; Secure; HttpOnly; SameSite=Strict";
        httpd_resp_set_hdr(request, "Set-Cookie", cookie.c_str());
        return json_response(request, "200 OK", session_json(session));
    }
    if (path == "/api/session") return json_response(request, "200 OK", session_json(session));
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
    if (path == "/api/status") return json_response(request, "200 OK", device_status_json(provisioning_, door_sensor_, time_service_));
    if (path == "/api/maintenance" && request->method == HTTP_GET)
        return json_response(request, "200 OK", provisioning_.maintenance_json());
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
    if (path == "/api/password") {
        const AuthResult result = auth_.change_password(token, csrf, fields["new_password"], now_ms());
        ESP_LOGI(kLogTag, "Audit: password replacement result %d", static_cast<int>(result));
        publish(AuditType::Authentication, result == AuthResult::Ok ? AuditResultCode::Accepted : AuditResultCode::Failed);
        if (result == AuthResult::Ok) clear_cookie(request);
        return auth_response(request, result);
    }
    if (path == "/api/logout") {
        const AuthResult result = auth_.logout(token, csrf, now_ms());
        publish(AuditType::Authentication, result == AuthResult::Ok ? AuditResultCode::Accepted : AuditResultCode::Failed);
        if (result == AuthResult::Ok) clear_cookie(request);
        return auth_response(request, result);
    }
    if (path == "/api/wifi" || path == "/api/acknowledge" || path == "/api/network/recovery" ||
        path == "/api/network/ap-password" || path == "/api/maintenance") {
        const auto operation = path == "/api/wifi" ? NetworkOperation::Configure :
            path == "/api/acknowledge" ? NetworkOperation::Acknowledge :
            path == "/api/network/recovery" ? NetworkOperation::Recovery :
            path == "/api/network/ap-password" ? NetworkOperation::ApPassword :
            request->method == HTTP_POST ? NetworkOperation::MaintenanceStart : NetworkOperation::MaintenanceStop;
        if ((operation == NetworkOperation::MaintenanceStart || operation == NetworkOperation::MaintenanceStop) &&
            (!provisioning_.ap_active() || !request_from_ap_subnet(request)))
            return json_response(request, "403 Forbidden", "{\"error\":\"Maintenance mode requires the active FingerGate access point\"}");
        const WifiCredentials credentials = operation == NetworkOperation::Configure ? WifiCredentials{fields["ssid"], fields["password"]} : WifiCredentials{};
        if ((operation == NetworkOperation::Configure && !valid_wifi_credentials(credentials)) ||
            (operation == NetworkOperation::ApPassword && !valid_ap_password(fields["password"]))) {
            publish(AuditType::Network, AuditResultCode::Failed);
            return json_response(request, "400 Bad Request", "{\"error\":\"Invalid Wi-Fi settings; AP password must be 8 to 63 printable ASCII bytes\"}");
        }
        const uint32_t id = provisioning_.reserve(operation, credentials,
            operation == NetworkOperation::ApPassword ? fields["password"] : "");
        if (!id) {
            publish(AuditType::Network, AuditResultCode::Failed);
            return json_response(request, "503 Service Unavailable", "{\"error\":\"Network operation busy or unavailable in current state\"}");
        }
        publish(AuditType::Network, AuditResultCode::Accepted);
        const esp_err_t sent = json_response(request, "202 Accepted", "{\"command_id\":" + std::to_string(id) + "}");
        provisioning_.finish_response(id, sent == ESP_OK);
        return sent;
    }
    return json_response(request, "404 Not Found", "{\"error\":\"Unknown endpoint\"}");
}
}
