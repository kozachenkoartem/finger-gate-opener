#include "sse_transport_adapter.hpp"

#include "api_router.hpp"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"

#include <new>
#include <string>

namespace fg {
namespace {
constexpr char kLogTag[] = "sse_https";
constexpr size_t kMaxHeader = 1024;
constexpr TickType_t kSenderWakePeriod = pdMS_TO_TICKS(1000);
constexpr uint16_t kSsePort = 8443;
constexpr uint16_t kSseControlPort = 32769;

uint64_t now_ms() { return esp_timer_get_time() / 1000; }

std::string header(httpd_req_t* request, const char* name)
{
    const size_t size = httpd_req_get_hdr_value_len(request, name);
    if (!size || size > kMaxHeader) return {};
    std::string value(size + 1, '\0');
    if (httpd_req_get_hdr_value_str(request, name, value.data(), value.size()) != ESP_OK) return {};
    value.resize(size);
    return value;
}

esp_err_t json_response(httpd_req_t* request, const char* status, const std::string& body)
{
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request, body.data(), body.size());
}

class HttpSseTransport final : public SseTransport {
public:
    explicit HttpSseTransport(httpd_req_t* request) : request_(request) {}
    bool send(const std::string& frame) override { return httpd_resp_send_chunk(request_, frame.data(), frame.size()) == ESP_OK; }
private:
    httpd_req_t* request_;
};
}

struct SseWakeTarget {
    explicit SseWakeTarget(uint32_t value) : generation(value) {}
    void wake() const { if (const TaskHandle_t task = handler.load()) xTaskNotifyGive(task); }
    const uint32_t generation;
    std::atomic<TaskHandle_t> handler{nullptr};
};

SseTransportAdapter::SseTransportAdapter(AuditPublisher& audit, HubAuth& hub_auth) : audit_(audit), hub_auth_(hub_auth) {}

esp_err_t SseTransportAdapter::start(TlsIdentity& identity)
{
    stopping_.store(false);
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
    config.httpd.ctrl_port = kSseControlPort;
    config.port_secure = kSsePort;
    config.httpd.max_uri_handlers = 1;
    config.httpd.max_open_sockets = 1;
    config.httpd.send_wait_timeout = 1;
    config.httpd.max_resp_headers = 12;
    config.httpd.stack_size = 8192;
    config.tls_handshake_timeout_ms = 5000;
    config.servercert = identity.certificate().data();
    config.servercert_len = identity.certificate().size();
    config.prvtkey_pem = identity.private_key().data();
    config.prvtkey_len = identity.private_key().size();
    if (httpd_ssl_start(&server_, &config) != ESP_OK) return ESP_FAIL;
    const httpd_uri_t route = {.uri = "/api/v1/events/stream", .method = HTTP_GET, .handler = handler, .user_ctx = this};
    if (httpd_register_uri_handler(server_, &route) == ESP_OK) return ESP_OK;
    stopping_.store(true);
    httpd_ssl_stop(server_);
    server_ = nullptr;
    stopping_.store(false);
    return ESP_FAIL;
}

void SseTransportAdapter::close()
{
    stream_.request_close();
    std::shared_ptr<SseWakeTarget> wake_target;
    { std::lock_guard<std::mutex> lock(wake_mutex_); wake_target = wake_target_; }
    if (wake_target) wake_target->wake();
}

void SseTransportAdapter::stop()
{
    stopping_.store(true);
    close();
    for (;;) {
        { std::lock_guard<std::mutex> lock(wake_mutex_); if (!wake_target_) break; }
        vTaskDelay(1);
    }
    if (server_) {
        httpd_ssl_stop(server_);
        server_ = nullptr;
    }
}

esp_err_t SseTransportAdapter::handler(httpd_req_t* request)
{
    return static_cast<SseTransportAdapter*>(request->user_ctx)->handle(request);
}

esp_err_t SseTransportAdapter::handle(httpd_req_t* request)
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
        AuditRecord event;
        event.type = AuditType::Authentication;
        event.result = AuditResultCode::Rejected;
        event.source = AuditSource::Hub;
        event.elapsed_ms = now_ms();
        audit_.publish(event);
        if (access == HubAuthResult::RateLimited) {
            httpd_resp_set_hdr(request, "Retry-After", "60");
            return json_response(request, "429 Too Many Requests", "{\"error\":\"Too many token attempts\"}");
        }
        return json_response(request, access == HubAuthResult::Malformed ? "400 Bad Request" : "401 Unauthorized", "{\"error\":\"Invalid Bearer token\"}");
    }
    AuditCursor cursor;
    if (!parse_event_cursor(header(request, "Last-Event-ID"), &cursor))
        return json_response(request, "400 Bad Request", "{\"error\":\"Invalid Last-Event-ID\"}");
    if (stopping_.load() || !server_)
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
    { std::lock_guard<std::mutex> lock(wake_mutex_); if (!stopping_.load()) wake_target_ = wake_target; }
    httpd_resp_set_type(request, "text/event-stream");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    session->attach(std::make_shared<HttpSseTransport>(request));
    while (!stopping_.load() && !session->completed()) {
        if (session->process([this] { return hub_auth_.generation(); }, now_ms())) continue;
        if (!session->completed()) ulTaskNotifyTake(pdTRUE, kSenderWakePeriod);
    }
    esp_err_t terminal_result = ESP_OK;
    if (!session->write_failed()) terminal_result = httpd_resp_send_chunk(request, nullptr, 0);
    event_stream->close();
    event_stream->set_ready_callback({});
    wake_target->handler.store(nullptr);
    { std::lock_guard<std::mutex> lock(wake_mutex_); if (wake_target_ == wake_target) wake_target_.reset(); }
    stream_.release(session);
    return session->write_failed() ? ESP_FAIL : terminal_result;
}
}
