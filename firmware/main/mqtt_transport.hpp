#pragma once

#include "event_transport.hpp"
#include "mqtt_settings.hpp"

#include "device_mqtt/client.hpp"

namespace fg {

class MqttTransport final : public EventTransport {
public:
    MqttTransport(device_mqtt::Client& client, MqttSettings settings);

    bool start();
    void enqueue(AuditCursor id) override;

private:
    device_mqtt::Client& client_;
    MqttSettings settings_;
};

}
