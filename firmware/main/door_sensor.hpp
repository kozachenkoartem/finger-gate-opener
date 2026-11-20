#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <deque>
#include <mutex>
#include <vector>
#include "user_store.hpp"
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#endif

namespace fg {

enum class DoorState { Unknown, Open, Closed };

struct DoorSensorConfig {
    bool enabled = false;
    bool normally_closed = true;
};

enum class DoorCommandResult { Queued, Applied, StorageFailed };

struct DoorCommandReceipt {
    uint64_t id = 0;
    DoorCommandResult result = DoorCommandResult::Queued;
};

struct DoorSensorSnapshot {
    bool ready = false;
    bool enabled = false;
    bool normally_closed = true;
    DoorState state = DoorState::Unknown;
    bool storage_failure = false;
    uint32_t event_failures = 0;
    std::optional<DoorCommandReceipt> outstanding;
    std::vector<DoorCommandReceipt> receipts;
    uint64_t oldest_retained_command_id = 0;
    uint64_t command_boot_id = 0;
};

class ConfigStore;
class AuditPublisher;

class DoorStateTracker {
public:
    explicit DoorStateTracker(DoorSensorConfig config) : config_(config) {}

    void configure(DoorSensorConfig config);
    std::optional<DoorState> sample(bool raw_high, uint64_t now_ms);
    DoorState state() const { return state_; }

private:
    static constexpr uint64_t kDebounceMs = 75;
    DoorSensorConfig config_;
    DoorState state_ = DoorState::Unknown;
    bool candidate_high_ = false;
    bool have_candidate_ = false;
    uint64_t candidate_since_ms_ = 0;
    bool baseline_pending_ = true;
    DoorState decode(bool raw_high) const;
};

class DoorSensorOwner {
public:
    DoorSensorOwner(ConfigStore& settings, AuditPublisher& audit, uint64_t next_command_id = 1, uint64_t command_boot_id = 1);

    StoreResult initialize();
    uint64_t submit(DoorSensorConfig config);
    void process(bool raw_high, uint64_t now_ms);
    DoorSensorSnapshot snapshot() const;

private:
    static constexpr size_t kReceiptCapacity = 8;
    ConfigStore& settings_;
    AuditPublisher& audit_;
    DoorStateTracker tracker_{{}};
    DoorSensorConfig active_config_{};
    uint64_t next_command_id_;
    uint64_t command_boot_id_;
    mutable std::mutex mutex_;
    bool ready_ = false;
    bool storage_failure_ = false;
    DoorState state_ = DoorState::Unknown;
    uint32_t event_failures_ = 0;
    std::optional<std::pair<uint64_t, DoorSensorConfig>> pending_;
    std::optional<DoorCommandReceipt> outstanding_;
    std::deque<DoorCommandReceipt> receipts_;
    void finish(uint64_t id, DoorCommandResult result);
};

#ifdef ESP_PLATFORM
class DoorSensor {
public:
    DoorSensor(AuditPublisher& audit, ConfigStore& settings);
    void start();
    uint64_t configure(DoorSensorConfig config);
    uint64_t command_boot_id() const;
    std::string status_json() const;

private:
    static void task_entry(void* context);
    void run();
    DoorSensorOwner owner_;
};
#endif

}
