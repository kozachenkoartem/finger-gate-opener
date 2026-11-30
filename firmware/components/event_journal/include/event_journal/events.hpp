#pragma once

#include <cstdint>

namespace event_journal {
// Значения каталогов сохраняются во flash и не должны перенумеровываться.
enum class CommonEvent : uint16_t {
    Unknown = 0,
    Authentication = 0x0101,
    Network = 0x0102,
    System = 0x0103,
    OtaPrepared = 0x0201,
    OtaConfirmed = 0x0202,
    OtaFailed = 0x0203,
    OtaRecoveryUnconfirmed = 0x0204,
};

enum class OtaReason : uint16_t {
    Unspecified = 0,
    BeginFailed = 1,
    WriteFailed = 2,
    FinalizeFailed = 3,
    SizeMismatch = 4,
    Aborted = 5,
    JournalFailed = 6,
    AuditFailed = 7,
    RecoveryUndetermined = 8,
};
}
