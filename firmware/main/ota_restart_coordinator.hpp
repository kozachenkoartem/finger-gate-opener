#pragma once

#include "device_web/restart_esp.hpp"
#include "mqtt_settings.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace fg {
using OtaRestartCommand = device_web::RestartCommand;
void ota_restart_task(void*);

class MqttSettingsRestartPort final : public MqttSettingsRestart {
public:
    bool reserve() override;
    bool busy() const override { return false; }
    void cancel() override;
    void finalize() override;
    void response_finished() override;

private:
    void notify(OtaRestartCommand command);
    void* restart_ = nullptr;
};
}
