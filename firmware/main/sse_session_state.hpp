#pragma once

#include "audit_events.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace fg {

class SseTransport {
public:
    virtual ~SseTransport() = default;
    virtual bool send(const std::string& frame) = 0;
};

class SseSession {
public:
    SseSession(std::shared_ptr<AuditEventStream> stream, uint32_t token_generation, uint64_t started_ms);

    EventStreamResult start(AuditCursor cursor);
    bool attach(const std::shared_ptr<SseTransport>& transport);
    void request_close();
    bool process(uint32_t current_token_generation, uint64_t now_ms);
    bool process(const std::function<uint32_t()>& current_token_generation, uint64_t now_ms);
    bool completed() const { return completed_.load(); }
    bool write_failed() const { return write_failed_.load(); }

private:
    void finish();

    std::shared_ptr<AuditEventStream> stream_;
    std::shared_ptr<SseTransport> transport_;
    const uint32_t token_generation_;
    AuditPage replay_;
    size_t replay_index_ = 0;
    uint64_t last_send_ms_;
    bool started_ = false;
    std::atomic<bool> closing_{false};
    std::atomic<bool> completed_{false};
    std::atomic<bool> write_failed_{false};
};

class SseSessionOwner {
public:
    EventStreamResult admit(const std::shared_ptr<SseSession>& session, AuditCursor cursor);
    std::shared_ptr<SseSession> snapshot() const;
    void release(const std::shared_ptr<SseSession>& session);
    void request_close();

private:
    mutable std::mutex mutex_;
    std::shared_ptr<SseSession> session_;
    bool admitting_ = false;
};

}
