#include "ota_transaction.hpp"
#include "ota_network_lease.hpp"

#include <cstdlib>
#include <iostream>

namespace {
void require(bool ok, const char* message)
{
    if (!ok) { std::cerr << message << '\n'; std::exit(EXIT_FAILURE); }
}

struct Target final : fg::OtaTarget {
    bool begin(size_t) override { return begin_ok; }
    bool write(const void*, size_t) override { return write_ok; }
    bool finish() override { ++finished; return finish_ok; }
    void abort() override { ++aborted; }
    size_t image_size() const override { return verified_size; }
    void reject_image() override { ++rejected; }
    fg::OtaSelectionPreparation prepare_selection() override { ++prepared; return preparation; }
    bool select() override { ++selected; return select_ok; }
    bool begin_ok = true, write_ok = true, finish_ok = true, select_ok = true;
    fg::OtaSelectionPreparation preparation = fg::OtaSelectionPreparation::Ready;
    size_t verified_size = 2;
    int aborted = 0, finished = 0, prepared = 0, selected = 0, rejected = 0;
};
}

int main()
{
    using fg::OtaTransaction;
    using fg::OtaTransactionResult;
    char data[2] = {};
    Target stale_tail;
    stale_tail.verified_size = 4;
    {
        OtaTransaction tx(stale_tail);
        require(tx.begin(2) == OtaTransactionResult::Ok && tx.write(data, 2) == OtaTransactionResult::Ok, "truncated upload received");
        require(tx.finish() == OtaTransactionResult::Failed, "old flash tail cannot complete a truncated upload");
    }
    require(stale_tail.rejected == 1 && stale_tail.selected == 0 && stale_tail.prepared == 0,
            "length mismatch is recorded before boot selection");
    Target partial;
    {
        OtaTransaction tx(partial);
        require(tx.begin(0) == OtaTransactionResult::Invalid, "empty image rejected");
        require(tx.begin(OtaTransaction::kMaximumSize + 1) == OtaTransactionResult::Invalid, "oversized image rejected");
        require(tx.begin(2) == OtaTransactionResult::Ok, "upload begins");
        require(tx.write(data, 1) == OtaTransactionResult::Ok, "partial data accepted");
        require(tx.finish() == OtaTransactionResult::Invalid, "incomplete image cannot be selected");
    }
    require(partial.aborted == 1 && partial.selected == 0, "interrupted upload aborted");
    Target failed_write;
    failed_write.write_ok = false;
    {
        OtaTransaction tx(failed_write);
        require(tx.begin(2) == OtaTransactionResult::Ok, "write failure upload begins");
        require(tx.write(data, 2) == OtaTransactionResult::Failed, "failed flash write fails upload");
        require(tx.finish() == OtaTransactionResult::Invalid, "failed upload cannot reach selection");
    }
    require(failed_write.aborted == 1 && failed_write.selected == 0, "failed write aborts once and leaves selection untouched");
    Target invalid;
    invalid.finish_ok = false;
    {
        OtaTransaction tx(invalid);
        require(tx.begin(2) == OtaTransactionResult::Ok && tx.write(data, 2) == OtaTransactionResult::Ok, "image received");
        require(tx.finish() == OtaTransactionResult::Failed, "invalid image rejected");
    }
    require(invalid.aborted == 0 && invalid.selected == 0, "finished handle not aborted or selected");
    Target preparation_failed;
    preparation_failed.preparation = fg::OtaSelectionPreparation::Failed;
    {
        OtaTransaction tx(preparation_failed);
        require(tx.begin(2) == OtaTransactionResult::Ok && tx.write(data, 2) == OtaTransactionResult::Ok, "image received");
        require(tx.finish() == OtaTransactionResult::Failed, "failed preparation cannot select image");
    }
    require(preparation_failed.selected == 0, "failed preparation never selects boot slot");
    Target ambiguous;
    ambiguous.select_ok = false;
    {
        OtaTransaction tx(ambiguous);
        require(tx.begin(2) == OtaTransactionResult::Ok && tx.write(data, 2) == OtaTransactionResult::Ok, "image received");
        require(tx.finish() == OtaTransactionResult::RestartRequiredUncertain, "selection failure still requires restart with uncertain outcome");
    }
    require(ambiguous.prepared == 1 && ambiguous.selected == 1 && ambiguous.aborted == 0, "selection prepared before attempt");
    Target journal_uncertain;
    journal_uncertain.preparation = fg::OtaSelectionPreparation::RestartRequired;
    {
        OtaTransaction tx(journal_uncertain);
        require(tx.begin(2) == OtaTransactionResult::Ok && tx.write(data, 2) == OtaTransactionResult::Ok, "image received");
        require(tx.finish() == OtaTransactionResult::RestartRequiredUncertain, "ambiguous journal update requires restart");
    }
    require(journal_uncertain.selected == 0, "selection never attempted with uncertain journal");

    Target cancelled;
    bool released = false;
    {
        fg::OtaLeaseGuard guard([&] { require(cancelled.aborted == 1, "abort precedes lease release"); released = true; });
        OtaTransaction tx(cancelled);
        require(tx.begin(2) == OtaTransactionResult::Ok, "interrupted upload starts");
    }
    require(released && cancelled.selected == 0, "interrupted upload releases after cleanup");
    released = false;
    {
        fg::OtaLeaseGuard guard([&] { released = true; });
        guard.keep_until_restart();
    }
    require(!released, "selection retains lease through restart even if response fails");
}
