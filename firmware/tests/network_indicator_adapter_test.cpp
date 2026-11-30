#include "network_indicator_adapter.hpp"
#include <cstdlib>

int main()
{
    using namespace fg;
    const NetworkIndication network[] = {NetworkIndication::Idle, NetworkIndication::AccessPoint,
        NetworkIndication::Connecting, NetworkIndication::Connected, NetworkIndication::Failed};
    const ProvisioningIndication indicator[] = {ProvisioningIndication::Idle, ProvisioningIndication::AccessPoint,
        ProvisioningIndication::Connecting, ProvisioningIndication::Connected, ProvisioningIndication::Failed};
    for (unsigned index = 0; index < sizeof(network) / sizeof(network[0]); ++index) {
        const auto off = network_indicator({network[index], false});
        const auto on = network_indicator({network[index], true});
        if (off.indication != indicator[index] || off.access_point_active ||
            on.indication != indicator[index] || !on.access_point_active) std::abort();
    }
}
