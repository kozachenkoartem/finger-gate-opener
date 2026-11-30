#include "audit_events.hpp"
#include "audit_event_format.hpp"
#include "time_service.hpp"
#include "audit_event_catalog.hpp"

namespace fg {
AuditPublisher::AuditPublisher(AuditStore& store, size_t capacity, TimeService* time_service)
    : JournalPublisher(store, capacity, [time_service](AuditRecord& record) {
        if (time_service && !record.timestamp_ms) record.timestamp_ms = time_service->snapshot().timestamp_ms;
        record.event_code = audit_event_code(record);
    }) {}

bool AuditPublisher::append_ota_once(AuditRecord record)
{
    if (!record.ota || !record.ota->attempt_id) return false;
    return append_once(record, [this](AuditRecord* value, bool* inserted) {
        return store().append_ota_once(value, inserted);
    });
}

AuditEventStream::AuditEventStream(AuditPublisher& publisher, size_t capacity)
    : publisher_(publisher), capacity_(capacity) {}

EventStreamResult AuditEventStream::open(AuditCursor after, uint32_t token_generation, AuditPage* replay)
{
    const std::shared_ptr<AuditEventStream> stream = weak_from_this().lock();
    if (!stream) return EventStreamResult::Unavailable;
    uint64_t registration_generation = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (active_) return EventStreamResult::Busy;
        token_generation_ = token_generation;
        head_ = 0;
        queue_.clear();
        active_ = true;
        closed_ = false;
        registration_generation = ++registration_generation_;
    }
    const EventStreamResult result = publisher_.subscribe_after(stream, after, replay);
    if (result != EventStreamResult::Ok) {
        std::lock_guard<std::mutex> lock(mutex_);
        active_ = false;
        closed_ = result != EventStreamResult::Busy;
    } else {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!active_ || registration_generation_ != registration_generation) {
            publisher_.unsubscribe(stream);
            return EventStreamResult::Unavailable;
        }
    }
    return result;
}

void AuditEventStream::close()
{
    bool unsubscribe = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        unsubscribe = active_;
        active_ = false;
        closed_ = true;
        queue_.clear();
        head_ = 0;
        ++registration_generation_;
    }
    if (unsubscribe) publisher_.unsubscribe(weak_from_this().lock());
}

bool AuditEventStream::closed() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return closed_;
}

bool AuditEventStream::pending() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return !queue_.empty();
}

bool AuditEventStream::take_next(uint32_t token_generation, AuditRecord* record)
{
    bool unsubscribe = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!active_ || token_generation != token_generation_) {
            unsubscribe = active_;
            active_ = false;
            closed_ = true;
        } else if (!queue_.empty() && record) {
            *record = queue_.front();
            queue_.erase(queue_.begin());
            return true;
        }
    }
    if (unsubscribe) publisher_.unsubscribe(weak_from_this().lock());
    return false;
}

bool AuditEventStream::on_audit_record(const AuditRecord& record)
{
    std::function<void()> ready;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!active_ || queue_.size() == capacity_) {
            active_ = false;
            closed_ = true;
            return false;
        }
        queue_.push_back(record);
        ready = ready_callback_;
    }
    if (ready) ready();
    return true;
}

void AuditEventStream::on_audit_stream_retired()
{
    std::lock_guard<std::mutex> lock(mutex_);
    active_ = false;
    closed_ = true;
    queue_.clear();
    head_ = 0;
    ++registration_generation_;
}

void AuditEventStream::set_ready_callback(std::function<void()> callback)
{
    std::lock_guard<std::mutex> lock(mutex_);
    ready_callback_ = std::move(callback);
}

std::string AuditEventStream::sse_frame(const AuditRecord& record)
{
    return audit_event_sse_frame(record);
}

}
