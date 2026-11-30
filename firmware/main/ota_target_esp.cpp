#include "ota_target_esp.hpp"

#include "esp_random.h"
#include "esp_image_format.h"
#include "esp_timer.h"

namespace fg {

EspOtaTarget::EspOtaTarget(KeyValueStore& storage, AuditPublisher& audit)
    : journal_(storage), audit_(audit)
{
    mbedtls_sha256_init(&sha_);
}

EspOtaTarget::~EspOtaTarget()
{
    abort();
    mbedtls_sha256_free(&sha_);
}

bool EspOtaTarget::begin(size_t size)
{
    OtaJournalEntry previous;
    if (journal_.load(&previous) != StoreResult::NotFound || size == 0 || size > OtaTransaction::kMaximumSize) return false;
    const auto* running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (!running || esp_ota_get_state_partition(running, &state) != ESP_OK || state != ESP_OTA_IMG_VALID) return false;
    entry_.image_size = size;
    entry_.attempt_id = (static_cast<uint64_t>(esp_random()) << 32) | esp_random();
    if (!entry_.attempt_id) entry_.attempt_id = 1;
    target_ = esp_ota_get_next_update_partition(nullptr);
    if (!target_ || size > target_->size || mbedtls_sha256_starts(&sha_, 0) != 0) {
        record_failure(event_journal::OtaReason::BeginFailed);
        return false;
    }
    if (esp_ota_begin(target_, OTA_WITH_SEQUENTIAL_WRITES, &handle_) != ESP_OK) {
        record_failure(event_journal::OtaReason::BeginFailed);
        return false;
    }
    handle_open_ = true;
    entry_.target_subtype = target_->subtype;
    return true;
}

bool EspOtaTarget::write(const void* data, size_t size)
{
    if (handle_open_ && esp_ota_write(handle_, data, size) == ESP_OK &&
        mbedtls_sha256_update(&sha_, static_cast<const unsigned char*>(data), size) == 0) return true;
    failure_reason_ = event_journal::OtaReason::WriteFailed;
    return false;
}

bool EspOtaTarget::finish()
{
    if (!handle_open_) return false;
    const auto result = esp_ota_end(handle_);
    handle_open_ = false;
    digest_complete_ = mbedtls_sha256_finish(&sha_, entry_.sha256.data()) == 0;
    esp_partition_pos_t position = {};
    esp_image_metadata_t metadata = {};
    if (target_) { position.offset = target_->address; position.size = target_->size; }
    if (result != ESP_OK || !digest_complete_ || !target_ || esp_image_verify(ESP_IMAGE_VERIFY, &position, &metadata) != ESP_OK) {
        record_failure(event_journal::OtaReason::FinalizeFailed);
        return false;
    }
    image_size_ = metadata.image_len;
    return true;
}

void EspOtaTarget::abort()
{
    if (handle_open_) {
        esp_ota_abort(handle_);
        handle_open_ = false;
        record_failure(failure_reason_);
    }
}

void EspOtaTarget::record_failure(event_journal::OtaReason reason)
{
    if (failure_recorded_ || !entry_.attempt_id || !entry_.image_size) return;
    AuditRecord event;
    event.type = AuditType::System;
    event.result = AuditResultCode::Failed;
    event.source = AuditSource::Admin;
    event.event_code = static_cast<uint16_t>(event_journal::CommonEvent::OtaFailed);
    event.reason_code = static_cast<uint16_t>(reason);
    event.elapsed_ms = esp_timer_get_time() / 1000;
    event.ota = OtaAuditDetails{entry_.attempt_id, entry_.image_size, entry_.sha256, digest_complete_};
    failure_recorded_ = audit_.append_ota_once(event);
}

OtaSelectionPreparation EspOtaTarget::prepare_selection()
{
    entry_.phase = OtaJournalPhase::Prepared;
    if (journal_.save(entry_) != StoreResult::Ok) {
        record_failure(event_journal::OtaReason::JournalFailed);
        return OtaSelectionPreparation::Failed;
    }
    AuditRecord event;
    event.type = AuditType::System;
    event.result = AuditResultCode::Accepted;
    event.source = AuditSource::Admin;
    event.event_code = static_cast<uint16_t>(event_journal::CommonEvent::OtaPrepared);
    event.elapsed_ms = esp_timer_get_time() / 1000;
    event.ota = OtaAuditDetails{entry_.attempt_id, entry_.image_size, entry_.sha256};
    if (!audit_.append_ota_once(event)) {
        record_failure(event_journal::OtaReason::AuditFailed);
        return OtaSelectionPreparation::Failed;
    }
    entry_.phase = OtaJournalPhase::SelectionAttempted;
    return journal_.save(entry_) == StoreResult::Ok ? OtaSelectionPreparation::Ready : OtaSelectionPreparation::RestartRequired;
}

bool EspOtaTarget::select()
{
    return target_ && esp_ota_set_boot_partition(target_) == ESP_OK;
}

}
