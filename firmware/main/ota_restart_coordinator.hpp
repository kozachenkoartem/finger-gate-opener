#pragma once

#include "device_web/restart_esp.hpp"

namespace fg {
using OtaRestartCommand = device_web::RestartCommand;
void ota_restart_task(void*);
}
