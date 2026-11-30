#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "audit_store.hpp"
#include "event_journal/publisher.hpp"

namespace fg {

class TimeService;

using AuditSubscriber = event_journal::Subscriber<AuditRecord>;
using EventStreamResult = event_journal::StreamResult;
using JournalPublisher = event_journal::Publisher<AuditRecord, AuditStore, AuditPage, AuditCursor, AuditResult>;

class AuditPublisher final : public JournalPublisher {
public:
    explicit AuditPublisher(AuditStore& store, size_t capacity = 16, TimeService* time_service = nullptr);
    bool append_ota_once(AuditRecord record);
};

class AuditEventStream final : public AuditSubscriber, public std::enable_shared_from_this<AuditEventStream> {
public:
    explicit AuditEventStream(AuditPublisher& publisher, size_t capacity = 8);
    ~AuditEventStream() override { close(); }

    EventStreamResult open(AuditCursor after, uint32_t token_generation, AuditPage* replay);
    void close();
    bool closed() const;
    bool pending() const;
    bool take_next(uint32_t token_generation, AuditRecord* record);
    bool on_audit_record(const AuditRecord& record) override;
    void on_audit_stream_retired() override;
    void set_ready_callback(std::function<void()> callback);
    static std::string sse_frame(const AuditRecord& record);

private:
    AuditPublisher& publisher_;
    const size_t capacity_;
    mutable std::mutex mutex_;
    std::vector<AuditRecord> queue_;
    size_t head_ = 0;
    uint32_t token_generation_ = 0;
    bool active_ = false;
    bool closed_ = false;
    uint64_t registration_generation_ = 0;
    std::function<void()> ready_callback_;
};

}
