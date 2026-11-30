#include "ota_network_lease.hpp"
#include <cassert>

int main()
{
    fg::OtaNetworkLease lease;
    fg::OtaNetworkLease::Conditions stable;
    const auto first = lease.request();
    assert(first && lease.busy());
    assert(!lease.request());
    lease.owner_decide(stable);
    assert(lease.result(first) == fg::OtaNetworkLease::Result::Granted);
    assert(lease.busy());
    lease.release(first);
    assert(!lease.busy());

    const auto cancelled = lease.request();
    lease.cancel(cancelled);
    lease.owner_decide(stable);
    assert(!lease.busy());
    const auto next = lease.request();
    lease.cancel(cancelled);
    assert(lease.busy());
    auto connecting = stable;
    connecting.station_transition = true;
    lease.owner_decide(connecting);
    assert(lease.result(next) == fg::OtaNetworkLease::Result::Rejected);
    lease.cancel(next);
    assert(!lease.busy());

    const auto race = lease.request();
    lease.owner_decide(stable);
    lease.cancel(race);
    assert(!lease.busy());

    auto check_blocked = [&](const auto& conditions) {
        const auto id = lease.request();
        lease.owner_decide(conditions);
        assert(lease.result(id) == fg::OtaNetworkLease::Result::Rejected);
        lease.cancel(id);
    };
    auto events = stable; events.events_pending = true; check_blocked(events);
    auto disconnect = stable; disconnect.station_disconnecting = true; check_blocked(disconnect);
    auto command = stable; command.command_pending = true; check_blocked(command);
    auto trial = stable; trial.trial = true; check_blocked(trial);
    auto ap_closing = stable; ap_closing.ap_closing = true; check_blocked(ap_closing);
    auto reconcile = stable; reconcile.reconciliation = true; check_blocked(reconcile);
}
