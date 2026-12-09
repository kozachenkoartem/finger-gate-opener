#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <chrono>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "http_server.hpp"
#include "config_store.hpp"
#include "ota_boot_guard.hpp"
#include "ota_target_esp.hpp"
#include "ota_restart_coordinator.hpp"
#include "ota_restart_safety.hpp"
#include "device_web/default_page.hpp"
#include "esp_https_server.h"
#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "freertos/task.h"

namespace {
void require(bool value, const char* label) { if (!value) { std::cerr << label << '\n'; std::abort(); } }
uint64_t clock_ms = 1;
bool hold = false, inhibited = false;
bool fail_task = false, fail_flash_write = false;
uint32_t image_length = 2;
unsigned aborts = 0, selections = 0;
unsigned restart_count = 0, shutdown_attempts = 0, delay_count = 0, drain_delays = 0, cancelled_tasks = 0;
unsigned settings_restart_tasks = 0;
uint32_t pending_notification = 0;
uint32_t random_counter = 42;
std::vector<std::string> trace;
esp_partition_t running{0x10, 0, 4096, "ota_0"}, next{0x11, 4096, 4096, "ota_1"};
std::vector<unsigned> notifications;
std::vector<TickType_t> waits;
std::vector<std::string> stream_chunks;
std::function<void()> chunk_action;
unsigned terminal_chunks = 0;
std::function<void()> stream_wait_action;
std::mutex stream_wait_mutex;
std::condition_variable stream_wait_entered, stream_wait_release;
bool stream_wait_blocked = false, stream_wait_entered_flag = false, stream_wait_can_return = false;
void (*task_entry)(void*) = nullptr;
void* task_context = nullptr;
std::map<std::pair<std::string, httpd_method_t>, esp_err_t (*)(httpd_req_t*)> registered_handlers;
std::map<std::pair<std::string, httpd_method_t>, httpd_handle_t> registered_servers;
std::map<std::pair<std::string, httpd_method_t>, void*> registered_contexts;
unsigned started_servers = 0, admin_route_limit = 0, admin_route_count = 0, stopped_servers = 0;
}

