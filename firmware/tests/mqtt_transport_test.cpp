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
    void acknowledge_all()
    {
        for (size_t index = 0; index < published.size(); ++index)
            listener_->on_published(static_cast<int>(index + 1));
    }

    device_mqtt::Config config_;
    Listener* listener_ = nullptr;
    std::vector<device_mqtt::PublishRequest> published;
};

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

void test_boot_replay_enqueues_events_after_mqtt_client_start()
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
    require(replay_seen, "existing journal record is replayed to MQTT");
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

void test_journal_clear_resubscribes_from_application_polling()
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
    require(store.read_after({}, 1, &page) == AuditResult::Ok && page.events.size() == 1, "read replacement record");
    const std::string replacement_id = "\"id\":\"" + std::to_string(page.events[0].id.epoch) + ":" +
                                       std::to_string(page.events[0].id.sequence) + "\"";
    transport->poll();
    client.run(3);

    bool replacement_event_seen = false;
    for (const auto& request : port.published)
        replacement_event_seen = replacement_event_seen || (request.topic == "site/gate/event" && request.payload.find(replacement_id) != std::string::npos);
    require(replacement_event_seen, "next persisted record is replayed after clear");
}
}

int main()
{
    test_persisted_event_is_published_as_non_retained_qos_one_envelope();
    test_boot_replay_enqueues_events_after_mqtt_client_start();
    test_queue_full_does_not_detach_the_journal_subscriber();
    test_journal_clear_resubscribes_from_application_polling();
    return EXIT_SUCCESS;
}
