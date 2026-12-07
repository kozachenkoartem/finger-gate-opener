#include "driver/gpio.h"
#include "esp_chip_info.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "fingerprint_task.hpp"
#include "gate_actuator.hpp"
#include "door_sensor.hpp"
#include "config_store.hpp"
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
#include "mqtt_settings.hpp"
#include "mqtt_transport.hpp"
#endif
#include "audit_events.hpp"
#include "audit_store.hpp"
#include "audit_system_event.hpp"
#include "event_journal/network_transitions.hpp"
#include "provisioning.hpp"
#include "network_indicator_adapter.hpp"
#include "auth_crypto.hpp"
#include "nvs_storage.hpp"
#include "http_server.hpp"
#include "time_service.hpp"
#include "ota_boot_guard.hpp"
#include "ota_boot_health.hpp"
#include "ota_recovery.hpp"
#include "ota_restart_safety.hpp"
#include "esp_ota_ops.h"
#include "esp_timer.h"

#include <memory>

namespace {

constexpr char kLogTag[] = "board_check";
constexpr int kTouchOutGpio = 3;
constexpr uint64_t kOtaReconcileIntervalMs = 5000;
constexpr uint64_t kNetworkObservationIntervalMs = 1000;
constexpr uint64_t kNetworkSettleMs = 10000;
constexpr uint64_t kNetworkEventIntervalMs = 60000;

void network_notification(void* context, const fg::NetworkNotification& notification)
{
    static_cast<fg::FingerprintTask*>(context)->set_provisioning(fg::network_indicator(notification));
}

void reconcile_ota_startup(fg::OtaJournal& journal, fg::AuditPublisher& audit)
{
    if (fg::ota_boot_guard_pending()) return;
    fg::OtaJournalEntry entry;
    if (journal.load(&entry) != fg::StoreResult::Ok) return;
    const auto* running = esp_ota_get_running_partition();
    const auto* selected = esp_ota_get_boot_partition();
    const auto* target = esp_partition_find_first(ESP_PARTITION_TYPE_APP,
        static_cast<esp_partition_subtype_t>(entry.target_subtype), nullptr);
    if (!running || !selected || !target) return;
    if (running->subtype != entry.target_subtype && selected->subtype == running->subtype) {
        esp_ota_img_states_t running_state = ESP_OTA_IMG_UNDEFINED;
        if (esp_ota_get_state_partition(running, &running_state) != ESP_OK || running_state != ESP_OTA_IMG_VALID) return;
    }
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    auto observed = fg::OtaBootState::Unknown;
    if (esp_ota_get_state_partition(target, &state) == ESP_OK) {
        if (state == ESP_OTA_IMG_PENDING_VERIFY) observed = fg::OtaBootState::PendingVerification;
        else if (state == ESP_OTA_IMG_VALID) observed = fg::OtaBootState::Valid;
        else if (state == ESP_OTA_IMG_INVALID || state == ESP_OTA_IMG_ABORTED) observed = fg::OtaBootState::Invalid;
    }
    const auto result = fg::reconcile_ota(journal, audit, running->subtype, selected->subtype, observed,
                                           static_cast<uint64_t>(esp_timer_get_time() / 1000));
    if (result == fg::OtaRecoveryResult::RestartRequired) {
        fg::ota_prepare_safe_restart_until_ready();
        esp_restart();
    }
    if (result == fg::OtaRecoveryResult::Unavailable) ESP_LOGW(kLogTag, "OTA recovery is not yet available");
}

const char* chip_model_name(esp_chip_model_t model)
{
    switch (model) {
    case CHIP_ESP32C3:
        return "ESP32-C3";
    case CHIP_ESP32:
        return "ESP32";
    case CHIP_ESP32S2:
        return "ESP32-S2";
    case CHIP_ESP32S3:
        return "ESP32-S3";
    case CHIP_ESP32C2:
        return "ESP32-C2";
    case CHIP_ESP32C6:
        return "ESP32-C6";
    case CHIP_ESP32H2:
        return "ESP32-H2";
    case CHIP_ESP32P4:
        return "ESP32-P4";
    case CHIP_POSIX_LINUX:
        return "POSIX/Linux";
    default:
        return "unknown";
    }
}

const char* reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON:
        return "power-on";
    case ESP_RST_EXT:
        return "external pin";
    case ESP_RST_SW:
        return "software";
    case ESP_RST_PANIC:
        return "panic";
    case ESP_RST_INT_WDT:
        return "interrupt watchdog";
    case ESP_RST_TASK_WDT:
        return "task watchdog";
    case ESP_RST_WDT:
        return "watchdog";
    case ESP_RST_DEEPSLEEP:
        return "deep sleep";
    case ESP_RST_BROWNOUT:
        return "brownout";
    case ESP_RST_SDIO:
        return "SDIO";
    case ESP_RST_USB:
        return "USB";
    case ESP_RST_JTAG:
        return "JTAG";
    case ESP_RST_EFUSE:
        return "eFuse";
    case ESP_RST_PWR_GLITCH:
        return "power glitch";
    case ESP_RST_CPU_LOCKUP:
        return "CPU lockup";
    case ESP_RST_UNKNOWN:
    default:
        return "unknown";
    }
}

