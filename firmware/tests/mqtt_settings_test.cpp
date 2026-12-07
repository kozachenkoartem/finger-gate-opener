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
    bool busy() const override { return false; }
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
        if (fail_put) {
            if (write_before_failure) TestStore::put(key, value);
            return fg::StoreResult::Failed;
        }
        return TestStore::put(key, value);
    }

    bool fail_put = false;
    bool write_before_failure = false;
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

void test_invalid_utf8_credentials_and_prefix_do_not_persist()
{
    TestStore storage;
    fg::ConfigStore config(storage);
    RestartCoordinator restart;
    fg::MqttSettingsController controller(config, restart);

    auto invalid_username = update();
    invalid_username.username = "gate\xc2";
    auto invalid_password = update();
    invalid_password.password = std::string("secret\xed\xa0\x80");
    auto invalid_prefix = update();
    invalid_prefix.topic_prefix = "site/\xf4\x90\x80\x80";
    require(controller.update(invalid_username) == fg::MqttSettingsUpdateResult::Invalid, "invalid UTF-8 username is rejected");
    require(controller.update(invalid_password) == fg::MqttSettingsUpdateResult::Invalid, "invalid UTF-8 password is rejected");
    require(controller.update(invalid_prefix) == fg::MqttSettingsUpdateResult::Invalid, "invalid UTF-8 prefix is rejected");
    fg::MqttSettings saved;
    require(config.load_mqtt(&saved) == fg::StoreResult::NotFound, "invalid UTF-8 leaves durable settings unchanged");
    require(restart.cancellations == 3 && restart.finalizations == 0, "invalid UTF-8 cancels restart admission");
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

void test_ambiguous_mqtt_write_cancels_restart_and_releases_admission()
{
    FaultStore storage;
    fg::ConfigStore config(storage);
    RestartCoordinator restart;
    fg::MqttSettingsController controller(config, restart);
    storage.fail_put = true;
    storage.write_before_failure = true;

    require(controller.update(update()) == fg::MqttSettingsUpdateResult::PersistenceFailed,
            "a failed MQTT write must not be accepted from matching readback");
    require(restart.reservations == 1 && restart.cancellations == 1 && restart.finalizations == 0,
            "ambiguous write cancels instead of scheduling a reboot");
    storage.fail_put = false;
    require(controller.update(update()) == fg::MqttSettingsUpdateResult::RestartRequired,
            "failed write releases admission for a retry");
}

void test_shared_settings_restart_rejects_cross_route_reservations()
{
    TestStore storage;
    fg::ConfigStore config(storage);
    RestartCoordinator port;
    fg::SettingsRestartCoordinator restart(port);
    fg::MqttSettingsController mqtt(config, restart);

    require(restart.reserve(), "NTP route reserves the shared restart admission");
    require(mqtt.update(update()) == fg::MqttSettingsUpdateResult::Busy,
            "MQTT route cannot allocate a second restart while NTP is reserved");
    require(port.reservations == 1, "rejected MQTT route allocates no restart task");
    restart.cancel();
    require(mqtt.update(update()) == fg::MqttSettingsUpdateResult::RestartRequired,
            "canceled NTP reservation releases admission for MQTT retry");
    mqtt.response_finished();
    require(restart.busy(), "response completion retains a committed settings reboot reservation");

    RestartCoordinator second_port;
    fg::SettingsRestartCoordinator second_restart(second_port);
    fg::MqttSettingsController second_mqtt(config, second_restart);
    require(second_mqtt.update(update("broker.two")) == fg::MqttSettingsUpdateResult::RestartRequired,
            "MQTT route reserves the shared restart admission");
    require(!second_restart.reserve(), "NTP route cannot allocate a second restart while MQTT is pending");
    require(second_port.reservations == 1, "rejected NTP route allocates no restart task");
}

void test_corrupt_mqtt_record_never_enables_boot_snapshot()
{
    TestStore valid_storage;
    fg::ConfigStore valid_config(valid_storage);
    fg::MqttSettings valid;
    valid.enabled = true;
    valid.host = "broker.example";
    valid.username = "gate";
    valid.password = "secret";
    require(valid_config.save_mqtt(valid) == fg::StoreResult::Ok, "valid fixture persists");
    const auto complete = valid_storage.values.at("mqtt_settings");

    std::vector<std::vector<uint8_t>> corrupt{complete};
    corrupt[0].pop_back();
    auto invalid_version = complete;
    invalid_version[0] = 2;
    corrupt.push_back(invalid_version);
    auto invalid_enabled = complete;
    invalid_enabled[1] = 2;
    corrupt.push_back(invalid_enabled);
    auto trailing = complete;
    trailing.push_back(0);
    corrupt.push_back(trailing);
    auto invalid_username = complete;
    invalid_username[6 + invalid_username[4]] = 0xc2;
    corrupt.push_back(invalid_username);

    for (const auto& bytes : corrupt) {
        TestStore storage;
        storage.values["mqtt_settings"] = bytes;
        fg::ConfigStore config(storage);
        fg::MqttSettings loaded;
        require(config.load_mqtt(&loaded) == fg::StoreResult::Corrupt && !loaded.enabled && loaded.host.empty(),
                "corrupt MQTT record leaves the boot snapshot disabled");
    }
}

}

int main()
{
    test_defaults_are_disabled_and_redacted();
    test_host_default_transport_is_mqtt();
    test_validated_settings_persist_for_next_boot();
    test_password_omission_preserves_and_empty_clears();
    test_invalid_broker_values_do_not_persist();
    test_invalid_utf8_credentials_and_prefix_do_not_persist();
    test_restart_admission_and_persistence_failure_leave_active_snapshot_unchanged();
    test_ambiguous_mqtt_write_cancels_restart_and_releases_admission();
    test_shared_settings_restart_rejects_cross_route_reservations();
    test_corrupt_mqtt_record_never_enables_boot_snapshot();
    return EXIT_SUCCESS;
}
