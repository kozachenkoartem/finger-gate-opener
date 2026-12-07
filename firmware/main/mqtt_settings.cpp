#include "mqtt_settings.hpp"

#include <cctype>

namespace fg {
namespace {
constexpr size_t kMaximumMqttHost = 253;
constexpr size_t kMaximumMqttUsername = 128;
constexpr size_t kMaximumMqttPassword = 128;
constexpr size_t kMaximumMqttTopicPrefix = 128;

bool valid_text(const std::string& value, size_t maximum)
{
    return value.size() <= maximum && value.find('\0') == std::string::npos;
}

bool valid_host(const std::string& value)
{
    if (value.empty() || !valid_text(value, kMaximumMqttHost)) return false;
    for (const unsigned char character : value) {
        if (!(std::isalnum(character) || character == '.' || character == '-' || character == ':')) return false;
    }
    return true;
}

bool valid_topic_prefix(const std::string& value)
{
    if (value.empty() || !valid_text(value, kMaximumMqttTopicPrefix) || value.front() == '/' || value.back() == '/') return false;
    for (const unsigned char character : value) {
        if (character < 0x20 || character == '+' || character == '#' || character == '\\') return false;
    }
    return true;
}
}

bool valid_mqtt_settings(const MqttSettings& settings)
{
    return settings.port != 0 && valid_text(settings.username, kMaximumMqttUsername) &&
           valid_text(settings.password, kMaximumMqttPassword) && valid_topic_prefix(settings.topic_prefix) &&
           (!settings.enabled || valid_host(settings.host));
}

MqttSettingsView redact_mqtt_settings(const MqttSettings& settings)
{
    return {settings.enabled, settings.host, settings.port, settings.username, {}, !settings.password.empty(), settings.topic_prefix};
}

bool SettingsRestartCoordinator::reserve()
{
    if (reserved_ || !restart_.reserve()) return false;
    reserved_ = true;
    return true;
}

void SettingsRestartCoordinator::cancel()
{
    if (!reserved_) return;
    restart_.cancel();
    reserved_ = false;
}

void SettingsRestartCoordinator::finalize()
{
    if (reserved_) restart_.finalize();
}

void SettingsRestartCoordinator::response_finished()
{
    if (reserved_) restart_.response_finished();
}

MqttSettingsController::MqttSettingsController(ConfigStore& store, MqttSettingsRestart& restart, MqttSettings active)
    : store_(store), restart_(restart), active_(std::move(active)) {}

MqttSettingsUpdateResult MqttSettingsController::update(const MqttSettingsUpdate& update)
{
    if (restart_pending_ || restart_.busy()) return MqttSettingsUpdateResult::Busy;
    if (!restart_.reserve()) return MqttSettingsUpdateResult::RestartUnavailable;

    MqttSettings candidate;
    const StoreResult load_result = store_.load_mqtt(&candidate);
    if (load_result != StoreResult::Ok && load_result != StoreResult::NotFound) {
        restart_.cancel();
        return MqttSettingsUpdateResult::PersistenceFailed;
    }
    candidate.enabled = update.enabled;
    candidate.host = update.host;
    candidate.port = update.port;
    candidate.username = update.username;
    candidate.topic_prefix = update.topic_prefix;
    if (update.password) candidate.password = *update.password;
    if (!valid_mqtt_settings(candidate)) {
        restart_.cancel();
        return MqttSettingsUpdateResult::Invalid;
    }
    if (store_.save_mqtt(candidate) != StoreResult::Ok) {
        restart_.cancel();
        return MqttSettingsUpdateResult::PersistenceFailed;
    }
    restart_pending_ = true;
    restart_.finalize();
    return MqttSettingsUpdateResult::RestartRequired;
}

void MqttSettingsController::response_finished()
{
    if (restart_pending_) restart_.response_finished();
}

}