size_t httpd_req_get_hdr_value_len(httpd_req_t* req, const char* name) { return req->headers[name].size(); }
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t* req, const char* name, char* dst, size_t n) {
    const auto& s = req->headers[name]; if (n <= s.size()) return ESP_FAIL; std::memcpy(dst, s.c_str(), s.size()+1); return ESP_OK;
}
int httpd_req_recv(httpd_req_t* req, char* dst, size_t n) {
    n = std::min(n, req->body.size() - req->position);
    if (!n) return 0;
    std::memcpy(dst, req->body.data() + req->position, n); req->position += n; return static_cast<int>(n);
}
int httpd_req_to_sockfd(httpd_req_t*) { return -1; }
esp_err_t httpd_resp_set_hdr(httpd_req_t* req, const char* n, const char* v) { req->response_headers[n] = v; return ESP_OK; }
esp_err_t httpd_resp_set_status(httpd_req_t* req, const char* s) { req->status = s; return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t* req, const char* type) { req->response_type = type; return ESP_OK; }
esp_err_t httpd_resp_send(httpd_req_t* req, const char* s, long n) {
    if (s && n > 0) req->response.assign(s, n);
    if (req->block_send) task_entry(task_context);
    return req->fail_send ? ESP_FAIL : ESP_OK;
}
esp_err_t httpd_resp_send_chunk(httpd_req_t* req, const char* data, long size) {
    if (data) {
        stream_chunks.emplace_back(data, size); req->response.append(data, size);
        if (chunk_action) { auto action = std::move(chunk_action); action(); }
    }
    else ++terminal_chunks;
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr_chunk(httpd_req_t* req, const char* data) { if (data) req->response += data; return ESP_OK; }
esp_err_t httpd_ssl_start(httpd_handle_t* server, const httpd_ssl_config_t* config) {
    ++started_servers;
    if (started_servers == 1) admin_route_limit = config->httpd.max_uri_handlers;
    *server = reinterpret_cast<void*>(static_cast<uintptr_t>(started_servers));
    return ESP_OK;
}
esp_err_t httpd_ssl_stop(httpd_handle_t) { ++stopped_servers; return ESP_OK; }
esp_err_t httpd_register_uri_handler(httpd_handle_t server, const httpd_uri_t* uri) {
    if (server == reinterpret_cast<void*>(1) && ++admin_route_count > admin_route_limit) return ESP_FAIL;
    registered_handlers[{uri->uri, uri->method}] = uri->handler;
    registered_servers[{uri->uri, uri->method}] = server;
    registered_contexts[{uri->uri, uri->method}] = uri->user_ctx;
    return ESP_OK;
}
esp_err_t mdns_init() { return ESP_OK; }
esp_err_t mdns_hostname_set(const char*) { return ESP_OK; }
esp_err_t mdns_instance_name_set(const char*) { return ESP_OK; }
esp_err_t mdns_service_add(const char*, const char*, const char*, int, void*, size_t) { return ESP_OK; }
const char* esp_err_to_name(int) { return "error"; }
int64_t esp_timer_get_time() { return clock_ms * 1000; }
int xTaskCreate(void (*fn)(void*), const char* name, unsigned, void* ctx, UBaseType_t, TaskHandle_t* out) {
    if (fail_task) return 0;
    if (std::strcmp(name, "mqtt_restart") == 0) ++settings_restart_tasks;
    task_entry=fn; task_context=ctx; if (out) *out=reinterpret_cast<void*>(1); return pdPASS;
}
int xTaskNotify(TaskHandle_t, uint32_t cmd, eNotifyAction) { notifications.push_back(cmd); pending_notification = cmd; return pdTRUE; }
int xTaskNotifyWait(uint32_t, uint32_t, uint32_t* command, TickType_t timeout) {
    waits.push_back(timeout);
    if (!pending_notification) return pdFALSE;
    *command = pending_notification; pending_notification = 0; return pdTRUE;
}
void vTaskDelay(TickType_t ticks) {
    if (ticks == pdMS_TO_TICKS(1000)) ++drain_delays;
    else ++delay_count;
}
void vTaskDelete(TaskHandle_t) { ++cancelled_tasks; }
void esp_restart() { require(shutdown_attempts >= 3 && inhibited && hold, "restart requires safe gate and retained hold"); ++restart_count; }
TaskHandle_t xTaskGetCurrentTaskHandle() { return nullptr; }
void xTaskNotifyGive(TaskHandle_t) {}
uint32_t ulTaskNotifyTake(int, TickType_t) {
    std::function<void()> action;
    {
        std::unique_lock<std::mutex> lock(stream_wait_mutex);
        if (stream_wait_blocked) {
            stream_wait_entered_flag = true;
            stream_wait_entered.notify_all();
            stream_wait_release.wait(lock, [] { return stream_wait_can_return; });
        }
        action = std::move(stream_wait_action);
    }
    if (action) action();
    return 0;
}
const esp_app_desc_t* esp_app_get_description() { return nullptr; }
const esp_partition_t* esp_ota_get_running_partition() { return &running; }
const esp_partition_t* esp_ota_get_boot_partition() { return &running; }
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) { return &next; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t* state) { *state = ESP_OTA_IMG_VALID; return ESP_OK; }
esp_err_t esp_ota_set_boot_partition(const esp_partition_t*) { ++selections; return ESP_OK; }
esp_err_t esp_ota_mark_app_valid_cancel_rollback() { return ESP_OK; }
esp_err_t esp_ota_begin(const esp_partition_t*, size_t, esp_ota_handle_t* out) { *out=1; return ESP_OK; }
esp_err_t esp_ota_write(esp_ota_handle_t, const void*, size_t) { return fail_flash_write ? ESP_FAIL : ESP_OK; }
esp_err_t esp_ota_end(esp_ota_handle_t) { return ESP_OK; }
esp_err_t esp_ota_abort(esp_ota_handle_t) { ++aborts; trace.emplace_back("abort"); return ESP_OK; }
esp_err_t esp_image_verify(int, const esp_partition_pos_t*, esp_image_metadata_t* meta) { meta->image_len = image_length; return ESP_OK; }
uint32_t esp_random() { return ++random_counter; }
void mbedtls_sha256_init(mbedtls_sha256_context*) {}
void mbedtls_sha256_free(mbedtls_sha256_context*) {}
int mbedtls_sha256_starts(mbedtls_sha256_context*, int) { return 0; }
int mbedtls_sha256_update(mbedtls_sha256_context*, const unsigned char*, size_t) { return 0; }
int mbedtls_sha256_finish(mbedtls_sha256_context*, unsigned char* digest) { std::memset(digest, 1, 32); return 0; }
extern "C" const unsigned char _binary_finger_gate_extension_js_start[] = {0};
extern "C" const unsigned char _binary_finger_gate_extension_js_end[] = {0};
namespace device_web {
std::string_view default_stylesheet() { return "body{color:white}"; }
std::string_view default_page() { return "<html>common shell</html>"; }
}

