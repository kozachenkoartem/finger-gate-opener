#include "audit_events.hpp"
#include "audit_event_format.hpp"
#include "time_service.hpp"

namespace fg {
AuditPublisher::AuditPublisher(AuditStore& store, size_t capacity, TimeService* time_service)
    : store_(store), queue_(capacity), time_service_(time_service) {}

void AuditPublisher::capture_timestamp(AuditRecord& record) const
{
    if (time_service_ && !record.timestamp_ms) record.timestamp_ms = time_service_->snapshot().timestamp_ms;
}

bool AuditPublisher::publish(AuditRecord record)
{
    capture_timestamp(record);
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock() || queue_.empty() || size_ == queue_.size()) {
        ++dropped_count_;
        return false;
    }
    queue_[(head_ + size_) % queue_.size()] = record;
    ++size_;
    return true;
}

size_t AuditPublisher::drain(size_t maximum)
{
    size_t persisted = 0;
    size_t attempted = 0;
    while (attempted < maximum) {
        std::unique_lock<std::mutex> operation_lock(operation_mutex_);
        AuditRecord record;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!size_) break;
            record = queue_[head_];
            head_ = (head_ + 1) % queue_.size();
            --size_;
        }
        ++attempted;
        if (store_.append_with_record(&record) != AuditResult::Ok) {
            ++failed_count_;
            continue;
        }
        ++persisted;
        deliver(record);
    }
    return persisted;
}

bool AuditPublisher::append(AuditRecord record)
{
    capture_timestamp(record);
    std::unique_lock<std::mutex> operation_lock(operation_mutex_);
    if (store_.append_with_record(&record) != AuditResult::Ok) {
        ++failed_count_;
        return false;
    }
    deliver(record);
    return true;
}

bool AuditPublisher::append_ota_once(AuditRecord record)
{
    if (!record.ota || !record.ota->attempt_id) return false;
    capture_timestamp(record);
    std::unique_lock<std::mutex> operation_lock(operation_mutex_);
    bool found = false;
    if (store_.contains_ota(record, &found) != AuditResult::Ok) return false;
    if (found) return true;
    if (store_.append_with_record(&record) != AuditResult::Ok) {
        ++failed_count_;
        return false;
    }
    deliver(record);
    return true;
}

void AuditPublisher::deliver(const AuditRecord& record)
{
    std::shared_ptr<AuditSubscriber> subscriber;
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        subscriber = subscriber_.lock();
        if (!subscriber) {
            subscriber_.reset();
            return;
        }
        if (record.id.epoch == subscriber_after_.epoch && record.id.sequence <= subscriber_after_.sequence) return;
        generation = subscription_generation_;
    }
    const bool delivered = subscriber->on_audit_record(record);
    std::lock_guard<std::mutex> lock(mutex_);
    if (subscription_generation_ != generation || subscriber_.lock() != subscriber) return;
    if (delivered) subscriber_after_ = record.id;
    else subscriber_.reset();
}

bool AuditPublisher::subscribe(const std::shared_ptr<AuditSubscriber>& subscriber)
{
    if (!subscriber) return false;
    std::unique_lock<std::mutex> operation_lock(operation_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    if (subscriber_.lock()) return false;
    subscriber_ = subscriber;
    subscriber_after_ = {};
    ++subscription_generation_;
    return true;
}

EventStreamResult AuditPublisher::subscribe_after(const std::shared_ptr<AuditSubscriber>& subscriber, AuditCursor after, AuditPage* replay)
{
    if (!subscriber || !replay) return EventStreamResult::Unavailable;
    std::unique_lock<std::mutex> operation_lock(operation_mutex_);
    const AuditResult result = store_.read_after(after, AuditStore::kRecordCapacity, replay);
    if (result == AuditResult::Invalid) return EventStreamResult::Reset;
    if (result != AuditResult::Ok) return EventStreamResult::Unavailable;
    std::lock_guard<std::mutex> lock(mutex_);
    if (subscriber_.lock()) return EventStreamResult::Busy;
    subscriber_ = subscriber;
    subscriber_after_ = replay->next_after;
    ++subscription_generation_;
    return EventStreamResult::Ok;
}

void AuditPublisher::unsubscribe(const std::shared_ptr<AuditSubscriber>& subscriber)
{
    if (!subscriber) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (subscriber_.lock() == subscriber) {
        subscriber_.reset();
        ++subscription_generation_;
    }
}

bool AuditPublisher::clear()
{
    std::unique_lock<std::mutex> operation_lock(operation_mutex_);
    std::shared_ptr<AuditSubscriber> subscriber;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        subscriber = subscriber_.lock();
        subscriber_.reset();
        ++subscription_generation_;
    }
    if (subscriber) subscriber->on_audit_stream_retired();
    return store_.clear() == AuditResult::Ok;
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
