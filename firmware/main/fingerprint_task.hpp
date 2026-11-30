#pragma once

#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "fingerprint_controller.hpp"
#include "gate_actuator.hpp"
#include "gate_pulse.hpp"
#include "indicator.hpp"
#include "r558s_driver.hpp"
#include "hub_auth.hpp"

namespace fg {
struct CommandReceipt { uint32_t id = 0; std::string result; };
class FingerprintTask {
public:
    FingerprintTask(KeyValueStore& storage, AuditPublisher& audit, HubAuth& hub_auth, HubCommandLedger& hub_ledger)
        : storage_(storage), audit_(audit), hub_auth_(hub_auth), hub_ledger_(hub_ledger) {}
    bool start();
    void set_provisioning(ProvisioningIndicatorState state);
    CommandReceipt submit(const FingerprintCommand& command);
    CommandReceipt set_gate_pulse(uint32_t milliseconds);
    std::string snapshot_json();
    void inhibit_gate(bool value) { gate_.inhibit(value); }
    bool gate_active() { return gate_.active(); }
    bool force_gate_inactive() { return gate_.force_inactive(); }
    std::string gate_pulse_json();

private:
    struct QueuedCommand {
        uint32_t id;
        FingerprintCommandType type;
        uint16_t slot;
        char name[65];
        Role role;
        uint32_t operation_id;
        AuditSource source;
        char request_id[65];
        uint32_t pulse_ms;
    };
    static void task_entry(void* context);
    void run();
    void publish(const FingerprintSnapshot& snapshot);

    KeyValueStore& storage_;
    AuditPublisher& audit_;
    HubAuth& hub_auth_;
    HubCommandLedger& hub_ledger_;
    QueueHandle_t indication_queue_ = nullptr;
    QueueHandle_t command_queue_ = nullptr;
    std::atomic<uint32_t> next_command_id_{1};
    std::mutex snapshot_mutex_;
    std::string snapshot_json_ = "{\"ready\":false,\"users\":[],\"commands\":[],\"quarantined\":[],\"enrollment\":{\"active\":false,\"state\":\"initializing\",\"id\":0}}";
    std::array<CommandReceipt, 8> receipts_{};
    size_t receipt_index_ = 0;
    std::atomic<uint32_t> gate_pulse_ms_{kDefaultGatePulseMs};
    GateActuator gate_;
    bool gate_ready_ = false;
    r558s::Driver driver_{UART_NUM_1, 2, 4, 57600};
};
}
