#include "event_journal/store.hpp"
#include "event_journal/publisher.hpp"
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

namespace {
using namespace event_journal;
using TestPublisher = Publisher<Record, Store, Page, Cursor, Result>;
struct Observer final : Subscriber<Record> {
    bool on_audit_record(const Record& record) override { seen.push_back(record.id.sequence); return true; }
    std::vector<uint64_t> seen;
};
bool same_key(const Record& a, const Record& b) { return a.bytes[32] == b.bytes[32]; }
void require(bool condition) { if (!condition) std::abort(); }
}

int main()
{
    using namespace event_journal;
    MemoryStorage flash;
    Store store(flash);
    require(store.initialize() == Result::Ok);
    Record event;
    event.bytes[32] = 42;
    require(store.append(&event) == Result::Ok);
    Store restarted(flash);
    require(restarted.initialize() == Result::Ok);
    Page page;
    require(restarted.read_after({}, 1, &page) == Result::Ok);
    require(page.events.size() == 1 && page.events[0].bytes[32] == 42);
    require(page.events[0].id.epoch == 1 && page.events[0].id.sequence == 1);

    auto subscriber = std::make_shared<Observer>();
    TestPublisher publisher(restarted, 2);
    require(publisher.subscribe_after(subscriber, page.next_after, &page) == StreamResult::Ok);
    require(page.events.empty());
    event.bytes[32] = 43;
    require(publisher.publish(event));
    require(publisher.drain(1) == 1);
    require(subscriber->seen.size() == 1 && subscriber->seen[0] > 1);
    publisher.unsubscribe(subscriber);

    event.bytes[32] = 44;
    std::vector<std::thread> writers;
    for (int index = 0; index < 8; ++index) writers.emplace_back([&] {
        Record candidate = event;
        bool inserted = false;
        require(restarted.append_once(&candidate, same_key, &inserted) == Result::Ok);
    });
    for (auto& writer : writers) writer.join();
    require(restarted.read_after({}, 10, &page) == Result::Ok);
    require(page.events.size() == 3);
}
