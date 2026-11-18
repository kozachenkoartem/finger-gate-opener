#include <cstdlib>
#include <iostream>

#include "gate_pulse_model.hpp"

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void test_idle_and_failed_start_keep_outputs_safe()
{
    fg::GatePulseModel pulse;
    require(pulse.outputs().led_high && !pulse.outputs().relay_high, "idle outputs must be inactive");
    require(!pulse.begin(false), "timer failure must reject pulse");
    require(pulse.outputs().led_high && !pulse.outputs().relay_high, "failed pulse must leave both outputs inactive");
}

void test_start_and_completion_switch_led_and_relay_together()
{
    fg::GatePulseModel pulse;
    require(pulse.begin(true), "armed timer must start pulse");
    require(!pulse.outputs().led_high && pulse.outputs().relay_high, "pulse must activate LED and relay together");
    require(!pulse.begin(true), "active pulse must reject overlap");
    pulse.complete();
    require(pulse.outputs().led_high && !pulse.outputs().relay_high, "completion must deactivate LED and relay together");
}

}

int main()
{
    test_idle_and_failed_start_keep_outputs_safe();
    test_start_and_completion_switch_led_and_relay_together();
    return EXIT_SUCCESS;
}
