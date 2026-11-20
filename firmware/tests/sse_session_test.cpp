#include "sse_session_state.hpp"

#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {
using namespace fg;

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

AuditRecord event(uint16_t slot)
{
    AuditRecord value;
    value.type = AuditType::Access;
    value.result = AuditResultCode::Granted;
    value.source = AuditSource::Fingerprint;
    value.slot = slot;
    return value;
}

class FakeTransport final : public SseTransport {
public:
    bool send(const std::string& frame) override
    {
        frames.push_back(frame);
        if (on_send) on_send(frames.size());
        return sends_before_failure-- > 0;
    }

    int sends_before_failure = 100;
    std::function<void(size_t)> on_send;
    std::vector<std::string> frames;
};

std::shared_ptr<AuditEventStream> make_stream(AuditPublisher& publisher, size_t capacity = 8)
{
    return std::make_shared<AuditEventStream>(publisher, capacity);
}

void test_start_failure_leaves_request_with_the_handler()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    auto active = make_stream(publisher);
    AuditPage replay;
    require(active->open({}, 1, &replay) == EventStreamResult::Ok, "existing stream opens");

    auto transport = std::make_shared<FakeTransport>();
    SseSession session(make_stream(publisher), 1, 0);
    require(session.start({}) == EventStreamResult::Busy, "second stream registration fails");
    require(!session.attach(transport), "failed registration cannot accept a transport");
}

void test_close_during_replay_sends_no_second_record()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    require(publisher.append(event(1)), "persist replay event");
    auto transport = std::make_shared<FakeTransport>();
    SseSession session(make_stream(publisher), 3, 0);
    AuditPage replay;
    require(session.start({}) == EventStreamResult::Ok, "stream registers");
    require(session.attach(transport), "registered stream accepts transport");
    session.process(3, 1);
    session.request_close();
    session.process(3, 2);
    session.process(3, 3);
    require(transport->frames.size() == 1, "replay is sent before closing");
}

void test_process_drains_a_replay_batch()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    for (uint16_t slot = 1; slot <= 10; ++slot) require(publisher.append(event(slot)), "persist replay event");
    auto transport = std::make_shared<FakeTransport>();
    SseSession session(make_stream(publisher), 3, 0);
    require(session.start({}) == EventStreamResult::Ok, "stream registers");
    require(session.attach(transport), "registered stream accepts transport");

    const bool more = session.process(3, 1);

    require(transport->frames.size() == 8, "sender drains a bounded replay batch without a wake-period delay");
    require(more, "sender schedules the remaining replay batch without spinning while idle");
    require(!session.process(3, 1), "sender drains the scheduled replay remainder promptly");
    require(transport->frames.size() == 10, "sender preserves all replay events across batches");
}

void test_notification_after_close_and_token_mismatch_leave_completion_to_handler()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    auto closed_transport = std::make_shared<FakeTransport>();
    SseSession closed(make_stream(publisher), 4, 0);
    require(closed.start({}) == EventStreamResult::Ok, "stream registers");
    require(closed.attach(closed_transport), "transport attaches");
    closed.request_close();
    closed.process(4, 1);
    closed.process(4, 2);
    require(closed_transport->frames.empty(), "late notification sends nothing after close");

    auto mismatch_transport = std::make_shared<FakeTransport>();
    SseSession mismatch(make_stream(publisher), 5, 0);
    require(mismatch.start({}) == EventStreamResult::Ok, "replacement stream registers");
    require(mismatch.attach(mismatch_transport), "replacement transport attaches");
    mismatch.process(6, 1);
    require(mismatch.completed(), "token generation mismatch retires the session");
}

void test_overflow_and_idle_disconnect_close_the_transport()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    auto overflow_transport = std::make_shared<FakeTransport>();
    SseSession overflow(make_stream(publisher, 1), 7, 0);
    require(overflow.start({}) == EventStreamResult::Ok, "overflow stream registers");
    require(overflow.attach(overflow_transport), "overflow transport attaches");
    require(publisher.append(event(1)) && publisher.append(event(2)), "events commit even when outbound stream overflows");
    overflow.process(7, 1);
    require(overflow.completed(), "overflow retires the session");

    auto idle_transport = std::make_shared<FakeTransport>();
    idle_transport->sends_before_failure = 0;
    SseSession idle(make_stream(publisher), 8, 10);
    require(idle.start({}) == EventStreamResult::Ok, "idle stream registers");
    require(idle.attach(idle_transport), "idle transport attaches");
    idle.process(8, 15010);
    require(idle_transport->frames.size() == 1, "idle sender emits heartbeat");
    require(idle.write_failed(), "failed heartbeat records the write failure for handler cleanup");
}

void test_rejected_overlap_does_not_evict_active_stream()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    SseSessionOwner owner;
    auto first_transport = std::make_shared<FakeTransport>();
    auto first = std::make_shared<SseSession>(make_stream(publisher), 9, 0);
    require(owner.admit(first, {}) == EventStreamResult::Ok, "first stream registers");
    require(first->attach(first_transport), "first transport attaches");
    require(owner.snapshot() == first, "admitted stream remains owned while its handler is active");
    auto replacement = std::make_shared<SseSession>(make_stream(publisher), 9, 0);
    require(owner.admit(replacement, {}) == EventStreamResult::Busy, "rejected overlap leaves the active stream admitted");
    require(owner.snapshot() == first, "rejected overlap does not evict the active stream");
    first->request_close();
    first->process(9, 1);
    owner.release(first);
    require(owner.admit(replacement, {}) == EventStreamResult::Ok, "replacement registers after handler-owned retirement");
}

