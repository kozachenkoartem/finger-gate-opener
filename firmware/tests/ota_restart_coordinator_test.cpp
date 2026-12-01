#include "ota_restart_coordinator.hpp"
#include "freertos/task.h"
#include <cstdlib>

namespace {
unsigned first_command = 0;
int waits = 0, cancelled = 0, prepared = 0, restarts = 0, drain_delays = 0;
bool first_wait_fails = false;
bool response_notified = false;
void require(bool value) { if (!value) std::abort(); }
}

int xTaskNotifyWait(unsigned, unsigned, unsigned* command, TickType_t timeout)
{
    ++waits;
    if (waits == 1 && first_wait_fails) {
        require(timeout == portMAX_DELAY);
        return 0;
    }
    if (waits == 1 || (waits == 2 && first_wait_fails)) {
        require(timeout == portMAX_DELAY);
        *command = first_command;
        return pdTRUE;
    }
    require(timeout == pdMS_TO_TICKS(30000));
    if (response_notified) {
        *command = static_cast<unsigned>(fg::OtaRestartCommand::ResponseSent);
        return pdTRUE;
    }
    return 0;
}
void vTaskDelete(void*) { ++cancelled; }
void vTaskDelay(TickType_t ticks) { require(ticks == pdMS_TO_TICKS(1000)); ++drain_delays; }
void esp_restart() { require(prepared == 1); ++restarts; }
namespace fg { bool ota_prepare_safe_restart() { ++prepared; return true; } }

int main()
{
    first_command = static_cast<unsigned>(fg::OtaRestartCommand::Cancel);
    fg::ota_restart_task(nullptr);
    require(waits == 1 && cancelled == 1 && prepared == 0 && restarts == 0);
    waits = cancelled = prepared = restarts = 0;
    first_command = static_cast<unsigned>(fg::OtaRestartCommand::Finalized);
    fg::ota_restart_task(nullptr);
    require(waits == 2 && cancelled == 0 && prepared == 1 && restarts == 1 && drain_delays == 0);
    waits = cancelled = prepared = restarts = 0;
    first_command = static_cast<unsigned>(fg::OtaRestartCommand::ResponseSent);
    fg::ota_restart_task(nullptr);
    require(waits == 1 && cancelled == 0 && prepared == 1 && restarts == 1 && drain_delays == 1);
    waits = cancelled = prepared = restarts = drain_delays = 0;
    response_notified = true;
    first_command = static_cast<unsigned>(fg::OtaRestartCommand::Finalized);
    fg::ota_restart_task(nullptr);
    require(waits == 2 && cancelled == 0 && prepared == 1 && restarts == 1 && drain_delays == 1);
    response_notified = false;
    waits = cancelled = prepared = restarts = 0;
    first_wait_fails = true;
    first_command = static_cast<unsigned>(fg::OtaRestartCommand::Cancel);
    fg::ota_restart_task(nullptr);
    require(waits == 2 && cancelled == 1 && prepared == 0 && restarts == 0);
}
