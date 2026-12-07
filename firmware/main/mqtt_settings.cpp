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
    if (value.size() > maximum) return false;
    for (size_t index = 0; index < value.size();) {
        const auto character = static_cast<unsigned char>(value[index]);
        if (character < 0x80) {
            if (!character) return false;
            ++index;
            continue;
        }
        const size_t width = character >= 0xc2 && character <= 0xdf ? 2 :
                             character >= 0xe0 && character <= 0xef ? 3 :
                             character >= 0xf0 && character <= 0xf4 ? 4 : 0;
        if (!width || index + width > value.size()) return false;
        for (size_t continuation = 1; continuation < width; ++continuation)
            if ((static_cast<unsigned char>(value[index + continuation]) & 0xc0) != 0x80) return false;
        const auto next = static_cast<unsigned char>(value[index + 1]);
        if ((character == 0xe0 && next < 0xa0) || (character == 0xed && next >= 0xa0) ||
            (character == 0xf0 && next < 0x90) || (character == 0xf4 && next >= 0x90)) return false;
        index += width;
    }
    return true;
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

bool valid_mqtt_utf8(const std::string& value) { return valid_text(value, value.size()); }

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
