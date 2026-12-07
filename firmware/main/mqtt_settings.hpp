#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "config_store.hpp"

namespace fg {

constexpr char kDefaultMqttTopicPrefix[] = "home/gate/fingerprint";

struct MqttSettings {
    bool enabled = false;
    std::string host;
    uint16_t port = 1883;
    std::string username;
    std::string password;
    std::string topic_prefix = kDefaultMqttTopicPrefix;
};

struct MqttSettingsView {
    bool enabled = false;
    std::string host;
    uint16_t port = 1883;
    std::string username;
    std::string password;
    bool password_configured = false;
    std::string topic_prefix = kDefaultMqttTopicPrefix;
};

struct MqttRuntimeStatus {
    bool configured = false;
    bool connected = false;
    std::string last_error = "none";
    uint32_t reconnect_count = 0;
    uint32_t delivery_errors = 0;
    uint32_t dropped = 0;
};

using MqttStatusProvider = std::function<MqttRuntimeStatus()>;

struct MqttSettingsUpdate {
    bool enabled = false;
    std::string host;
    uint16_t port = 1883;
    std::string username;
    std::optional<std::string> password;
    std::string topic_prefix = kDefaultMqttTopicPrefix;
};

enum class MqttSettingsUpdateResult { RestartRequired, Invalid, RestartUnavailable, PersistenceFailed, Busy };

class MqttSettingsRestart {
public:
    virtual ~MqttSettingsRestart() = default;
    virtual bool reserve() = 0;
    virtual bool busy() const = 0;
    virtual void cancel() = 0;
    virtual void finalize() = 0;
    virtual void response_finished() = 0;
};

class SettingsRestartCoordinator final : public MqttSettingsRestart {
public:
    explicit SettingsRestartCoordinator(MqttSettingsRestart& restart) : restart_(restart) {}
    bool reserve() override;
    bool busy() const override { return reserved_; }
    void cancel() override;
    void finalize() override;
    void response_finished() override;

private:
    MqttSettingsRestart& restart_;
    bool reserved_ = false;
};

bool valid_mqtt_settings(const MqttSettings& settings);
bool valid_mqtt_utf8(const std::string& value);
MqttSettingsView redact_mqtt_settings(const MqttSettings& settings);

class MqttSettingsController {
public:
    MqttSettingsController(ConfigStore& store, MqttSettingsRestart& restart, MqttSettings active = {});

    MqttSettingsUpdateResult update(const MqttSettingsUpdate& update);
    void response_finished();
    const MqttSettings& active_settings() const { return active_; }

private:
    ConfigStore& store_;
    MqttSettingsRestart& restart_;
    MqttSettings active_;
    bool restart_pending_ = false;
};

}
