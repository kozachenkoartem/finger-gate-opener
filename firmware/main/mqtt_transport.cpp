#include "mqtt_transport.hpp"
#include "audit_event_format.hpp"

#include <utility>

namespace fg {
namespace {
const char* error_name(device_mqtt::Error error)
{
    switch (error) {
    case device_mqtt::Error::None: return "none";
    case device_mqtt::Error::InvalidConfiguration: return "invalid_configuration";
    case device_mqtt::Error::ClientRejected: return "client_rejected";
    case device_mqtt::Error::BrokerRejected: return "broker_rejected";
    case device_mqtt::Error::ConnectionLost: return "connection_lost";
    case device_mqtt::Error::NoticeOverflow: return "notice_overflow";
    case device_mqtt::Error::OutboxDeleted: return "outbox_deleted";
    case device_mqtt::Error::InflightTimeout: return "inflight_timeout";
    }
    return "unknown";
}
}

MqttTransport::MqttTransport(device_mqtt::Client& client, MqttSettings settings)
    : client_(client), settings_(std::move(settings)) {}

bool MqttTransport::start(AuditPublisher& publisher)
{
    publisher_ = &publisher;
    if (!settings_.enabled) return subscribe();
    const device_mqtt::Config config{settings_.host, settings_.port, settings_.username, settings_.password,
                                     "finger-gate", settings_.topic_prefix + "/availability", "offline", 16, 8, 30, 4096,
                                     device_mqtt::Transport::Tcp};
    if (client_.start(config) != device_mqtt::StartResult::Accepted) return false;
    availability_.topic = settings_.topic_prefix + "/availability";
    state_.topic = settings_.topic_prefix + "/state";
    availability_.payload = "online";
    availability_.pending = true;
    update_retained_state(false);
    flush_retained();
    return subscribe();
}

void MqttTransport::enqueue(AuditCursor)
{
}

bool MqttTransport::on_audit_record(const AuditRecord& record)
{
    if (settings_.enabled) publish_event(record);
    return true;
}

void MqttTransport::on_audit_stream_retired()
{
    resubscribe_.store(true);
}

void MqttTransport::poll()
{
    if (resubscribe_.exchange(false) && !subscribe()) resubscribe_.store(true);
    if (!settings_.enabled) return;
    const auto diagnostics = client_.diagnostics();
    if (diagnostics.connection_generation != connection_generation_) {
        connection_generation_ = diagnostics.connection_generation;
        availability_.payload = "online";
        availability_.pending = true;
        availability_.inflight = false;
        update_retained_state(diagnostics.connected);
    } else if (diagnostics.connected != connected_) {
        update_retained_state(diagnostics.connected);
    }
    connected_ = diagnostics.connected;
    flush_retained();
}

bool MqttTransport::subscribe()
{
    if (!publisher_) return false;
    AuditPage replay;
    const auto result = publisher_->subscribe_after(shared_from_this(), {}, &replay);
    if (result != EventStreamResult::Ok) return false;
    for (const auto& record : replay.events) on_audit_record(record);
    return true;
}

void MqttTransport::update_retained_state(bool connected)
{
    state_.payload = std::string("{\"connected\":") + (connected ? "true" : "false") +
                     ",\"dropped\":" + std::to_string(dropped_count()) + "}";
    state_.pending = true;
    state_.inflight = false;
}

void MqttTransport::flush_retained()
{
    const auto diagnostics = client_.diagnostics();
    for (auto* snapshot : {&availability_, &state_}) {
        if (snapshot->inflight && diagnostics.dropped > snapshot->dropped) {
            snapshot->inflight = false;
            snapshot->pending = true;
        } else if (snapshot->inflight && diagnostics.delivered > snapshot->delivered) {
            snapshot->inflight = false;
            snapshot->pending = false;
        }
        if (!snapshot->pending || snapshot->inflight) continue;
        if (client_.publish({snapshot->topic, snapshot->payload, true, 1}) != device_mqtt::PublishResult::Accepted) continue;
        snapshot->inflight = true;
        snapshot->delivered = diagnostics.delivered;
        snapshot->dropped = diagnostics.dropped;
    }
}

void MqttTransport::publish_event(const AuditRecord& record)
{
    client_.publish({settings_.topic_prefix + "/event", audit_event_mqtt_json(record), false, 1});
}

MqttRuntimeStatus MqttTransport::status() const
{
    const auto diagnostics = client_.diagnostics();
    return {diagnostics.configured, diagnostics.connected, error_name(diagnostics.last_error), diagnostics.reconnect_count,
            diagnostics.delivery_errors, diagnostics.dropped};
}

}
