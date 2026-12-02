#include "audit_events.hpp"

#include <cstdio>
#include <cstdlib>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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

AuditRecord event(uint16_t slot, const char* name = "")
{
    AuditRecord value;
    value.type = AuditType::Access;
    value.result = AuditResultCode::Granted;
    value.source = AuditSource::Fingerprint;
    value.slot = slot;
    std::snprintf(value.name.data(), value.name.size(), "%s", name);
    return value;
}

void append(AuditPublisher& publisher, AuditRecord value)
{
    require(publisher.publish(value), "test event enters the publisher queue");
    require(publisher.drain(1) == 1, "test event is persisted");
}

void test_single_subscriber_replays_then_delivers_live_in_order()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    append(publisher, event(1));
    append(publisher, event(2));

    auto stream = std::make_shared<AuditEventStream>(publisher, 2);
    AuditPage replay;
    require(stream->open({1, 1}, 7, &replay) == EventStreamResult::Ok, "first subscriber opens");
    require(replay.events.size() == 1 && replay.events[0].slot == 2, "retained event replays after cursor");

    auto second = std::make_shared<AuditEventStream>(publisher, 2);
    require(second->open({}, 7, &replay) == EventStreamResult::Busy, "second subscriber is rejected");

    append(publisher, event(3));
    AuditRecord live;
    require(stream->take_next(7, &live) && live.slot == 3, "live event follows replay in sequence");
}

void test_expired_cursor_resets_and_queue_overflow_closes_stream()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    for (uint16_t slot = 0; slot < 513; ++slot) append(publisher, event(slot));

    auto stream = std::make_shared<AuditEventStream>(publisher, 1);
    AuditPage replay;
    require(stream->open({1, 1}, 9, &replay) == EventStreamResult::Reset, "expired cursor requires reset");
    require(stream->open({}, 9, &replay) == EventStreamResult::Ok, "reset stream opens from retained range");

    append(publisher, event(514));
    append(publisher, event(515));
    require(stream->closed(), "full outbound queue closes the subscriber");
}

void test_generation_change_closes_and_sse_json_is_escaped()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    auto stream = std::make_shared<AuditEventStream>(publisher, 2);
    AuditPage replay;
    require(stream->open({}, 10, &replay) == EventStreamResult::Ok, "stream opens");
    append(publisher, event(4, "quoted\"\\\nname"));

    AuditRecord live;
    require(!stream->take_next(11, &live) && stream->closed(), "token generation change closes the stream");

    const AuditRecord escaped = event(5, "quoted\"\\\nname");
    const std::string frame = AuditEventStream::sse_frame(escaped);
    require(frame.find("id: 0:0\n") == 0, "frame uses opaque event ID");
    require(frame.find("event: access.granted\n") != std::string::npos, "frame names event type and result");
    require(frame.find("quoted\\\"\\\\\\u000aname") != std::string::npos, "frame escapes JSON strings");
}

class ReentrantSubscriber final : public AuditSubscriber, public std::enable_shared_from_this<ReentrantSubscriber> {
public:
    explicit ReentrantSubscriber(AuditPublisher& publisher) : publisher_(publisher) {}

    bool on_audit_record(const AuditRecord&) override
    {
        publisher_.unsubscribe(shared_from_this());
        called = true;
        return true;
    }

    bool called = false;

private:
    AuditPublisher& publisher_;
};

void test_subscriber_can_unsubscribe_from_delivery_callback()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    auto subscriber = std::make_shared<ReentrantSubscriber>(publisher);
    require(publisher.subscribe(subscriber), "subscriber registers");
    append(publisher, event(1));
    require(subscriber->called, "subscriber can synchronously unsubscribe from callback");
}

class BlockingSubscriber final : public AuditSubscriber {
public:
    bool on_audit_record(const AuditRecord& record) override
    {
        std::unique_lock<std::mutex> lock(mutex_);
        records.push_back(record);
        entered_flag_ = true;
        entered_cv_.notify_all();
        released_.wait(lock, [this] { return released_flag_; });
        return true;
    }

    void wait_until_entered()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        entered_cv_.wait(lock, [this] { return entered_flag_; });
    }

    void release()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        released_flag_ = true;
        released_.notify_all();
    }

    std::vector<AuditRecord> records;

private:
    std::mutex mutex_;
    std::condition_variable entered_cv_;
    std::condition_variable released_;
    bool entered_flag_ = false;
    bool released_flag_ = false;
};

class RecordingSubscriber final : public AuditSubscriber {
public:
    bool on_audit_record(const AuditRecord& record) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        records.push_back(record);
        return true;
    }

    std::vector<AuditRecord> records;

private:
    std::mutex mutex_;
};

class BlockingReadStorage final : public AuditStorage {
public:
    size_t size() const override { return storage_.size(); }

    AuditResult read(size_t offset, void* data, size_t size) const override
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (pause_next_read_) {
            pause_next_read_ = false;
            paused_flag_ = true;
            paused_.notify_all();
            released_.wait(lock, [this] { return released_flag_; });
        }
        lock.unlock();
        return storage_.read(offset, data, size);
    }

    AuditResult write(size_t offset, const void* data, size_t size) override { return storage_.write(offset, data, size); }
    AuditResult erase(size_t offset, size_t size) override { return storage_.erase(offset, size); }

    void pause_next_read()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pause_next_read_ = true;
        paused_flag_ = false;
        released_flag_ = false;
    }

    void wait_until_paused()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        paused_.wait(lock, [this] { return paused_flag_; });
    }

    void release()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        released_flag_ = true;
        released_.notify_all();
    }

