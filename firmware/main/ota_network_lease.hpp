#pragma once

#include "device_network/network_hold.hpp"

namespace fg {
using OtaNetworkLease = device_network::NetworkHold;

template <typename Release>
class OtaLeaseGuard {
public:
    explicit OtaLeaseGuard(Release release) : release_(release) {}
    OtaLeaseGuard(const OtaLeaseGuard&) = delete;
    OtaLeaseGuard& operator=(const OtaLeaseGuard&) = delete;
    ~OtaLeaseGuard() { if (active_) release_(); }
    void keep_until_restart() { active_ = false; }
private:
    Release release_;
    bool active_ = true;
};
}
