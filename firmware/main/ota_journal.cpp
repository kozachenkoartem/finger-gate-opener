#include "ota_journal.hpp"

#include <algorithm>
#include <vector>

namespace fg {
namespace {
constexpr char kKey[] = "ota_attempt";
constexpr uint8_t kVersion = 1;
constexpr size_t kSize = 48;
constexpr uint32_t kMaxImageSize = 0x1d0000;

bool valid(const OtaJournalEntry& entry)
{
    return (entry.phase == OtaJournalPhase::Prepared || entry.phase == OtaJournalPhase::SelectionAttempted) &&
        entry.attempt_id != 0 && entry.image_size > 0 && entry.image_size <= kMaxImageSize &&
        (entry.target_subtype == 0x10 || entry.target_subtype == 0x11);
}

std::vector<uint8_t> encode(const OtaJournalEntry& entry)
{
    std::vector<uint8_t> bytes(kSize, 0);
    bytes[0] = kVersion;
    bytes[1] = static_cast<uint8_t>(entry.phase);
    bytes[2] = entry.target_subtype;
    for (size_t i = 0; i < 8; ++i) bytes[4 + i] = static_cast<uint8_t>(entry.attempt_id >> (i * 8));
    for (size_t i = 0; i < 4; ++i) bytes[12 + i] = static_cast<uint8_t>(entry.image_size >> (i * 8));
    std::copy(entry.sha256.begin(), entry.sha256.end(), bytes.begin() + 16);
    return bytes;
}
}

OtaRecoveryAction ota_recovery_action(const OtaJournalEntry& entry, uint8_t running_subtype,
                                      uint8_t selected_subtype, OtaBootState target_state)
{
    if (!valid(entry) || (running_subtype != 0x10 && running_subtype != 0x11) ||
        (selected_subtype != 0x10 && selected_subtype != 0x11)) return OtaRecoveryAction::Unavailable;
    if (running_subtype == entry.target_subtype) {
        if (target_state == OtaBootState::PendingVerification) return OtaRecoveryAction::WaitForValidation;
        if (target_state == OtaBootState::Valid && entry.phase == OtaJournalPhase::SelectionAttempted)
            return OtaRecoveryAction::RecordSuccess;
        return OtaRecoveryAction::Unavailable;
    }
    if (selected_subtype == entry.target_subtype) {
        return target_state == OtaBootState::Invalid ? OtaRecoveryAction::Unavailable : OtaRecoveryAction::Restart;
    }
    return OtaRecoveryAction::RecordFailure;
}

StoreResult OtaJournal::load(OtaJournalEntry* entry) const
{
    if (!entry) return StoreResult::Corrupt;
    std::vector<uint8_t> bytes;
    const auto result = storage_.get(kKey, &bytes);
    if (result != StoreResult::Ok) return result;
    if (bytes.size() != kSize || bytes[0] != kVersion || bytes[3] != 0) return StoreResult::Corrupt;
    OtaJournalEntry decoded;
    decoded.phase = static_cast<OtaJournalPhase>(bytes[1]);
    decoded.target_subtype = bytes[2];
    for (size_t i = 0; i < 8; ++i) decoded.attempt_id |= static_cast<uint64_t>(bytes[4 + i]) << (i * 8);
    for (size_t i = 0; i < 4; ++i) decoded.image_size |= static_cast<uint32_t>(bytes[12 + i]) << (i * 8);
    std::copy(bytes.begin() + 16, bytes.end(), decoded.sha256.begin());
    if (!valid(decoded)) return StoreResult::Corrupt;
    *entry = decoded;
    return StoreResult::Ok;
}

StoreResult OtaJournal::save(const OtaJournalEntry& entry)
{
    if (!valid(entry)) return StoreResult::Corrupt;
    const auto bytes = encode(entry);
    const auto result = storage_.put(kKey, bytes);
    if (result == StoreResult::Ok) return result;
    std::vector<uint8_t> observed;
    return storage_.get(kKey, &observed) == StoreResult::Ok && observed == bytes ? StoreResult::Ok : StoreResult::Failed;
}

StoreResult OtaJournal::clear()
{
    const auto result = storage_.erase(kKey);
    if (result == StoreResult::Ok || result == StoreResult::NotFound) return StoreResult::Ok;
    std::vector<uint8_t> observed;
    return storage_.get(kKey, &observed) == StoreResult::NotFound ? StoreResult::Ok : StoreResult::Failed;
}

}