void test_close_during_batch_stops_subsequent_frames()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    for (uint16_t slot = 1; slot <= 3; ++slot) require(publisher.append(event(slot)), "persist replay event");
    auto stream = make_stream(publisher);
    auto transport = std::make_shared<FakeTransport>();
    SseSession session(stream, 3, 0);
    require(session.start({}) == EventStreamResult::Ok, "stream registers");
    require(session.attach(transport), "transport attaches");
    transport->on_send = [&session](size_t sent) { if (sent == 1) session.request_close(); };

    session.process(3, 1);

    require(transport->frames.size() == 1, "close during a batch prevents subsequent frames");
}

void test_token_revocation_during_batch_stops_subsequent_frames()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    for (uint16_t slot = 1; slot <= 3; ++slot) require(publisher.append(event(slot)), "persist replay event");
    auto transport = std::make_shared<FakeTransport>();
    SseSession session(make_stream(publisher), 3, 0);
    require(session.start({}) == EventStreamResult::Ok, "stream registers");
    require(session.attach(transport), "transport attaches");
    uint32_t generation = 3;
    transport->on_send = [&generation](size_t sent) { if (sent == 1) generation = 4; };

    session.process([&generation] { return generation; }, 1);

    require(transport->frames.size() == 1, "token revocation during a batch prevents subsequent frames");
}

void test_stream_retirement_during_batch_stops_subsequent_frames()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    for (uint16_t slot = 1; slot <= 3; ++slot) require(publisher.append(event(slot)), "persist replay event");
    auto stream = make_stream(publisher);
    auto transport = std::make_shared<FakeTransport>();
    SseSession session(stream, 3, 0);
    require(session.start({}) == EventStreamResult::Ok, "stream registers");
    require(session.attach(transport), "transport attaches");
    transport->on_send = [&stream](size_t sent) { if (sent == 1) stream->close(); };

    session.process(3, 1);

    require(transport->frames.size() == 1, "stream retirement during a batch prevents subsequent frames");
}

void test_embedded_handler_avoids_async_request_lifecycle()
{
    std::ifstream file(FG_HTTP_SERVER_SOURCE);
    require(file.good(), "read embedded HTTP server source");
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    require(source.find("httpd_req_async_handler_begin") == std::string::npos,
            "SSE handler must not detach the HTTPD request asynchronously");
    require(source.find("httpd_req_async_handler_complete") == std::string::npos,
            "SSE handler must not complete an HTTPD request asynchronously");
    require(source.find("httpd_sess_trigger_close") == std::string::npos,
            "SSE handler must not close a reused HTTPD socket by descriptor");
    require(source.find("constexpr uint16_t kSsePort = 8443;") != std::string::npos,
            "dedicated SSE listener remains fixed at port 8443");
    require(source.find("sse_config.port_secure = kSsePort;") != std::string::npos,
            "dedicated SSE listener uses the fixed SSE port");
    require(source.find("const httpd_uri_t route = {.uri = \"/api/v1/events/stream\", .method = HTTP_GET, .handler = stream_handler, .user_ctx = this};\n"
                        "        if (httpd_register_uri_handler(sse_server_, &route)") != std::string::npos,
            "GET SSE stream route registers on the dedicated listener");
    const size_t admin_routes = source.find("for (const Route route : {Route{\"/\", HTTP_GET}");
    const size_t sse_config = source.find("httpd_ssl_config_t sse_config");
    require(admin_routes != std::string::npos && sse_config != std::string::npos && admin_routes < sse_config,
            "locate port-443 route registration before dedicated SSE configuration");
    require(source.substr(admin_routes, sse_config - admin_routes).find("/api/v1/events/stream") == std::string::npos,
            "port-443 route registration excludes the SSE stream");
    require(source.find("confirmed_generation != generation") != std::string::npos,
            "token rotation between authorization and stream admission is rejected");
    require(source.find("[wake_target] { wake_target->wake(); }") != std::string::npos,
            "copied ready callbacks retain their heap-owned wake target");
    require(source.find("if (!session->write_failed()) terminal_result = httpd_resp_send_chunk(request, nullptr, 0);") != std::string::npos,
            "terminal chunk is skipped after an SSE write failure");
}
}

int main()
{
    test_start_failure_leaves_request_with_the_handler();
    test_close_during_replay_sends_no_second_record();
    test_process_drains_a_replay_batch();
    test_notification_after_close_and_token_mismatch_leave_completion_to_handler();
    test_overflow_and_idle_disconnect_close_the_transport();
    test_rejected_overlap_does_not_evict_active_stream();
    test_close_during_batch_stops_subsequent_frames();
    test_token_revocation_during_batch_stops_subsequent_frames();
    test_stream_retirement_during_batch_stops_subsequent_frames();
    test_embedded_handler_avoids_async_request_lifecycle();
    return EXIT_SUCCESS;
}
