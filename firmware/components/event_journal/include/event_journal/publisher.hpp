#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>
#include <utility>

namespace event_journal {
enum class StreamResult { Ok, Busy, Reset, Unavailable };

template <typename Record> class Subscriber {
public:
    virtual ~Subscriber() = default;
    virtual bool on_audit_record(const Record& record) = 0;
    virtual void on_audit_stream_retired() {}
};

// Обратные вызовы могут отписаться, но не должны повторно вызывать операции публикации.
template <typename Record, typename Store, typename Page, typename Cursor, typename Result>
class Publisher {
public:
    using Observer = Subscriber<Record>;
    using Clock = std::function<void(Record&)>;
    explicit Publisher(Store& store, size_t capacity = 16, Clock clock = {})
        : store_(store), queue_(capacity), clock_(std::move(clock)) {}

    bool publish(Record record)
    {
        capture(record);
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock() || queue_.empty() || size_ == queue_.size()) { ++dropped_count_; return false; }
        queue_[(head_ + size_) % queue_.size()] = record;
        ++size_;
        return true;
    }

    size_t drain(size_t maximum)
    {
        size_t persisted = 0;
        for (size_t attempted = 0; attempted < maximum; ++attempted) {
            std::unique_lock<std::mutex> operation(operation_mutex_);
            Record record;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!size_) break;
                record = queue_[head_];
                head_ = (head_ + 1) % queue_.size();
                --size_;
            }
            if (store_.append_with_record(&record) != Result::Ok) { ++failed_count_; continue; }
            ++persisted;
            deliver(record);
        }
        return persisted;
    }

    bool append(Record record)
    {
        capture(record);
        std::unique_lock<std::mutex> operation(operation_mutex_);
        if (store_.append_with_record(&record) != Result::Ok) { ++failed_count_; return false; }
        deliver(record);
        return true;
    }

    template <typename Insert> bool append_once(Record record, Insert insert)
    {
        capture(record);
        std::unique_lock<std::mutex> operation(operation_mutex_);
        bool inserted = false;
        if (insert(&record, &inserted) != Result::Ok) { ++failed_count_; return false; }
        if (inserted) deliver(record);
        return true;
    }

    bool subscribe(const std::shared_ptr<Observer>& subscriber)
    {
        if (!subscriber) return false;
        std::unique_lock<std::mutex> operation(operation_mutex_);
        std::lock_guard<std::mutex> lock(mutex_);
        if (subscriber_.lock()) return false;
        subscriber_ = subscriber;
        subscriber_after_ = {};
        ++subscription_generation_;
        return true;
    }

    StreamResult subscribe_after(const std::shared_ptr<Observer>& subscriber, Cursor after, Page* replay)
    {
        if (!subscriber || !replay) return StreamResult::Unavailable;
        std::unique_lock<std::mutex> operation(operation_mutex_);
        const auto result = store_.read_after(after, Store::kRecordCapacity, replay);
        if (result == Result::Invalid) return StreamResult::Reset;
        if (result != Result::Ok) return StreamResult::Unavailable;
        std::lock_guard<std::mutex> lock(mutex_);
        if (subscriber_.lock()) return StreamResult::Busy;
        subscriber_ = subscriber;
        subscriber_after_ = replay->next_after;
        ++subscription_generation_;
        return StreamResult::Ok;
    }

    void unsubscribe(const std::shared_ptr<Observer>& subscriber)
    {
        if (!subscriber) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (subscriber_.lock() == subscriber) { subscriber_.reset(); ++subscription_generation_; }
    }

    bool clear()
    {
        std::unique_lock<std::mutex> operation(operation_mutex_);
        std::shared_ptr<Observer> subscriber;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            subscriber = subscriber_.lock();
            subscriber_.reset();
            ++subscription_generation_;
        }
        if (subscriber) subscriber->on_audit_stream_retired();
        return store_.clear() == Result::Ok;
    }

    uint32_t dropped_count() const { return dropped_count_.load(); }
    uint32_t failed_count() const { return failed_count_.load(); }
    Store& store() { return store_; }

private:
    void capture(Record& record) const { if (clock_) clock_(record); }
    void deliver(const Record& record)
    {
        std::shared_ptr<Observer> subscriber;
        uint64_t generation = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            subscriber = subscriber_.lock();
            if (!subscriber) { subscriber_.reset(); return; }
            if (record.id.epoch == subscriber_after_.epoch && record.id.sequence <= subscriber_after_.sequence) return;
            generation = subscription_generation_;
        }
        const bool delivered = subscriber->on_audit_record(record);
        std::lock_guard<std::mutex> lock(mutex_);
        if (subscription_generation_ != generation || subscriber_.lock() != subscriber) return;
        if (delivered) subscriber_after_ = record.id;
        else subscriber_.reset();
    }

    Store& store_;
    std::vector<Record> queue_;
    size_t head_ = 0;
    size_t size_ = 0;
    std::mutex mutex_;
    std::mutex operation_mutex_;
    std::weak_ptr<Observer> subscriber_;
    Cursor subscriber_after_{};
    uint64_t subscription_generation_ = 0;
    std::atomic<uint32_t> dropped_count_{0};
    std::atomic<uint32_t> failed_count_{0};
    Clock clock_;
};
}
