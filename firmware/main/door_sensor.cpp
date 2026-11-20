#include "door_sensor.hpp"

#include "audit_events.hpp"
#include "config_store.hpp"

#ifdef ESP_PLATFORM
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

namespace fg {

void DoorStateTracker::configure(DoorSensorConfig config)
{
    config_ = config;
    state_ = DoorState::Unknown;
    have_candidate_ = false;
    baseline_pending_ = true;
}

DoorSensorOwner::DoorSensorOwner(ConfigStore& settings, AuditPublisher& audit, uint64_t next_command_id, uint64_t command_boot_id)
    : settings_(settings), audit_(audit), next_command_id_(next_command_id), command_boot_id_(command_boot_id) {}

StoreResult DoorSensorOwner::initialize()
{
    DoorSensorConfig loaded;
    const StoreResult result = settings_.load_door_sensor(&loaded);
    const DoorSensorConfig active = result == StoreResult::Ok ? loaded : DoorSensorConfig{};
    tracker_.configure(active);
    std::lock_guard<std::mutex> lock(mutex_);
    active_config_ = active;
    ready_ = true;
    storage_failure_ = result != StoreResult::Ok;
    state_ = DoorState::Unknown;
    return result;
}

uint64_t DoorSensorOwner::submit(DoorSensorConfig config)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ready_ || pending_ || outstanding_ || !next_command_id_) return 0;
    const uint64_t id = next_command_id_;
    ++next_command_id_;
    pending_ = std::make_pair(id, config);
    outstanding_ = DoorCommandReceipt{id, DoorCommandResult::Queued};
    return id;
}

void DoorSensorOwner::finish(uint64_t id, DoorCommandResult result)
{
    std::lock_guard<std::mutex> lock(mutex_);
    outstanding_.reset();
    receipts_.push_back({id, result});
    if (receipts_.size() > kReceiptCapacity) receipts_.pop_front();
}

void DoorSensorOwner::process(bool raw_high, uint64_t now_ms)
{
    std::optional<std::pair<uint64_t, DoorSensorConfig>> command;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_) {
            command = pending_;
            pending_.reset();
        }
    }
    if (command) {
        const StoreResult result = settings_.save_door_sensor(command->second);
        if (result == StoreResult::Ok) {
            if (active_config_.enabled != command->second.enabled || active_config_.normally_closed != command->second.normally_closed) {
                tracker_.configure(command->second);
                std::lock_guard<std::mutex> lock(mutex_);
                active_config_ = command->second;
                state_ = DoorState::Unknown;
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                storage_failure_ = false;
            }
            finish(command->first, DoorCommandResult::Applied);
        } else {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                storage_failure_ = true;
            }
            finish(command->first, DoorCommandResult::StorageFailed);
        }
    }
    const std::optional<DoorState> change = tracker_.sample(raw_high, now_ms);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_ = tracker_.state();
    }
    if (!change) return;
    AuditRecord event;
    event.type = AuditType::Door;
    event.result = *change == DoorState::Open ? AuditResultCode::Opened : AuditResultCode::Closed;
    event.source = AuditSource::DoorSensor;
    event.elapsed_ms = now_ms;
    if (!audit_.append(event)) {
        std::lock_guard<std::mutex> lock(mutex_);
        ++event_failures_;
    }
}

DoorSensorSnapshot DoorSensorOwner::snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    DoorSensorSnapshot snapshot;
    snapshot.ready = ready_;
    snapshot.enabled = active_config_.enabled;
    snapshot.normally_closed = active_config_.normally_closed;
    snapshot.state = state_;
    snapshot.storage_failure = storage_failure_;
    snapshot.event_failures = event_failures_;
    snapshot.outstanding = outstanding_;
    snapshot.receipts.assign(receipts_.begin(), receipts_.end());
    snapshot.oldest_retained_command_id = receipts_.empty() ? 0 : receipts_.front().id;
    snapshot.command_boot_id = command_boot_id_;
    return snapshot;
}

#ifdef ESP_PLATFORM
namespace {
constexpr gpio_num_t kDoorSensorPin = GPIO_NUM_5;
constexpr TickType_t kPollDelay = pdMS_TO_TICKS(10);
constexpr uint32_t kTaskStackBytes = 4096;
const char* state_name(DoorState state)
{
    switch (state) {
    case DoorState::Open: return "open";
    case DoorState::Closed: return "closed";
    case DoorState::Unknown: return "unknown";
    }
    return "unknown";
}
}

