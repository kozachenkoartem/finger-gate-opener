#include "ota_transaction.hpp"

namespace fg {

OtaTransaction::~OtaTransaction()
{
    if (state_ == State::Writing) target_.abort();
}

OtaTransactionResult OtaTransaction::begin(size_t size)
{
    if (state_ != State::Initial || size == 0 || size > kMaximumSize) return OtaTransactionResult::Invalid;
    if (!target_.begin(size)) { state_ = State::Finished; return OtaTransactionResult::Failed; }
    expected_ = size;
    state_ = State::Writing;
    return OtaTransactionResult::Ok;
}

OtaTransactionResult OtaTransaction::write(const void* data, size_t size)
{
    if (state_ != State::Writing || !data || !size || size > expected_ - received_) return OtaTransactionResult::Invalid;
    if (!target_.write(data, size)) {
        target_.abort();
        state_ = State::Finished;
        return OtaTransactionResult::Failed;
    }
    received_ += size;
    return OtaTransactionResult::Ok;
}

OtaTransactionResult OtaTransaction::finish()
{
    if (state_ != State::Writing || received_ != expected_) return OtaTransactionResult::Invalid;
    state_ = State::Finished;
    if (!target_.finish()) return OtaTransactionResult::Failed;
    if (target_.image_size() != expected_) { target_.reject_image(); return OtaTransactionResult::Failed; }
    const auto preparation = target_.prepare_selection();
    if (preparation == OtaSelectionPreparation::Failed) return OtaTransactionResult::Failed;
    if (preparation == OtaSelectionPreparation::RestartRequired) return OtaTransactionResult::RestartRequiredUncertain;
    return target_.select() ? OtaTransactionResult::RestartRequired : OtaTransactionResult::RestartRequiredUncertain;
}

}
