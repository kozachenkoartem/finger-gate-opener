#include "audit_events.hpp"
#include "mqtt_transport.hpp"

#include <cstdlib>
#include <iostream>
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

class FakeMqttPort final : public device_mqtt::MqttPort {
public:
    device_mqtt::StartResult start(const device_mqtt::Config& config, Listener& listener) override
    {
        config_ = config;
        listener_ = &listener;
        return device_mqtt::StartResult::Accepted;
    }

    device_mqtt::EnqueueResult enqueue(const device_mqtt::PublishRequest& request) override
    {
        published.push_back(request);
        return {device_mqtt::PublishResult::Accepted, static_cast<int>(published.size())};
    }

    void connect() { listener_->on_connected(); }
    void disconnect() { listener_->on_disconnected(); }
    void acknowledge_all()
    {
        for (size_t index = 0; index < published.size(); ++index)
            listener_->on_published(static_cast<int>(index + 1));
    }
    void acknowledge(int message_id) { listener_->on_published(message_id); }
    void deleted(int message_id) { listener_->on_deleted(message_id); }

    device_mqtt::Config config_;
    Listener* listener_ = nullptr;
    std::vector<device_mqtt::PublishRequest> published;
};

size_t published_count(const FakeMqttPort& port, const std::string& topic)
{
    size_t count = 0;
    for (const auto& request : port.published)
        if (request.topic == topic) ++count;
    return count;
}

AuditRecord access_record()
{
    AuditRecord record;
    record.type = AuditType::Access;
    record.result = AuditResultCode::Granted;
    record.source = AuditSource::Fingerprint;
    record.elapsed_ms = 42;
    return record;
}

void test_persisted_event_is_published_as_non_retained_qos_one_envelope()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize journal");
    AuditPublisher journal(store);
    FakeMqttPort port;
    device_mqtt::Client client(port);
    auto transport = std::make_shared<MqttTransport>(client, MqttSettings{true, "broker", 1883, "user", "secret", "site/gate"});

    require(transport->start(journal), "start MQTT mapper");
    client.run(1);
    port.connect();
    client.run(2);
    require(journal.append(access_record()), "append journal record");
    client.run(3);

    bool event_seen = false;
    for (const auto& request : port.published) {
        if (request.topic != "site/gate/event") continue;
        event_seen = true;
        require(!request.retain, "events are not retained");
        require(request.qos == 1, "events use QoS 1");
        require(request.payload.find("\"id\":\"1:1\"") != std::string::npos, "event payload uses persisted ID");
        require(request.payload.find("secret") == std::string::npos, "event payload excludes broker secret");
    }
    require(event_seen, "persisted event reaches MQTT");
}

void test_boot_subscription_skips_history_and_delivers_future_records()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize journal");
    AuditPublisher journal(store);
    require(journal.append(access_record()), "persist record before MQTT starts");
    FakeMqttPort port;
    device_mqtt::Client client(port);
    auto transport = std::make_shared<MqttTransport>(client, MqttSettings{true, "broker", 1883, {}, {}, "site/gate"});

    require(transport->start(journal), "start MQTT mapper");
    client.run(1);

    bool replay_seen = false;
    for (const auto& request : port.published)
        replay_seen = replay_seen || (request.topic == "site/gate/event" && request.payload.find("\"id\":\"1:1\"") != std::string::npos);
    require(!replay_seen, "existing journal record is not replayed to MQTT");
    require(journal.append(access_record()), "append a record after MQTT boot subscription");
    client.run(2);
    bool future_seen = false;
    for (const auto& request : port.published)
        future_seen = future_seen || (request.topic == "site/gate/event" && request.payload.find("\"id\":\"1:2\"") != std::string::npos);
    require(future_seen, "future persisted journal record reaches MQTT");
}

