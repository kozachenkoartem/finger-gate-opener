#pragma once

#include "audit_events.hpp"
#include "ota_journal.hpp"
#include "ota_transaction.hpp"
#include "device_ota/target_esp.hpp"

namespace fg {
class EspOtaTarget final : public OtaTarget, private device_ota::TargetAudit {
public:
    EspOtaTarget(KeyValueStore& storage, AuditPublisher& audit);
    bool begin(size_t size) override { return target_.begin(size); }
    bool write(const void* data, size_t size) override { return target_.write(data, size); }
    bool finish() override { return target_.finish(); }
    size_t image_size() const override { return target_.image_size(); }
    void reject_image() override { target_.reject_image(); }
    void abort() override { target_.abort(); }
    OtaSelectionPreparation prepare_selection() override { return target_.prepare_selection(); }
    bool select() override { return target_.select(); }
private:
    bool prepared(const device_ota::JournalEntry& entry, uint64_t now_ms) override;
    bool failed(const device_ota::JournalEntry& entry, bool digest_complete,
                device_ota::FailureReason reason, uint64_t now_ms) override;
    OtaJournal journal_;
    AuditPublisher& audit_;
    device_ota::EspOtaTarget target_;
};
}
