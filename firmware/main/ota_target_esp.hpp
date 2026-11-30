#pragma once

#include "audit_events.hpp"
#include "ota_journal.hpp"
#include "ota_transaction.hpp"
#include "event_journal/events.hpp"

#include "esp_ota_ops.h"
#include "mbedtls/sha256.h"

namespace fg {

class EspOtaTarget final : public OtaTarget {
public:
    EspOtaTarget(KeyValueStore& storage, AuditPublisher& audit);
    ~EspOtaTarget() override;
    bool begin(size_t size) override;
    bool write(const void* data, size_t size) override;
    bool finish() override;
    size_t image_size() const override { return image_size_; }
    void reject_image() override { record_failure(event_journal::OtaReason::SizeMismatch); }
    void abort() override;
    OtaSelectionPreparation prepare_selection() override;
    bool select() override;

private:
    OtaJournal journal_;
    AuditPublisher& audit_;
    OtaJournalEntry entry_{};
    const esp_partition_t* target_ = nullptr;
    esp_ota_handle_t handle_ = 0;
    bool handle_open_ = false;
    size_t image_size_ = 0;
    mbedtls_sha256_context sha_;
    bool digest_complete_ = false;
    bool failure_recorded_ = false;
    event_journal::OtaReason failure_reason_ = event_journal::OtaReason::Aborted;
    void record_failure(event_journal::OtaReason reason);
};

}