private:
    MemoryAuditStorage storage_;
    mutable std::mutex mutex_;
    mutable std::condition_variable paused_;
    mutable std::condition_variable released_;
    mutable bool pause_next_read_ = false;
    mutable bool paused_flag_ = false;
    mutable bool released_flag_ = false;
};

void test_commit_and_delivery_remain_ordered_while_a_callback_blocks()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    auto subscriber = std::make_shared<BlockingSubscriber>();
    require(publisher.subscribe(subscriber), "subscriber registers");

    std::thread first([&] { require(publisher.append(event(1)), "first append persists"); });
    subscriber->wait_until_entered();
    std::thread second([&] { require(publisher.append(event(2)), "second append persists"); });
    subscriber->release();
    first.join();
    second.join();

    require(subscriber->records.size() == 2, "both committed records are delivered");
    require(subscriber->records[0].id.sequence == 1 && subscriber->records[1].id.sequence == 2,
            "blocked delivery cannot reorder committed records");
}

void test_releasing_owner_during_delivery_keeps_callback_alive_and_clear_retires_stream()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    auto subscriber = std::make_shared<BlockingSubscriber>();
    std::weak_ptr<BlockingSubscriber> weak = subscriber;
    require(publisher.subscribe(subscriber), "subscriber registers");

    std::thread delivery([&] { require(publisher.append(event(1)), "append persists"); });
    subscriber->wait_until_entered();
    subscriber.reset();
    require(!weak.expired(), "delivery owns the callback object until it returns");
    weak.lock()->release();
    delivery.join();
    require(weak.expired(), "publisher retains no raw or strong subscriber owner");

    auto stream = std::make_shared<AuditEventStream>(publisher, 2);
    AuditPage replay;
    require(stream->open({}, 1, &replay) == EventStreamResult::Ok, "replacement stream opens");
    require(publisher.clear(), "publisher clear succeeds");
    require(stream->closed(), "clear retires the current stream before storage changes");

    auto failed_clear = std::make_shared<AuditEventStream>(publisher, 2);
    require(failed_clear->open({}, 2, &replay) == EventStreamResult::Ok, "new stream opens after clear");
    storage.fail_next_erase();
    require(!publisher.clear(), "clear reports metadata failure");
    require(failed_clear->closed(), "failed clear cannot continue an obsolete stream");
}

void test_concurrent_drainers_and_append_deliver_one_ordered_union()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store, 4);
    auto subscriber = std::make_shared<RecordingSubscriber>();
    require(publisher.subscribe(subscriber), "subscriber registers");
    require(publisher.publish(event(1)), "first queued record enters");
    require(publisher.publish(event(2)), "second queued record enters");

    std::thread first([&] { publisher.drain(2); });
    std::thread second([&] { publisher.drain(2); });
    std::thread live([&] { require(publisher.append(event(3)), "live append persists"); });
    first.join();
    second.join();
    live.join();

    require(subscriber->records.size() == 3, "drain and live append deliver a complete union");
    require(subscriber->records[0].id.sequence == 1 && subscriber->records[1].id.sequence == 2 &&
                subscriber->records[2].id.sequence == 3,
            "concurrent drainers cannot duplicate or reorder committed records");
}

void test_close_during_replay_registration_discards_stale_subscription()
{
    BlockingReadStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize audit store");
    AuditPublisher publisher(store);
    storage.pause_next_read();
    auto closing = std::make_shared<AuditEventStream>(publisher, 2);
    AuditPage replay;
    EventStreamResult result = EventStreamResult::Ok;
    std::thread registration([&] { result = closing->open({}, 1, &replay); });
    storage.wait_until_paused();
    closing->close();
    storage.release();
    registration.join();
    require(result == EventStreamResult::Unavailable, "closed stream rejects a stale successful registration");

    auto replacement = std::make_shared<AuditEventStream>(publisher, 2);
    require(replacement->open({}, 2, &replay) == EventStreamResult::Ok,
            "replacement cursor is not blocked by the closed stream");
}

void test_sse_frame_handles_a_maximum_length_request_id()
{
    AuditRecord record = event(1);
    record.type = AuditType::Gate;
    record.source = AuditSource::Hub;
    record.request_id.fill('a');
    const std::string frame = AuditEventStream::sse_frame(record);
    require(frame.find(std::string(64, 'a')) != std::string::npos, "maximum request ID is emitted without reading past its field");
}

void test_door_events_keep_the_existing_sse_contract()
{
    AuditRecord record;
    record.type = AuditType::Door;
    record.result = AuditResultCode::Opened;
    record.source = AuditSource::DoorSensor;
    const std::string frame = AuditEventStream::sse_frame(record);
    require(frame.find("event: door.opened\n") != std::string::npos, "door opening has named SSE event");
    require(frame.find("\"type\":\"door\"") != std::string::npos, "SSE type remains string");
    require(frame.find("\"result\":\"opened\"") != std::string::npos, "SSE result remains string");
    require(frame.find("\"source_name\":\"door_sensor\"") != std::string::npos, "door source is semantic");
}
}

int main()
{
    test_single_subscriber_replays_then_delivers_live_in_order();
    test_expired_cursor_resets_and_queue_overflow_closes_stream();
    test_generation_change_closes_and_sse_json_is_escaped();
    test_subscriber_can_unsubscribe_from_delivery_callback();
    test_commit_and_delivery_remain_ordered_while_a_callback_blocks();
    test_releasing_owner_during_delivery_keeps_callback_alive_and_clear_retires_stream();
    test_concurrent_drainers_and_append_deliver_one_ordered_union();
    test_close_during_replay_registration_discards_stale_subscription();
    test_sse_frame_handles_a_maximum_length_request_id();
    test_door_events_keep_the_existing_sse_contract();
    return EXIT_SUCCESS;
}