void configure_touch_out()
{
    gpio_config_t configuration = {};
    configuration.pin_bit_mask = 1ULL << kTouchOutGpio;
    configuration.mode = GPIO_MODE_INPUT;
    configuration.pull_down_en = GPIO_PULLDOWN_DISABLE;
    configuration.pull_up_en = GPIO_PULLUP_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&configuration));
}

}

extern "C" void app_main()
{
    fg::ota_boot_guard_start();
    esp_chip_info_t chip_info = {};
    esp_chip_info(&chip_info);
    const esp_reset_reason_t reset_reason = esp_reset_reason();

    ESP_LOGI(kLogTag, "Chip: %s (model %d, revision %u, %u core(s))",
             chip_model_name(chip_info.model), chip_info.model, chip_info.revision, chip_info.cores);
    ESP_LOGI(kLogTag, "ESP-IDF: %s", esp_get_idf_version());
    ESP_LOGI(kLogTag, "Last reset: %s (%d)", reset_reason_name(reset_reason), reset_reason);
    ESP_LOGI(kLogTag, "Free heap: %lu bytes", static_cast<unsigned long>(esp_get_free_heap_size()));

    configure_touch_out();
    const bool safe_outputs = fg::GateActuator::establish_safe_outputs() == ESP_OK;
    if (!safe_outputs)
        ESP_LOGE(kLogTag, "Cannot establish safe gate outputs before service initialization");
    if (!safe_outputs) fg::ota_boot_guard_fail();
    if (!fg::auth_crypto::initialize_entropy_before_radio()) {
        ESP_LOGE(kLogTag, "Secure random initialization failed");
        fg::ota_boot_guard_fail();
    }
    static fg::NvsKeyValueStore storage;
    if (storage.initialize() != fg::StoreResult::Ok) {
        ESP_LOGE(kLogTag, "NVS initialization failed; provisioning is disabled");
        fg::ota_boot_guard_fail();
        return;
    }
    fg::ota_boot_guard_ready(fg::OtaBootHealth::kStorage);
    static fg::EspAuditStorage audit_storage("audit");
    static fg::AuditStore audit_store(audit_storage);
    static fg::TimeService time_service;
    static fg::AuditPublisher audit(audit_store, 16, &time_service);
    static fg::OtaJournal ota_journal(storage);
    const bool audit_ready = audit_store.initialize() == fg::AuditResult::Ok;
    if (!audit_ready) {
        ESP_LOGE(kLogTag, "Audit storage unavailable; local fingerprint access remains enabled");
        fg::ota_boot_guard_fail();
    } else if (!audit.append(fg::system_audit_event(event_journal::CommonEvent::Startup,
                                                   static_cast<uint16_t>(reset_reason),
                                                   static_cast<uint64_t>(esp_timer_get_time() / 1000)))) {
        ESP_LOGE(kLogTag, "Startup event could not be recorded");
        fg::ota_boot_guard_fail();
    } else fg::ota_boot_guard_ready(fg::OtaBootHealth::kAudit);
    static fg::ConfigStore config(storage);
    std::string ntp_server;
    const fg::StoreResult ntp_result = config.load_ntp_server(&ntp_server);
    if (ntp_result != fg::StoreResult::Ok && ntp_result != fg::StoreResult::NotFound)
        ESP_LOGW(kLogTag, "NTP setting unavailable; using default NTP server");
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
    fg::MqttSettings loaded_mqtt;
    const fg::StoreResult mqtt_result = config.load_mqtt(&loaded_mqtt);
    if (mqtt_result != fg::StoreResult::Ok && mqtt_result != fg::StoreResult::NotFound)
        ESP_LOGW(kLogTag, "MQTT settings unavailable; MQTT is disabled until a valid reboot");
    const fg::MqttSettings active_mqtt = loaded_mqtt;
#endif
    static fg::DoorSensor door_sensor(audit, config);
    door_sensor.start();
    static fg::HubCommandLedger hub_ledger(storage);
    static fg::HubAuth hub_auth(storage);
    hub_ledger.initialize();
    hub_auth.attach_ledger(hub_ledger);
    static fg::FingerprintTask fingerprint_task(storage, audit, hub_auth, hub_ledger);
    fg::ota_restart_bind_gate(&fingerprint_task);
    if (!fingerprint_task.start() || !safe_outputs) fg::ota_boot_guard_fail();
    static fg::Provisioning provisioning(storage, network_notification, &fingerprint_task);
    const esp_err_t network_result = provisioning.start();
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
    static device_mqtt::EspMqttPort mqtt_port;
    static device_mqtt::Client mqtt_client(mqtt_port);
    static device_mqtt::EspMqttWorker mqtt_worker;
    static auto mqtt_transport = std::make_shared<fg::MqttTransport>(mqtt_client, active_mqtt);
    if (!mqtt_worker.start(mqtt_client) || !mqtt_transport->start(audit))
        ESP_LOGW(kLogTag, "MQTT client unavailable; it will remain disabled until the next boot");
#endif
    if (!time_service.start(ntp_server)) ESP_LOGE(kLogTag, "SNTP unavailable; audit UTC remains unknown until a future boot");
    if (network_result == ESP_OK) {
        fg::ota_boot_guard_ready(fg::OtaBootHealth::kNetwork);
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
        static fg::AdminServer admin(storage, config, active_mqtt, provisioning, fingerprint_task, door_sensor, audit, hub_auth, hub_ledger,
                                     time_service, [&] { return mqtt_transport->status(); });
#else
        static fg::AdminServer admin(storage, config, provisioning, fingerprint_task, door_sensor, audit, hub_auth, hub_ledger, time_service);
#endif
        admin.start();
    } else {
        fg::ota_boot_guard_fail();
        ESP_LOGE(kLogTag, "Networking unavailable: %s", esp_err_to_name(network_result));
    }

    uint64_t next_ota_reconcile = 0;
    uint64_t next_network_observation = 0;
    event_journal::NetworkTransitions network_events(kNetworkSettleMs, kNetworkEventIntervalMs);
    while (true) {
        if (network_result == ESP_OK) provisioning.poll();
#if defined(CONFIG_FG_EVENT_TRANSPORT_MQTT)
        mqtt_transport->poll();
#endif
        const auto now = static_cast<uint64_t>(esp_timer_get_time() / 1000);
        if (audit_ready && network_result == ESP_OK && now >= next_network_observation) {
            const auto state = provisioning.snapshot().status;
            const bool intentional = state.trial || state.maintenance || state.maintenance_entering || state.ap_closing ||
                                     state.intentional_reconnect;
            const auto transition = network_events.observe(state.connected, intentional, now);
            if (transition != event_journal::NetworkTransition::None) {
                const auto code = transition == event_journal::NetworkTransition::Lost ? event_journal::CommonEvent::NetworkLost :
                                                                                        event_journal::CommonEvent::NetworkRestored;
                audit.publish(fg::system_audit_event(code, 0, now));
            }
            next_network_observation = now + kNetworkObservationIntervalMs;
        }
        if (now >= next_ota_reconcile) {
            if (provisioning.begin_ota_reconciliation()) {
                reconcile_ota_startup(ota_journal, audit);
                provisioning.end_ota_reconciliation();
            }
            next_ota_reconcile = now + kOtaReconcileIntervalMs;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
