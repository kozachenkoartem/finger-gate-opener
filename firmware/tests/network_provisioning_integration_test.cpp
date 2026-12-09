#include "provisioning.hpp"
#include "fake_network.hpp"
#include "esp_mac.h"
#include "ota_network_lease.hpp"
#include "ota_transaction.hpp"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>

namespace {
void require(bool value, const char* message)
{
    if (!value) { std::cerr << message << '\n'; std::abort(); }
}
struct Context { fg::Provisioning* provisioning = nullptr; unsigned notifications = 0; };
void observe(void* opaque, const fg::NetworkNotification& notification)
{
    auto& context = *static_cast<Context*>(opaque);
    const auto snapshot = context.provisioning->status_json();
    require(snapshot.find("\"state\":\"initializing\"") == std::string::npos, "callback sees published snapshot");
    require(snapshot.find("\"ap_active\":true") != std::string::npos && notification.ap_active,
            "callback and status agree about AP");
    require(snapshot.find("test-password") == std::string::npos, "status never exposes AP password");
    ++context.notifications;
}

class Target final : public fg::OtaTarget {
public:
    explicit Target(fg::Provisioning& provisioning) : provisioning_(provisioning) {}
    bool begin(size_t) override { return true; }
    bool write(const void*, size_t) override { return true; }
    bool finish() override { return true; }
    size_t image_size() const override { return 2; }
    void reject_image() override {}
    void abort() override
    {
        aborted = true;
        require(!provisioning_.reserve(fg::NetworkOperation::Configure, {"other", "password"}),
                "network remains held while OTA transaction aborts");
    }
    fg::OtaSelectionPreparation prepare_selection() override { return fg::OtaSelectionPreparation::Ready; }
    bool select() override { return true; }
    bool aborted = false;
private:
    fg::Provisioning& provisioning_;
};

void acquire_ota(fg::Provisioning& provisioning)
{
    bool acquired = false;
    std::thread requester([&] { acquired = provisioning.begin_ota(); });
    fake_network::wait_for_delay();
    provisioning.poll();
    requester.join();
    require(acquired, "OTA hold is acquired through production owner");
}
}

esp_err_t esp_read_mac(uint8_t* mac, int)
{
    const uint8_t value[] = {0, 0, 0, 0, 1, 0x81};
    std::memcpy(mac, value, sizeof(value));
    return ESP_OK;
}

int main()
{
    static fg::MemoryKeyValueStore storage;
    const std::string password = "test-password";
    std::vector<uint8_t> ap_password{1};
    ap_password.insert(ap_password.end(), password.begin(), password.end());
    require(storage.put("ap_password", ap_password) == fg::StoreResult::Ok, "preload legacy AP password");
    require(storage.put("wifi_rollback", {1, 0}) == fg::StoreResult::Ok, "preload old empty-network guard");
    static Context context;
    static fg::Provisioning provisioning(storage, observe, &context);
    context.provisioning = &provisioning;
    require(provisioning.start() == ESP_OK, "network starts");
    require(context.notifications == 1, "initial observer runs");
    const auto status = provisioning.status_json();
    const std::string expected = "{\"state\":\"ap_ready\",\"message\":\"Setup access point is ready\","
        "\"sta_ip\":\"\",\"ssid\":\"\",\"hostname\":\"finger-gate-0181\",\"ap_ip\":\"192.168.4.1\","
        "\"ap_ssid\":\"FingerGate-0181\",\"rssi_dbm\":null,\"ap_active\":true,\"recovery\":false,\"trial\":false,"
        "\"ap_closing\":false,\"maintenance\":false,\"maintenance_entering\":false,\"last_trial\":\"\","
        "\"ap_password_custom\":true,\"ap_remaining_ms\":0,\"ota_restoring\":false,"
        "\"network_command\":{\"id\":0,\"result\":\"\"}}";
    require(status == expected, "initial status keeps the existing wire contract");
    require(status.find("\"hostname\":\"finger-gate-0181\"") != std::string::npos &&
            status.find("\"ap_ssid\":\"FingerGate-0181\"") != std::string::npos &&
            status.find("\"ap_ip\":\"192.168.4.1\"") != std::string::npos &&
            status.find("\"ap_password_custom\":true") != std::string::npos, "legacy API fields are preserved");
    std::vector<uint8_t> bytes;
    require(storage.get("wifi_rollback", &bytes) == fg::StoreResult::NotFound,
            "legacy rollback guard is recovered by the application settings adapter");
    require(storage.get("ap_password", &bytes) == fg::StoreResult::Ok && bytes == ap_password,
            "existing AP password encoding is unchanged");
    const auto id = provisioning.reserve(fg::NetworkOperation::Configure, {"new-ssid", "new-password"});
    require(id != 0, "network command reserved");
    provisioning.finish_response(id, false);
    fake_network::now_us = 250000;
    provisioning.poll();
    require(provisioning.status_json().find("\"result\":\"response_failed\"") != std::string::npos,
            "failed HTTP response cancels the command");
    require(storage.get("wifi", &bytes) == fg::StoreResult::NotFound,
            "cancelled command does not persist candidate credentials");

    acquire_ota(provisioning);
    Target interrupted(provisioning);
    {
        fg::OtaLeaseGuard lease([&] { provisioning.end_ota(); });
        fg::OtaTransaction transaction(interrupted);
        const char byte = 1;
        require(transaction.begin(2) == fg::OtaTransactionResult::Ok &&
                transaction.write(&byte, 1) == fg::OtaTransactionResult::Ok, "partial upload begins");
    }
    require(interrupted.aborted, "interrupted OTA aborts");
    const auto after = provisioning.reserve(fg::NetworkOperation::Configure, {"other", "password"});
    require(after != 0, "network hold releases after transaction cleanup");
    provisioning.finish_response(after, false);

    acquire_ota(provisioning);
    Target complete(provisioning);
    {
        fg::OtaLeaseGuard lease([&] { provisioning.end_ota(); });
        fg::OtaTransaction transaction(complete);
        const char image[2] = {};
        require(transaction.begin(sizeof(image)) == fg::OtaTransactionResult::Ok &&
                transaction.write(image, sizeof(image)) == fg::OtaTransactionResult::Ok &&
                transaction.finish() == fg::OtaTransactionResult::RestartRequired, "validated image requires restart");
        lease.keep_until_restart();
    }
    require(!provisioning.reserve(fg::NetworkOperation::Configure, {"other", "password"}) &&
            !provisioning.begin_ota_reconciliation(), "successful selection keeps network and reconciliation locked");
    provisioning.end_ota();
}
