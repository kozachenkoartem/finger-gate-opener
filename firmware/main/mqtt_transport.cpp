#include "mqtt_transport.hpp"

#include <utility>

namespace fg {
MqttTransport::MqttTransport(device_mqtt::Client& client, MqttSettings settings)
    : client_(client), settings_(std::move(settings)) {}

bool MqttTransport::start()
{
    if (!settings_.enabled) return true;
    const device_mqtt::Config config{settings_.host, settings_.port, settings_.username, settings_.password,
                                     "finger-gate", settings_.topic_prefix + "/availability", "offline", 16, 8};
    return client_.start(config) == device_mqtt::StartResult::Accepted;
}

void MqttTransport::enqueue(AuditCursor)
{
}
}