DoorSensor::DoorSensor(AuditPublisher& audit, ConfigStore& settings)
    : owner_(settings, audit, 1, (static_cast<uint64_t>(esp_random()) << 32) | esp_random()) {}

void DoorSensor::start()
{
    gpio_config_t gpio = {};
    gpio.pin_bit_mask = 1ULL << kDoorSensorPin;
    gpio.mode = GPIO_MODE_INPUT;
    gpio.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio.pull_down_en = GPIO_PULLDOWN_DISABLE;
    if (gpio_config(&gpio) != ESP_OK || xTaskCreate(task_entry, "door_sensor", kTaskStackBytes, this, 1, nullptr) != pdPASS) {
        return;
    }
}

uint64_t DoorSensor::configure(DoorSensorConfig config)
{
    return owner_.submit(config);
}

uint64_t DoorSensor::command_boot_id() const
{
    return owner_.snapshot().command_boot_id;
}

std::string DoorSensor::status_json() const
{
    const DoorSensorSnapshot snapshot = owner_.snapshot();
    const auto result_name = [](DoorCommandResult result) { return result == DoorCommandResult::Applied ? "ok" : result == DoorCommandResult::StorageFailed ? "storage_failed" : "queued"; };
    std::string receipts = "[";
    for (size_t index = 0; index < snapshot.receipts.size(); ++index) {
        if (index) receipts += ',';
        receipts += "{\"id\":" + std::to_string(snapshot.receipts[index].id) + ",\"result\":\"" + result_name(snapshot.receipts[index].result) + "\"}";
    }
    receipts += ']';
    const std::string outstanding = snapshot.outstanding ?
        "{\"id\":" + std::to_string(snapshot.outstanding->id) + ",\"result\":\"queued\"}" : "null";
    return "{\"ready\":" + std::string(snapshot.ready ? "true" : "false") + ",\"enabled\":" + std::string(snapshot.enabled ? "true" : "false") +
        ",\"contact\":\"" + (snapshot.normally_closed ? std::string("nc") : std::string("no")) + "\"" +
        ",\"state\":\"" + std::string(state_name(snapshot.state)) + "\",\"storage_failure\":" +
        (snapshot.storage_failure ? "true" : "false") + ",\"event_failures\":" + std::to_string(snapshot.event_failures) +
        ",\"command\":" + outstanding + ",\"command_receipts\":" + receipts +
        ",\"oldest_retained_command_id\":" + std::to_string(snapshot.oldest_retained_command_id) +
        ",\"command_boot_id\":" + std::to_string(snapshot.command_boot_id) + "}";
}

void DoorSensor::task_entry(void* context)
{
    static_cast<DoorSensor*>(context)->run();
    vTaskDelete(nullptr);
}

void DoorSensor::run()
{
    owner_.initialize();
    while (true) {
        owner_.process(gpio_get_level(kDoorSensorPin) != 0, esp_timer_get_time() / 1000);
        vTaskDelay(kPollDelay);
    }
}
#endif

DoorState DoorStateTracker::decode(bool raw_high) const
{
    const bool closed = config_.normally_closed ? !raw_high : raw_high;
    return closed ? DoorState::Closed : DoorState::Open;
}

std::optional<DoorState> DoorStateTracker::sample(bool raw_high, uint64_t now_ms)
{
    if (!config_.enabled) {
        state_ = DoorState::Unknown;
        have_candidate_ = false;
        baseline_pending_ = true;
        return std::nullopt;
    }
    if (!have_candidate_ || candidate_high_ != raw_high) {
        candidate_high_ = raw_high;
        candidate_since_ms_ = now_ms;
        have_candidate_ = true;
        return std::nullopt;
    }
    if (now_ms - candidate_since_ms_ < kDebounceMs) return std::nullopt;
    const DoorState decoded = decode(raw_high);
    if (baseline_pending_) {
        baseline_pending_ = false;
        state_ = decoded;
        return std::nullopt;
    }
    if (decoded == state_) return std::nullopt;
    state_ = decoded;
    return state_;
}

}
