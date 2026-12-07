#include "ota_restart_coordinator.hpp"

namespace fg {
bool MqttSettingsRestartPort::reserve()
{
    return xTaskCreate(ota_restart_task, "mqtt_restart", 4096, nullptr, 4,
                       reinterpret_cast<TaskHandle_t*>(&restart_)) == pdPASS;
}

void MqttSettingsRestartPort::cancel() { notify(OtaRestartCommand::Cancel); }
void MqttSettingsRestartPort::finalize() { notify(OtaRestartCommand::Finalized); }
void MqttSettingsRestartPort::response_finished() { notify(OtaRestartCommand::ResponseSent); }
void MqttSettingsRestartPort::notify(OtaRestartCommand command)
{
    xTaskNotify(reinterpret_cast<TaskHandle_t>(restart_), static_cast<uint32_t>(command), eSetValueWithOverwrite);
}
}