void test_queue_full_does_not_detach_the_journal_subscriber()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize journal");
    AuditPublisher journal(store);
    FakeMqttPort port;
    device_mqtt::Client client(port);
    auto transport = std::make_shared<MqttTransport>(client, MqttSettings{true, "broker", 1883, {}, {}, "site/gate"});

    require(transport->start(journal), "start MQTT mapper");
    for (unsigned index = 0; index < 32; ++index)
        require(journal.append(access_record()), "journal append survives MQTT saturation");
    require(transport->dropped_count() > 0, "MQTT admission drops are counted");

    client.run(1);
    port.connect();
    client.run(2);
    port.acknowledge_all();
    client.run(3);
    require(journal.append(access_record()), "journal remains subscribed after MQTT drops");
    client.run(4);

    bool final_event_seen = false;
    for (const auto& request : port.published)
        final_event_seen = final_event_seen || (request.topic == "site/gate/event" && request.payload.find("\"id\":\"1:33\"") != std::string::npos);
    require(final_event_seen, "post-recovery event reaches MQTT");
}

void test_journal_clear_recovers_records_persisted_before_resubscription()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize journal");
    AuditPublisher journal(store);
    FakeMqttPort port;
    device_mqtt::Client client(port);
    auto transport = std::make_shared<MqttTransport>(client, MqttSettings{true, "broker", 1883, {}, {}, "site/gate"});

    require(transport->start(journal), "start MQTT mapper");
    client.run(1);
    port.connect();
    client.run(2);
    require(journal.clear(), "clear journal");
    require(journal.append(access_record()), "append after clear");
    AuditPage page;
    require(store.read_after({}, AuditStore::kRecordCapacity, &page) == AuditResult::Ok && !page.events.empty(),
            "read record persisted before resubscription");
    const std::string recovered_id = "\"id\":\"" + std::to_string(page.events.back().id.epoch) + ":" +
                                     std::to_string(page.events.back().id.sequence) + "\"";
    transport->poll();
    client.run(3);

    bool recovered_event_seen = false;
    for (const auto& request : port.published)
        recovered_event_seen = recovered_event_seen || (request.topic == "site/gate/event" && request.payload.find(recovered_id) != std::string::npos);
    require(recovered_event_seen, "record persisted before resubscription reaches MQTT");

    require(journal.append(access_record()), "append after resubscription");
    require(store.read_after({}, AuditStore::kRecordCapacity, &page) == AuditResult::Ok && !page.events.empty(),
            "read future record after resubscription");
    const std::string future_id = "\"id\":\"" + std::to_string(page.events.back().id.epoch) + ":" +
                                  std::to_string(page.events.back().id.sequence) + "\"";
    client.run(4);

    bool replacement_event_seen = false;
    for (const auto& request : port.published)
        replacement_event_seen = replacement_event_seen || (request.topic == "site/gate/event" && request.payload.find(future_id) != std::string::npos);
    require(replacement_event_seen, "next persisted record reaches MQTT after clear resubscription");
}

void test_reconnect_retries_coalesced_retained_state_after_delivery_pressure()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize journal");
    AuditPublisher journal(store);
    FakeMqttPort port;
    device_mqtt::Client client(port);
    auto transport = std::make_shared<MqttTransport>(client, MqttSettings{true, "broker", 1883, {}, {}, "site/gate"});

    require(transport->start(journal), "start MQTT mapper");
    client.run(1);
    port.connect();
    client.run(2);
    port.acknowledge_all();
    client.run(3);
    port.disconnect();
    client.run(4);
    for (unsigned index = 0; index < 8; ++index)
        require(journal.append(access_record()), "append event that consumes inflight capacity");
    client.run(5);
    port.connect();
    client.run(6);
    transport->poll();
    client.run(7);
    port.acknowledge_all();
    client.run(8);
    transport->poll();
    client.run(9);
    port.acknowledge_all();
    client.run(10);
    transport->poll();
    const size_t availability_after_delivery = published_count(port, "site/gate/availability");
    const size_t state_after_delivery = published_count(port, "site/gate/state");
    transport->poll();
    client.run(11);

    require(published_count(port, "site/gate/availability") >= 2, "online availability is retried after pressure");
    require(published_count(port, "site/gate/state") >= 2, "current retained state is retried after pressure");
    require(published_count(port, "site/gate/availability") == availability_after_delivery &&
                published_count(port, "site/gate/state") == state_after_delivery,
            "delivered retained snapshots are not retried indefinitely");
}

