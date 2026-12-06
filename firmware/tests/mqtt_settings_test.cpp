#include <cstdlib>
#include <iostream>
#include <map>

#include "mqtt_settings.hpp"
#include "event_transport.hpp"

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

class RestartCoordinator final : public fg::MqttSettingsRestart {
public:
    bool reserve() override { ++reservations; return available; }
    void cancel() override { ++cancellations; }
    void finalize() override { ++finalizations; }
    void response_finished() override { ++responses; }

    bool available = true;
    unsigned reservations = 0;
    unsigned cancellations = 0;
    unsigned finalizations = 0;
    unsigned responses = 0;
};

class TestStore : public fg::KeyValueStore {
public:
    fg::StoreResult get(const std::string& key, std::vector<uint8_t>* value) const override
    {
        const auto found = values.find(key);
        if (found == values.end()) return fg::StoreResult::NotFound;
        *value = found->second;
        return fg::StoreResult::Ok;
    }
    fg::StoreResult put(const std::string& key, const std::vector<uint8_t>& value) override
    {
        values[key] = value;
        return fg::StoreResult::Ok;
    }
    fg::StoreResult erase(const std::string& key) override { return values.erase(key) ? fg::StoreResult::Ok : fg::StoreResult::NotFound; }

    std::map<std::string, std::vector<uint8_t>> values;
};

class FaultStore final : public TestStore {
public:
    fg::StoreResult put(const std::string& key, const std::vector<uint8_t>& value) override
    {
        if (fail_put) return fg::StoreResult::Failed;
        return TestStore::put(key, value);
    }

    bool fail_put = false;
};

fg::MqttSettingsUpdate update(const std::string& host = "broker.example", uint16_t port = 1884,
                               const std::string& prefix = "home/gate/front")
{
    fg::MqttSettingsUpdate value;
    value.enabled = true;
    value.host = host;
    value.port = port;
    value.username = "gate";
    value.password = "secret";
    value.topic_prefix = prefix;
    return value;
}

void test_defaults_are_disabled_and_redacted()
{
    TestStore storage;
    fg::ConfigStore config(storage);
    fg::MqttSettings settings;
    require(config.load_mqtt(&settings) == fg::StoreResult::NotFound, "missing MQTT settings are reported");
    require(!settings.enabled && settings.port == 1883 && settings.topic_prefix == "home/gate/fingerprint",
            "missing MQTT settings use disabled defaults");
    const auto view = fg::redact_mqtt_settings(settings);
    require(view.password.empty() && !view.password_configured, "read DTO never exposes an absent password");
}

void test_host_default_transport_is_mqtt()
{
    require(fg::selected_event_transport() == fg::EventTransportKind::Mqtt, "MQTT is the default transport");
}

void test_validated_settings_persist_for_next_boot()
{
    TestStore storage;
    fg::ConfigStore config(storage);
    RestartCoordinator restart;
    fg::MqttSettingsController controller(config, restart);

    require(controller.update(update()) == fg::MqttSettingsUpdateResult::RestartRequired, "valid update commits");
    fg::MqttSettings saved;
    require(config.load_mqtt(&saved) == fg::StoreResult::Ok && saved.enabled && saved.host == "broker.example" &&
                saved.port == 1884 && saved.username == "gate" && saved.password == "secret" &&
                saved.topic_prefix == "home/gate/front",
            "all MQTT fields survive a simulated next boot");
    require(restart.reservations == 1 && restart.finalizations == 1 && restart.cancellations == 0,
            "restart finalizes only after a durable save");
}

void test_password_omission_preserves_and_empty_clears()
{
    TestStore storage;
    fg::ConfigStore config(storage);
    RestartCoordinator restart;
    fg::MqttSettingsController controller(config, restart);
    require(controller.update(update()) == fg::MqttSettingsUpdateResult::RestartRequired, "initial update commits");

    fg::MqttSettingsUpdate without_password = update("broker.two");
    without_password.password.reset();
    require(controller.update(without_password) == fg::MqttSettingsUpdateResult::Busy,
            "a pending reboot rejects concurrent updates");
    controller.response_finished();

    RestartCoordinator after_reboot_restart;
    fg::MqttSettings boot_snapshot;
    require(config.load_mqtt(&boot_snapshot) == fg::StoreResult::Ok, "next boot loads the committed settings");
    fg::MqttSettingsController after_reboot(config, after_reboot_restart, boot_snapshot);
    require(after_reboot.update(without_password) == fg::MqttSettingsUpdateResult::RestartRequired,
            "omitted password is accepted by the next boot");
    fg::MqttSettings saved;
    require(config.load_mqtt(&saved) == fg::StoreResult::Ok && saved.password == "secret",
            "omitted password preserves the saved secret");
}

void test_invalid_broker_values_do_not_persist()
{
    TestStore storage;
    fg::ConfigStore config(storage);
    RestartCoordinator restart;
    fg::MqttSettingsController controller(config, restart);
    const auto invalid_host = update("bad host");
    const auto invalid_prefix = update("broker.example", 1883, "home/+/gate");
    require(controller.update(invalid_host) == fg::MqttSettingsUpdateResult::Invalid, "invalid host is rejected");
    require(controller.update(invalid_prefix) == fg::MqttSettingsUpdateResult::Invalid, "wildcard prefix is rejected");
    fg::MqttSettings saved;
    require(config.load_mqtt(&saved) == fg::StoreResult::NotFound, "invalid values leave durable settings unchanged");
    require(restart.cancellations == 2 && restart.finalizations == 0, "invalid candidate releases its reservation");
}

void test_restart_admission_and_persistence_failure_leave_active_snapshot_unchanged()
{
    FaultStore storage;
    fg::ConfigStore config(storage);
    RestartCoordinator restart;
    fg::MqttSettings active;
    active.enabled = true;
    active.host = "old-broker";
    active.password = "old-secret";
    require(config.save_mqtt(active) == fg::StoreResult::Ok, "old configuration persists");
    fg::MqttSettingsController controller(config, restart, active);

    restart.available = false;
    require(controller.update(update()) == fg::MqttSettingsUpdateResult::RestartUnavailable, "restart reservation failure rejects update");
    require(controller.active_settings().host == "old-broker", "active boot snapshot remains immutable");

    restart.available = true;
    storage.fail_put = true;
    require(controller.update(update()) == fg::MqttSettingsUpdateResult::PersistenceFailed, "save failure is reported");
    require(restart.cancellations == 1, "save failure cancels a prior restart reservation");
    storage.fail_put = false;
    require(controller.update(update()) == fg::MqttSettingsUpdateResult::RestartRequired,
            "canceled reservation releases admission for a new update");
    require(controller.active_settings().host == "old-broker", "committed settings still cannot mutate active client configuration");
}

}

int main()
{
    test_defaults_are_disabled_and_redacted();
    test_host_default_transport_is_mqtt();
    test_validated_settings_persist_for_next_boot();
    test_password_omission_preserves_and_empty_clears();
    test_invalid_broker_values_do_not_persist();
    test_restart_admission_and_persistence_failure_leave_active_snapshot_unchanged();
    return EXIT_SUCCESS;
}
