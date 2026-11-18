#include "gate_pulse_model.hpp"

namespace fg {

bool GatePulseModel::begin(bool timer_armed)
{
    if (!timer_armed || active_) return false;
    active_ = true;
    outputs_ = {false, true};
    return true;
}

void GatePulseModel::complete()
{
    active_ = false;
    outputs_ = {true, false};
}

}
