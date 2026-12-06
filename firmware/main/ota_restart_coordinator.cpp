#include "ota_restart_coordinator.hpp"
#include "ota_restart_safety.hpp"

namespace fg {
namespace {
bool prepare(void*) { return ota_prepare_safe_restart(); }
device_web::RestartPolicy policy{prepare, nullptr, 30000, 1000, 500};
}
void ota_restart_task(void*) { device_web::restart_task(&policy); }

}
