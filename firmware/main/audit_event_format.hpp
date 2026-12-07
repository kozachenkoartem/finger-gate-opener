#pragma once

#include <string>

#include "audit_store.hpp"

namespace fg {

std::string audit_event_rest_json(const AuditRecord& record);
std::string audit_event_sse_frame(const AuditRecord& record);
std::string audit_event_mqtt_json(const AuditRecord& record);

}
