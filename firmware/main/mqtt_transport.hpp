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
    uint32_t dropped_count() const { return client_.diagnostics().dropped; }
    device_mqtt::Diagnostics diagnostics() const { return client_.diagnostics(); }
    MqttRuntimeStatus status() const;

private:
    bool subscribe_at_tail();
    bool subscribe_from_start();
    void update_retained_state(bool connected);
    void flush_retained();
    void publish_event(const AuditRecord& record);
    struct RetainedSnapshot {
        std::string topic;
        std::string payload;
        bool pending = false;
        bool inflight = false;
        uint32_t correlation = 0;
    };

    device_mqtt::Client& client_;
    const MqttSettings settings_;
    AuditPublisher* publisher_ = nullptr;
    std::atomic<bool> resubscribe_{false};
    bool connected_ = false;
    uint64_t connection_generation_ = 0;
    uint32_t next_correlation_ = 1;
    RetainedSnapshot availability_;
    RetainedSnapshot state_;
};

}
