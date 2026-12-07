#pragma once

#include "audit_store.hpp"

namespace fg {

enum class EventTransportKind { Mqtt, Sse, None };

constexpr EventTransportKind selected_event_transport()
{
#if defined(CONFIG_FG_EVENT_TRANSPORT_SSE)
    return EventTransportKind::Sse;
#elif defined(CONFIG_FG_EVENT_TRANSPORT_NONE)
    return EventTransportKind::None;
#else
    return EventTransportKind::Mqtt;
#endif
}

class EventTransport {
public:
    virtual ~EventTransport() = default;
    virtual void enqueue(AuditCursor id) = 0;
};

}
