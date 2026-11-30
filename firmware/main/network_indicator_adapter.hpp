#pragma once

#include "indicator.hpp"
#include "network_observer.hpp"

namespace fg {
inline ProvisioningIndicatorState network_indicator(const NetworkNotification& notification)
{
    ProvisioningIndication indication = ProvisioningIndication::Idle;
    switch (notification.indication) {
    case NetworkIndication::Idle: indication = ProvisioningIndication::Idle; break;
    case NetworkIndication::AccessPoint: indication = ProvisioningIndication::AccessPoint; break;
    case NetworkIndication::Connecting: indication = ProvisioningIndication::Connecting; break;
    case NetworkIndication::Connected: indication = ProvisioningIndication::Connected; break;
    case NetworkIndication::Failed: indication = ProvisioningIndication::Failed; break;
    }
    return {indication, notification.ap_active};
}
}