namespace r558s { Driver::Driver(uart_port_t port, int tx, int rx, int baud) : port_(port), tx_gpio_(tx), rx_gpio_(rx), baud_rate_(baud) {} }
namespace device_network {
bool NetworkOwner::open_ap(const std::string&) { return true; }
bool NetworkOwner::close_ap() { return true; }
bool NetworkOwner::connect(const WifiCredentials&, uint32_t) { return true; }
bool NetworkOwner::disconnect() { return true; }
bool NetworkOwner::enter_ap_only() { return true; }
bool NetworkOwner::leave_ap_only() { return true; }
NetworkSnapshot NetworkOwner::snapshot() { return {}; }
uint32_t NetworkOwner::reserve(NetworkOperation, const WifiCredentials&, const std::string&) { return 0; }
void NetworkOwner::finish_response(uint32_t, bool) {}
}
namespace fg {
bool TlsIdentity::initialize(KeyValueStore&, const std::string&) { return true; }
std::string TimeService::status_json() const { return "{}"; }
TimeSnapshot TimeService::snapshot() const { return {}; }
bool TimeService::available() const { return false; }
bool Provisioning::begin_ota() { if (hold) return false; hold = true; return true; }
void Provisioning::end_ota() { trace.emplace_back("release"); hold = false; }
std::string Provisioning::status_json() { return "{}"; }
std::string Provisioning::maintenance_json() { return "{}"; }
void GateActuator::inhibit(bool value) { trace.emplace_back(value ? "inhibit" : "enable"); inhibited = value; }
PulseResult GateActuator::pulse() { return {}; }
esp_err_t GateActuator::establish_safe_outputs() { return ESP_OK; }
bool GateActuator::active() { return false; }
bool GateActuator::force_inactive() { ++shutdown_attempts; return shutdown_attempts >= 3; }
std::string FingerprintTask::snapshot_json() { return "{}"; }
std::string FingerprintTask::gate_pulse_json() { return "{}"; }
CommandReceipt FingerprintTask::set_gate_pulse(uint32_t) { return {}; }
CommandReceipt FingerprintTask::submit(const FingerprintCommand&) { return {1, {}}; }
DoorSensor::DoorSensor(AuditPublisher& audit, ConfigStore& settings) : owner_(settings, audit) {}
uint64_t DoorSensor::configure(DoorSensorConfig) { return 0; }
uint64_t DoorSensor::command_boot_id() const { return 0; }
std::string DoorSensor::status_json() const { return "{}"; }
bool ota_boot_guard_pending() { return false; }
void ota_boot_guard_ready(uint32_t) {}
void ota_boot_guard_fail() {}
bool ota_boot_guard_baseline_ready() { return true; }
void ota_boot_guard_baseline_confirmed() {}
}

namespace {
class TestStorage final : public fg::KeyValueStore {
public:
    fg::StoreResult get(const std::string& key, std::vector<uint8_t>* value) const override { return backing.get(key, value); }
    fg::StoreResult put(const std::string& key, const std::vector<uint8_t>& value) override {
        if (key == failed_put) {
            if (persist_failure) backing.put(key, value);
            return fg::StoreResult::Failed;
        }
        const auto result = backing.put(key, value);
        if (key == "ota_attempt" && ++ota_writes == fail_ota_write) return fg::StoreResult::Failed;
        return result;
    }
    fg::StoreResult erase(const std::string& key) override { return backing.erase(key); }
    fg::MemoryKeyValueStore backing;
    unsigned ota_writes = 0, fail_ota_write = 0;
    std::string failed_put;
    bool persist_failure = false;
};

httpd_req_t request(httpd_method_t method, const char* uri, const std::string& body = {},
                    const std::string& cookie = {}, const std::string& csrf = {})
{
    httpd_req_t req;
    req.method = method; req.uri = uri; req.body = body; req.content_len = static_cast<int>(body.size());
    req.headers["Host"] = "device.local";
    req.headers["Origin"] = "https://device.local";
    req.headers["Content-Type"] = "application/json";
    req.headers["Cookie"] = cookie;
    req.headers["X-CSRF-Token"] = csrf;
    return req;
}

std::string json_string(const std::string& body, const std::string& key)
{
    const auto start = body.find("\"" + key + "\":\"");
    require(start != std::string::npos, "expected JSON string");
    const auto value = start + key.size() + 4;
    const auto end = body.find('"', value);
    require(end != std::string::npos, "terminated JSON string");
    return body.substr(value, end - value);
}

esp_err_t send(fg::AdminServer& server, httpd_req_t& req)
{
    const std::string uri = req.uri;
    const auto handler = registered_handlers.find({uri.substr(0, uri.find('?')), req.method});
    require(handler != registered_handlers.end(), "HTTP route registered");
    req.user_ctx = registered_contexts.at({uri.substr(0, uri.find('?')), req.method});
    return handler->second(&req);
}

void reset_stream_response()
{
    stream_chunks.clear();
    terminal_chunks = 0;
    std::lock_guard<std::mutex> lock(stream_wait_mutex);
    stream_wait_action = {};
    stream_wait_blocked = false;
    stream_wait_entered_flag = false;
    stream_wait_can_return = false;
}

httpd_req_t stream_request(const std::string& token, const std::string& cursor = {})
{
    auto request = ::request(HTTP_GET, "/api/v1/events/stream");
    request.headers["Authorization"] = "Bearer " + token;
    request.headers["Last-Event-ID"] = cursor;
    return request;
}
}

