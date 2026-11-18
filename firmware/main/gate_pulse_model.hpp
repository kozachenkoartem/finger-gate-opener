#pragma once

namespace fg {

struct GateOutputs {
    bool led_high = true;
    bool relay_high = false;
};

class GatePulseModel {
public:
    const GateOutputs& outputs() const { return outputs_; }
    bool begin(bool timer_armed);
    void complete();

private:
    GateOutputs outputs_;
    bool active_ = false;
};

}
