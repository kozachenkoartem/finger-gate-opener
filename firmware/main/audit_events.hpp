#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "audit_store.hpp"

namespace fg {

class TimeService;

class AuditSubscriber {
public:
    virtual ~AuditSubscriber() = default;
    virtual bool on_audit_record(const AuditRecord& record) = 0;
    virtual void on_audit_stream_retired() {}
};

enum class EventStreamResult { Ok, Busy, Reset, Unavailable };

class AuditPublisher {
public:
    explicit AuditPublisher(AuditStore& store, size_t capacity = 16, TimeService* time_service = nullptr);

    bool publish(AuditRecord record);
    bool append(AuditRecord record);
    bool append_ota_once(AuditRecord record);
    size_t drain(size_t maximum);
    bool subscribe(const std::shared_ptr<AuditSubscriber>& subscriber);
    EventStreamResult subscribe_after(const std::shared_ptr<AuditSubscriber>& subscriber, AuditCursor after, AuditPage* replay);
    void unsubscribe(const std::shared_ptr<AuditSubscriber>& subscriber);
    bool clear();
    uint32_t dropped_count() const { return dropped_count_.load(); }
    uint32_t failed_count() const { return failed_count_.load(); }
    AuditStore& store() { return store_; }

private:
    AuditStore& store_;
    std::vector<AuditRecord> queue_;
    size_t head_ = 0;
    size_t size_ = 0;
    std::mutex mutex_;
    std::mutex operation_mutex_;
    std::weak_ptr<AuditSubscriber> subscriber_;
    AuditCursor subscriber_after_{};
    uint64_t subscription_generation_ = 0;
    std::atomic<uint32_t> dropped_count_{0};
    std::atomic<uint32_t> failed_count_{0};
    TimeService* time_service_ = nullptr;
    void capture_timestamp(AuditRecord& record) const;
    void deliver(const AuditRecord& record);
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
