#pragma once

#include "event_transport.hpp"
#include "mqtt_settings.hpp"
#include "audit_events.hpp"

#include "device_mqtt/client.hpp"

#include <atomic>
#include <memory>

namespace fg {

class MqttTransport final : public EventTransport, public AuditSubscriber, public std::enable_shared_from_this<MqttTransport> {
public:
    MqttTransport(device_mqtt::Client& client, MqttSettings settings);

    bool start(AuditPublisher& publisher);
    void poll();
    void enqueue(AuditCursor id) override;
    bool on_audit_record(const AuditRecord& record) override;
    void on_audit_stream_retired() override;
    uint32_t dropped_count() const { return dropped_count_.load(); }
    device_mqtt::Diagnostics diagnostics() const { return client_.diagnostics(); }

private:
    bool subscribe();
    void publish_state(bool connected);
    void publish(const std::string& topic, const std::string& payload, bool retain);

    device_mqtt::Client& client_;
    const MqttSettings settings_;
    AuditPublisher* publisher_ = nullptr;
    std::atomic<bool> resubscribe_{false};
    std::atomic<uint32_t> dropped_count_{0};
    bool connected_ = false;
};

}
