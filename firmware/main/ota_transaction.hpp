#pragma once

#include "device_ota/transaction.hpp"

namespace fg {
using OtaSelectionPreparation = device_ota::OtaSelectionPreparation;
using OtaTarget = device_ota::OtaTarget;
using OtaTransactionResult = device_ota::OtaTransactionResult;

class OtaTransaction : public device_ota::OtaTransaction {
public:
    static constexpr size_t kMaximumSize = 0x1d0000;
    explicit OtaTransaction(OtaTarget& target) : device_ota::OtaTransaction(target, kMaximumSize) {}
};
}
