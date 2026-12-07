#include "mqtt_transport.hpp"
#include "audit_event_format.hpp"

#include <utility>

namespace fg {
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
    publish(settings_.topic_prefix + "/availability", "online", true);
    publish_state(false);
    return subscribe();
}

void MqttTransport::enqueue(AuditCursor)
{
}

bool MqttTransport::on_audit_record(const AuditRecord& record)
{
    if (settings_.enabled)
        publish(settings_.topic_prefix + "/event", audit_event_mqtt_json(record), false);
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
    const bool connected = client_.diagnostics().connected;
    if (connected == connected_) return;
    connected_ = connected;
    if (connected) publish(settings_.topic_prefix + "/availability", "online", true);
    publish_state(connected);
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

void MqttTransport::publish_state(bool connected)
{
    publish(settings_.topic_prefix + "/state", std::string("{\"connected\":") + (connected ? "true" : "false") +
                ",\"dropped\":" + std::to_string(dropped_count_.load()) + "}", true);
}

void MqttTransport::publish(const std::string& topic, const std::string& payload, bool retain)
{
    if (client_.publish({topic, payload, retain, 1}) != device_mqtt::PublishResult::Accepted) ++dropped_count_;
}

}
