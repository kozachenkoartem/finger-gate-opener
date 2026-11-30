#include "time_service.hpp"

#include <cstdlib>
#include <iostream>

namespace {

class TestClock final : public device_time::Clock {
public:
    uint64_t elapsed_ms() const override { return elapsed; }
    int64_t utc_ms() const override { return utc; }
    uint64_t elapsed = 100;
    int64_t utc = 1700000000100;
};

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void test_unsynchronized_clock_never_invents_utc()
{
    fg::TimeService time;
    const fg::TimeSnapshot snapshot = time.snapshot_at(100, 1700000000000);
    require(snapshot.elapsed_ms == 100, "snapshot preserves monotonic time before sync");
    require(!snapshot.timestamp_ms, "wall clock is unknown before this boot synchronizes");
    require(!snapshot.last_sync_age_ms, "unsynchronized clock has no sync age");
}

void test_first_sync_and_holdover_keep_monotonic_age()
{
    fg::TimeService time;
    time.mark_synchronized_at(500, 1700000000500);
    const fg::TimeSnapshot first = time.snapshot_at(500, 1700000000500);
    const fg::TimeSnapshot holdover = time.snapshot_at(2500, 1700000002500);
    require(first.timestamp_ms && *first.timestamp_ms == 1700000000500, "first sync enables UTC capture");
    require(first.last_sync_age_ms && *first.last_sync_age_ms == 0, "sync age starts at zero");
    require(holdover.timestamp_ms && *holdover.timestamp_ms == 1700000002500, "holdover keeps UTC valid after network loss");
    require(holdover.last_sync_age_ms && *holdover.last_sync_age_ms == 2000, "sync age uses monotonic time");
}

void test_snapshot_is_before_or_after_first_sync_without_partial_validity()
{
    fg::TimeService time;
    const fg::TimeSnapshot before = time.snapshot_at(1000, 1700000001000);
    time.mark_synchronized_at(1000, 1700000001000);
    const fg::TimeSnapshot after = time.snapshot_at(1000, 1700000001000);
    require(!before.timestamp_ms && !before.last_sync_age_ms, "event racing before callback remains pre-sync");
    require(after.timestamp_ms && after.last_sync_age_ms && *after.last_sync_age_ms == 0,
            "event racing after callback has a complete synchronized snapshot");
}

void test_wall_clock_corrections_do_not_change_monotonic_control_time()
{
    fg::TimeService time;
    time.mark_synchronized_at(100, 1700000000100);
    const fg::TimeSnapshot forward = time.snapshot_at(1100, 1700000009000);
    const fg::TimeSnapshot backward = time.snapshot_at(2100, 1699999999000);
    require(forward.elapsed_ms == 1100 && backward.elapsed_ms == 2100, "wall-clock corrections leave monotonic time unchanged");
    require(forward.last_sync_age_ms && *forward.last_sync_age_ms == 1000, "forward correction does not alter sync age");
    require(backward.last_sync_age_ms && *backward.last_sync_age_ms == 2000, "backward correction does not alter sync age");
    require(backward.timestamp_ms && *backward.timestamp_ms == 1699999999000, "captured UTC reflects the corrected wall clock");
}

void test_reboot_and_setup_failure_are_nonfatal_and_unsynchronized()
{
    fg::TimeService synchronized;
    synchronized.mark_synchronized_at(1, 1700000000001);
    fg::TimeService rebooted;
    rebooted.mark_setup_failed();
    const fg::TimeSnapshot snapshot = rebooted.snapshot_at(2, 1700000000002);
    require(!rebooted.available(), "setup failure is observable");
    require(!snapshot.timestamp_ms && !snapshot.last_sync_age_ms, "reboot and setup failure do not inherit UTC");
}

void test_status_json_reports_sync_and_holdover()
{
    TestClock clock;
    fg::TimeService time(clock);
    require(time.status_json() == "{\"available\":false,\"synchronized\":false,\"last_sync_age_ms\":null}",
            "status before synchronization");
    time.mark_synchronized_at(clock.elapsed, clock.utc);
    require(time.status_json() == "{\"available\":true,\"synchronized\":true,\"last_sync_age_ms\":0}",
            "zero sync age is represented numerically");
    clock.elapsed += 1000;
    time.mark_setup_failed();
    require(time.status_json() == "{\"available\":false,\"synchronized\":true,\"last_sync_age_ms\":1000}",
            "failure retains previously synchronized holdover");
}

}

int main()
{
    test_unsynchronized_clock_never_invents_utc();
    test_first_sync_and_holdover_keep_monotonic_age();
    test_snapshot_is_before_or_after_first_sync_without_partial_validity();
    test_wall_clock_corrections_do_not_change_monotonic_control_time();
    test_reboot_and_setup_failure_are_nonfatal_and_unsynchronized();
    test_status_json_reports_sync_and_holdover();
    return EXIT_SUCCESS;
}