int main() {
    TestStorage storage;
    fg::MemoryAuditStorage flash;
    fg::AuditStore store(flash);
    require(store.initialize() == fg::AuditResult::Ok, "audit init");
    fg::AuditPublisher audit(store);
    fg::ConfigStore config(storage);
    fg::HubAuth hub(storage); fg::HubCommandLedger ledger(storage);
    fg::Provisioning provisioning(storage);
    fg::FingerprintTask fingerprint(storage, audit, hub, ledger);
    fg::DoorSensor door(audit, config);
    fg::TimeService time;
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
    const fg::MqttRuntimeStatus mqtt_status{true, true, "connection_lost", 7, 11, 13};
    fg::AdminServer server(storage, config, {true, "broker", 1883, "gate", "mqtt-secret", "site/gate"}, provisioning, fingerprint, door, audit, hub, ledger, time,
                           [mqtt_status] { return mqtt_status; });
#else
    fg::AdminServer server(storage, config, provisioning, fingerprint, door, audit, hub, ledger, time);
#endif
    fg::ota_restart_bind_gate(&fingerprint);
    server.start();
    require(task_entry != nullptr, "HTTP startup task created");
    task_entry(task_context);
    require(!registered_handlers.empty() && stopped_servers == 0, "HTTP registers every route without stopping the server");
    require(registered_handlers.count({"/api/v1/events", HTTP_GET}) == 1 &&
                registered_handlers.count({"/api/v1/gate/open", HTTP_POST}) == 1,
            "hub events and gate routes remain registered");
#if defined(CONFIG_FG_EVENT_TRANSPORT_SSE)
    require(started_servers == 2, "SSE build starts its dedicated HTTPS listener");
    require(registered_handlers.count({"/api/v1/events/stream", HTTP_GET}) == 1 &&
                registered_servers.at({"/api/v1/events/stream", HTTP_GET}) == reinterpret_cast<void*>(2),
            "SSE build registers the stream on the dedicated listener");
    require(registered_handlers.count({"/api/mqtt", HTTP_GET}) == 0 &&
                registered_handlers.count({"/api/mqtt", HTTP_POST}) == 0,
            "SSE build does not register MQTT settings routes");
#elif defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
    require(started_servers == 1, "MQTT build starts no SSE listener");
    require(registered_handlers.count({"/api/v1/events/stream", HTTP_GET}) == 0,
            "MQTT build does not register the SSE stream route");
    require(registered_handlers.count({"/api/mqtt", HTTP_GET}) == 1 &&
                registered_handlers.count({"/api/mqtt", HTTP_POST}) == 1,
            "MQTT build registers its settings routes");
#else
    require(started_servers == 1, "NONE build starts no SSE listener");
    require(registered_handlers.count({"/api/v1/events/stream", HTTP_GET}) == 0,
            "NONE build does not register the SSE stream route");
    require(registered_handlers.count({"/api/mqtt", HTTP_GET}) == 0 &&
                registered_handlers.count({"/api/mqtt", HTTP_POST}) == 0,
            "NONE build does not register MQTT settings routes");
#endif
#if defined(CONFIG_FG_EVENT_TRANSPORT_SSE)
    auto unauthenticated_stream = stream_request(std::string(64, '0'));
    require(send(server, unauthenticated_stream) == ESP_OK && unauthenticated_stream.status == "401 Unauthorized",
            "SSE adapter rejects requests without a bearer token");

    std::string token;
    require(hub.create_or_rotate(&token) == fg::HubAuthResult::Ok, "create SSE bearer token");
    fg::AuditRecord replay_first;
    replay_first.type = fg::AuditType::Access;
    replay_first.result = fg::AuditResultCode::Granted;
    replay_first.source = fg::AuditSource::Fingerprint;
    replay_first.slot = 41;
    fg::AuditRecord replay_second = replay_first;
    replay_second.slot = 42;
    require(audit.append(replay_first) && audit.append(replay_second), "persist SSE replay records");
    reset_stream_response();
    {
        std::lock_guard<std::mutex> lock(stream_wait_mutex);
        stream_wait_action = [&] { require(hub.create_or_rotate(&token) == fg::HubAuthResult::Ok, "rotate SSE token"); };
    }
    auto replay = stream_request(token, "1:1");
    require(send(server, replay) == ESP_OK && replay.response_type == "text/event-stream" && terminal_chunks == 1 &&
                stream_chunks.size() == 1 && stream_chunks.front().find("\"slot\":42") != std::string::npos,
            "SSE adapter replays after Last-Event-ID then terminates on token rotation");

    auto stale_cursor = stream_request(token, "1:1");
    require(audit.clear(), "clear audit before stale SSE cursor");
    require(send(server, stale_cursor) == ESP_OK && stale_cursor.status == "409 Conflict",
            "SSE adapter rejects a reset-required Last-Event-ID");

    reset_stream_response();
    auto active = stream_request(token);
    {
        std::lock_guard<std::mutex> lock(stream_wait_mutex);
        stream_wait_blocked = true;
    }
    std::thread active_handler([&] { require(send(server, active) == ESP_OK, "active SSE handler completes"); });
    {
        std::unique_lock<std::mutex> lock(stream_wait_mutex);
        require(stream_wait_entered.wait_for(lock, std::chrono::seconds(5), [] { return stream_wait_entered_flag; }),
                "active SSE handler reaches its blocked wait");
    }
    auto overlap = stream_request(token);
    require(send(server, overlap) == ESP_OK && overlap.status == "409 Conflict", "SSE adapter rejects a second active client");
    {
        std::lock_guard<std::mutex> lock(stream_wait_mutex);
        stream_wait_action = [&] { require(hub.revoke() == fg::HubAuthResult::Ok, "revoke SSE token"); };
        stream_wait_can_return = true;
    }
    stream_wait_release.notify_all();
    active_handler.join();
    require(terminal_chunks == 1, "SSE adapter sends a terminal chunk after token revocation");
#endif
    auto shell = request(HTTP_GET, "/");
    require(send(server, shell) == ESP_OK && shell.response == "<html>common shell</html>", "shared shell is served");
    cancelled_tasks = 0;
    auto css = request(HTTP_GET, "/device/style.css");
    require(send(server, css) == ESP_OK && css.response_type == "text/css; charset=utf-8" && !css.response.empty(),
            "shared stylesheet is accessible before login");
    auto missing = request(HTTP_GET, "/api/session");
    require(send(server, missing) == ESP_OK && missing.status == "401 Unauthorized", "no session rejected");
    auto unauthenticated_ntp = request(HTTP_GET, "/api/ntp");
    require(send(server, unauthenticated_ntp) == ESP_OK && unauthenticated_ntp.status == "401 Unauthorized",
            "NTP settings require a session");
    auto private_events = request(HTTP_GET, "/api/device/events");
    require(send(server, private_events) == ESP_OK && private_events.status == "401 Unauthorized", "journal requires session");

    auto login = request(HTTP_POST, "/api/login", "{\"username\":\"admin\",\"password\":\"admin\"}");
    require(send(server, login) == ESP_OK && login.status == "200 OK", "bootstrap login accepted");
    auto cookie = login.response_headers.at("Set-Cookie").substr(0, login.response_headers.at("Set-Cookie").find(';'));
    auto csrf = json_string(login.response, "csrf");
    auto required_journal = request(HTTP_GET, "/api/device/events", {}, cookie);
    require(send(server, required_journal) == ESP_OK && required_journal.status == "403 Forbidden",
            "bootstrap credentials require password change before journal access");
    auto required_change = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    required_change.headers["Content-Type"] = "application/octet-stream";
    require(send(server, required_change) == ESP_OK && required_change.status == "403 Forbidden" && !hold,
            "bootstrap credentials require password change before OTA");
    auto change = request(HTTP_POST, "/api/password", "{\"new_password\":\"a-long-new-password\"}", cookie, csrf);
    change.headers["Origin"] = "https://other.example";
    require(send(server, change) == ESP_OK && change.status == "403 Forbidden", "cross origin denied");
    change = request(HTTP_POST, "/api/password", "{\"new_password\":\"a-long-new-password\"}", cookie, "bad");
    require(send(server, change) == ESP_OK && change.status == "403 Forbidden", "bad CSRF denied");
    change = request(HTTP_POST, "/api/password", "{\"new_password\":\"a-long-new-password\"}", cookie, csrf);
    require(send(server, change) == ESP_OK && change.status == "200 OK", "password change accepted");

    login = request(HTTP_POST, "/api/login", "{\"username\":\"admin\",\"password\":\"a-long-new-password\"}");
    require(send(server, login) == ESP_OK && login.status == "200 OK", "new password accepted");
    cookie = login.response_headers.at("Set-Cookie").substr(0, login.response_headers.at("Set-Cookie").find(';'));
    csrf = json_string(login.response, "csrf");

    std::string hub_token;
    require(hub.create_or_rotate(&hub_token) == fg::HubAuthResult::Ok, "create hub token for registered routes");
    auto hub_events = request(HTTP_GET, "/api/v1/events");
    hub_events.headers["Authorization"] = "Bearer " + hub_token;
    require(send(server, hub_events) == ESP_OK && hub_events.status == "200 OK", "hub events route works after registration");
    auto hub_gate = request(HTTP_POST, "/api/v1/gate/open", "{\"request_id\":\"route-capacity-test\"}");
    hub_gate.headers["Authorization"] = "Bearer " + hub_token;
    require(send(server, hub_gate) == ESP_OK && hub_gate.status == "202 Accepted", "hub gate route works after registration");
    auto cross_delete = request(HTTP_DELETE, "/api/hub/token", {}, cookie, csrf);
    cross_delete.headers["Origin"] = "https://other.example";
    require(send(server, cross_delete) == ESP_OK && cross_delete.status == "403 Forbidden", "cross-origin DELETE denied");
    fg::AuditRecord known_event;
    known_event.type = fg::AuditType::Access;
    known_event.event_code = 0x8001;
    const std::string unsafe_name = "\"<img onerror=alert(1)>";
    std::copy(unsafe_name.begin(), unsafe_name.end(), known_event.name.begin());
    require(audit.append(known_event), "append known event");
    fg::AuditRecord unknown_event = known_event;
    unknown_event.event_code = 0xeeee;
    unknown_event.name.fill(0);
    const std::string secret = "unknown-sensitive-field";
    std::copy(secret.begin(), secret.end(), unknown_event.name.begin());
    require(audit.append(unknown_event), "append unknown event");
    auto events = request(HTTP_GET, "/api/device/events", {}, cookie);
    require(send(server, events) == ESP_OK && events.status == "200 OK" &&
            events.response.find("\\\"<img") != std::string::npos && events.response.find(secret) == std::string::npos,
            "journal escapes known fields and redacts unknown fields");
    auto latest_events = request(HTTP_GET, "/api/device/events?before=0:0", {}, cookie);
    require(send(server, latest_events) == ESP_OK && latest_events.status == "200 OK" &&
            latest_events.response.find("\"event_code\":61166") < latest_events.response.find("\"event_code\":32769") &&
            latest_events.response.find("\\\"<img") != std::string::npos && latest_events.response.find(secret) == std::string::npos,
            "newest journal page preserves order and redaction");
    auto bad_cursor = request(HTTP_GET, "/api/device/events?after=1:1&secret=value", {}, cookie);
    require(send(server, bad_cursor) == ESP_OK && bad_cursor.status == "400 Bad Request", "journal rejects malformed cursor");
    for (unsigned index = 0; index < 40; ++index) require(audit.append(known_event), "append recovery fixture");
    stream_chunks.clear();
    chunk_action = [&] {
        fg::AuditRecord later = known_event;
        later.name.fill(0);
        const std::string marker = "after-snapshot";
        std::copy(marker.begin(), marker.end(), later.name.begin());
        require(audit.append(later), "append concurrently with streamed recovery");
    };
    auto recovery = request(HTTP_GET, "/api/v1/events?limit=64");
    recovery.headers["Authorization"] = "Bearer " + hub_token;
    require(send(server, recovery) == ESP_OK && recovery.status == "200 OK" &&
            recovery.response.find("\"retained_from\":") != std::string::npos &&
            recovery.response.find("\"retained_to\":") != std::string::npos && stream_chunks.size() > 1 &&
            recovery.response.find("after-snapshot") == std::string::npos,
            "hub history sends bounded chunks and preserves retained bounds");
    clock_ms += 15 * 60 * 1000;
    auto expired = request(HTTP_GET, "/api/session", {}, cookie);
    require(send(server, expired) == ESP_OK && expired.status == "401 Unauthorized", "idle session expires");
    login = request(HTTP_POST, "/api/login", "{\"username\":\"admin\",\"password\":\"a-long-new-password\"}");
    require(send(server, login) == ESP_OK && login.status == "200 OK", "login after expiry");
    cookie = login.response_headers.at("Set-Cookie").substr(0, login.response_headers.at("Set-Cookie").find(';'));
    csrf = json_string(login.response, "csrf");

    auto ntp = request(HTTP_GET, "/api/ntp", {}, cookie);
    require(send(server, ntp) == ESP_OK && ntp.status == "200 OK" && ntp.response == "{\"server\":\"pool.ntp.org\"}",
            "NTP settings return the configured default server");
    auto bad_ntp = request(HTTP_POST, "/api/ntp", "{\"server\":\"time.example\"}", cookie, "bad");
    require(send(server, bad_ntp) == ESP_OK && bad_ntp.status == "403 Forbidden", "NTP changes require CSRF");
    bad_ntp = request(HTTP_POST, "/api/ntp", "{\"server\":\"time.example\"}", cookie, csrf);
    bad_ntp.headers["Origin"] = "https://other.example";
    require(send(server, bad_ntp) == ESP_OK && bad_ntp.status == "403 Forbidden", "NTP changes require same origin");
    bad_ntp = request(HTTP_POST, "/api/ntp", "{\"server\":\"::1:\"}", cookie, csrf);
    require(send(server, bad_ntp) == ESP_OK && bad_ntp.status == "400 Bad Request", "invalid NTP server is rejected");
    bad_ntp = request(HTTP_POST, "/api/ntp", "{\"server\":\"::ffff:192.000.2.1\"}", cookie, csrf);
    require(send(server, bad_ntp) == ESP_OK && bad_ntp.status == "400 Bad Request",
            "zero-prefixed embedded IPv4 NTP tail is rejected");
    storage.failed_put = "ntp_server";
    storage.persist_failure = true;
    notifications.clear();
    auto ntp_update = request(HTTP_POST, "/api/ntp", "{\"server\":\"time.example\"}", cookie, csrf);
    require(send(server, ntp_update) == ESP_OK && ntp_update.status == "503 Service Unavailable" &&
                notifications == std::vector<unsigned>({static_cast<unsigned>(fg::OtaRestartCommand::Cancel)}),
            "ambiguous NTP write cancels instead of finalizing a restart");
    storage.failed_put.clear();
    storage.persist_failure = false;

#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
    auto mqtt_status_response = request(HTTP_GET, "/api/mqtt", {}, cookie);
    require(send(server, mqtt_status_response) == ESP_OK && mqtt_status_response.status == "200 OK" &&
                mqtt_status_response.response.find("\"configured\":true") != std::string::npos &&
                mqtt_status_response.response.find("\"connected\":true") != std::string::npos &&
                mqtt_status_response.response.find("\"last_error\":\"connection_lost\"") != std::string::npos &&
                mqtt_status_response.response.find("\"reconnect_count\":7") != std::string::npos &&
                mqtt_status_response.response.find("\"delivery_errors\":11") != std::string::npos &&
                mqtt_status_response.response.find("\"dropped\":13") != std::string::npos &&
                mqtt_status_response.response.find("mqtt-secret") == std::string::npos,
            "MQTT status is credential-free and exposes runtime diagnostics");
    notifications.clear();
    const std::string invalid_utf8_mqtt_body = "{\"enabled\":\"true\",\"host\":\"broker.example\",\"port\":\"1883\",\"username\":\"gate\",\"password\":\"" +
                                                std::string("\xc2") + "\",\"topic_prefix\":\"home/gate/front\"}";
    auto invalid_utf8_mqtt = request(HTTP_POST, "/api/mqtt", invalid_utf8_mqtt_body, cookie, csrf);
    require(send(server, invalid_utf8_mqtt) == ESP_OK && invalid_utf8_mqtt.status == "400 Bad Request" && notifications.empty(),
            "invalid UTF-8 MQTT POST does not save settings or schedule a reboot");
    notifications.clear();
    auto mqtt_settings = request(HTTP_POST, "/api/mqtt",
                                  "{\"enabled\":\"true\",\"host\":\"broker.example\",\"port\":\"1883\",\"username\":\"gate\",\"password\":\"secret\",\"topic_prefix\":\"home/gate/front\"}",
                                  cookie, csrf);
    mqtt_settings.fail_send = true;
    require(send(server, mqtt_settings) == ESP_FAIL && mqtt_settings.status == "202 Accepted" &&
                notifications == std::vector<unsigned>({static_cast<unsigned>(fg::OtaRestartCommand::Finalized),
                                                        static_cast<unsigned>(fg::OtaRestartCommand::ResponseSent)}),
            "committed MQTT settings notify the safe restart even when response send fails");
    const unsigned restart_tasks_before_ntp = settings_restart_tasks;
    ntp_update = request(HTTP_POST, "/api/ntp", "{\"server\":\"time.example\"}", cookie, csrf);
    require(send(server, ntp_update) == ESP_OK && ntp_update.status == "409 Conflict" &&
                settings_restart_tasks == restart_tasks_before_ntp,
            "pending MQTT restart rejects NTP without allocating a second restart task");
#else
    notifications.clear();
    ntp_update = request(HTTP_POST, "/api/ntp", "{\"server\":\"time.example\"}", cookie, csrf);
    ntp_update.fail_send = true;
    require(send(server, ntp_update) == ESP_FAIL && ntp_update.status == "202 Accepted" &&
                ntp_update.response == "{\"reboot_required\":true}" &&
                notifications == std::vector<unsigned>({static_cast<unsigned>(fg::OtaRestartCommand::Finalized),
                                                        static_cast<unsigned>(fg::OtaRestartCommand::ResponseSent)}),
            "NTP retry after cancellation uses the response-aware safe restart admission");
#endif

    auto upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, "bad");
    upload.headers["Content-Type"] = "application/octet-stream";
    require(send(server, upload) == ESP_OK && upload.status == "403 Forbidden" && !hold, "OTA requires CSRF");
    upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream";
    upload.headers["Origin"] = "https://other.example";
    require(send(server, upload) == ESP_OK && upload.status == "403 Forbidden" && !hold, "OTA requires same origin");
    upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream";
    upload.headers["Sec-Fetch-Site"] = "cross-site";
    require(send(server, upload) == ESP_OK && upload.status == "403 Forbidden" && !hold, "cross-site fetch denied");

    trace.clear();
    upload = request(HTTP_POST, "/api/ota/upload", "x", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream"; upload.content_len = 2;
    require(send(server, upload) == ESP_FAIL && !hold && aborts == 1 &&
            trace == std::vector<std::string>({"abort", "release"}), "interrupted OTA aborts before lease release");

    trace.clear(); fail_flash_write = true;
    upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream";
    require(send(server, upload) == ESP_FAIL && !hold && aborts == 2 &&
            trace == std::vector<std::string>({"abort", "release"}), "flash failure aborts before lease release");
    fail_flash_write = false;

    trace.clear(); fail_task = true;
    upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream";
    require(send(server, upload) == ESP_FAIL && upload.status == "503 Service Unavailable" && !hold && !inhibited &&
            trace == std::vector<std::string>({"inhibit", "enable", "abort", "release"}), "coordinator failure cleans up");
    fail_task = false;

    trace.clear(); notifications.clear(); image_length = 4;
    upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream";
    require(send(server, upload) == ESP_FAIL && upload.status == "400 Bad Request" && !hold && !inhibited &&
            selections == 0 && notifications == std::vector<unsigned>({static_cast<unsigned>(fg::OtaRestartCommand::Cancel)}),
            "stale flash tail is rejected and coordinator cancelled");
    task_entry(task_context);
    require(cancelled_tasks == 1 && restart_count == 0, "cancelled coordinator never restarts");

    trace.clear(); notifications.clear(); image_length = 2;
    upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream"; upload.fail_send = true;
    require(send(server, upload) == ESP_FAIL && upload.status == "202 Accepted" && hold && inhibited && selections == 1 &&
            notifications == std::vector<unsigned>({static_cast<unsigned>(fg::OtaRestartCommand::Finalized),
                                                    static_cast<unsigned>(fg::OtaRestartCommand::ResponseSent)}),
            "failed response still schedules restart while retaining hold and gate inhibition");
    task_entry(task_context);
    require(shutdown_attempts == 3 && delay_count == 2 && drain_delays == 1 && restart_count == 1 && hold && inhibited,
            "coordinator retries safe shutdown and then restarts");

    storage.erase("ota_attempt");
    hold = inhibited = false; shutdown_attempts = delay_count = 0; notifications.clear();
    upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream";
    require(send(server, upload) == ESP_OK && upload.status == "202 Accepted" &&
            upload.response.find("\"selection\":\"selected\"") != std::string::npos &&
            hold && inhibited && selections == 2, "successful OTA reports selected slot");
    task_entry(task_context);
    require(restart_count == 2 && hold && inhibited, "successful response leads to safe restart");

    storage.erase("ota_attempt");
    hold = inhibited = false; shutdown_attempts = delay_count = 0; notifications.clear(); waits.clear();
    upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream"; upload.block_send = true;
    require(send(server, upload) == ESP_OK && upload.status == "202 Accepted" && restart_count == 3 &&
            hold && inhibited && selections == 3 && waits == std::vector<TickType_t>({portMAX_DELAY, pdMS_TO_TICKS(30000)}),
            "blocked response triggers timeout restart with hold retained");

    storage.erase("ota_attempt");
    hold = inhibited = false; shutdown_attempts = delay_count = 0; notifications.clear();
    storage.fail_ota_write = storage.ota_writes + 2;
    upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream";
    require(send(server, upload) == ESP_OK && upload.status == "202 Accepted" &&
            upload.response.find("\"selection\":\"unknown\"") != std::string::npos &&
            hold && inhibited && selections == 3, "ambiguous journal requires restart without slot selection");
    task_entry(task_context);
    require(restart_count == 4 && hold && inhibited, "ambiguous journal leads to safe restart");
    storage.erase("ota_attempt");
    hold = inhibited = false;
    upload = request(HTTP_POST, "/api/ota/upload", "xx", cookie, csrf);
    upload.headers["Content-Type"] = "application/octet-stream";
    require(send(server, upload) == ESP_FAIL && upload.status == "503 Service Unavailable" &&
            !hold && selections == 3, "uncertain journal blocks new attempts during the same boot");
}