void test_transient_disconnect_still_republishes_current_retained_state()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize journal");
    AuditPublisher journal(store);
    FakeMqttPort port;
    device_mqtt::Client client(port);
    auto transport = std::make_shared<MqttTransport>(client, MqttSettings{true, "broker", 1883, {}, {}, "site/gate"});

    require(transport->start(journal), "start MQTT mapper");
    client.run(1);
    port.connect();
    client.run(2);
    transport->poll();
    const auto generation = client.diagnostics().connection_generation;
    port.disconnect();
    port.connect();
    client.run(3);
    require(client.diagnostics().connection_generation == generation + 1, "client records transient reconnect generation");
    transport->poll();
    client.run(4);

    require(published_count(port, "site/gate/availability") >= 2, "transient reconnect republishes availability");
    require(published_count(port, "site/gate/state") >= 2, "transient reconnect republishes current state");
}

void test_retained_state_retries_its_own_failed_publication_after_availability_delivers()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize journal");
    AuditPublisher journal(store);
    FakeMqttPort port;
    device_mqtt::Client client(port);
    auto transport = std::make_shared<MqttTransport>(client, MqttSettings{true, "broker", 1883, {}, {}, "site/gate"});

    require(transport->start(journal), "start MQTT mapper");
    client.run(1);
    require(published_count(port, "site/gate/availability") == 1 && published_count(port, "site/gate/state") == 1,
            "initial retained snapshots are bounded to one publication each");
    port.acknowledge(1);
    client.run(2);
    transport->poll();
    require(published_count(port, "site/gate/availability") == 1 && published_count(port, "site/gate/state") == 1,
            "availability completion does not clear or requeue state");
    port.deleted(2);
    client.run(3);
    transport->poll();
    client.run(4);

    require(published_count(port, "site/gate/availability") == 1, "delivered availability is not retried");
    require(published_count(port, "site/gate/state") == 2, "deleted state is retried with a bounded snapshot");
}

void test_saturated_completion_tracking_preserves_both_retained_terminal_outcomes()
{
    MemoryAuditStorage storage;
    AuditStore store(storage);
    require(store.initialize() == AuditResult::Ok, "initialize journal");
    AuditPublisher journal(store);
    FakeMqttPort port;
    device_mqtt::Client client(port);
    auto transport = std::make_shared<MqttTransport>(client, MqttSettings{true, "broker", 1883, {}, {}, "site/gate"});

    require(transport->start(journal), "start MQTT mapper");
    client.run(1);
    for (uint32_t correlation = 17; correlation < 31; ++correlation)
        require(client.publish({"site/gate/fill", "pending", false, 1, correlation}) == device_mqtt::PublishResult::Accepted,
                "fill bounded completion tracking");
    client.publish({"site/gate/fill", "overflow", false, 1, 33});
    port.deleted(1);
    port.deleted(2);
    client.run(2);
    transport->poll();
    port.acknowledge_all();
    client.run(3);

    require(published_count(port, "site/gate/availability") == 2,
            "availability retries after its retained completion is consumed");
    require(published_count(port, "site/gate/state") == 2,
            "state retries after its retained completion is consumed");
}
}

int main()
{
    test_persisted_event_is_published_as_non_retained_qos_one_envelope();
    test_boot_subscription_skips_history_and_delivers_future_records();
    test_queue_full_does_not_detach_the_journal_subscriber();
    test_journal_clear_recovers_records_persisted_before_resubscription();
    test_reconnect_retries_coalesced_retained_state_after_delivery_pressure();
    test_transient_disconnect_still_republishes_current_retained_state();
    test_retained_state_retries_its_own_failed_publication_after_availability_delivers();
    test_saturated_completion_tracking_preserves_both_retained_terminal_outcomes();
    return EXIT_SUCCESS;
}
