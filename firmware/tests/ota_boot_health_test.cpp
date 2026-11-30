#include "ota_boot_health.hpp"

#include <cstdlib>
#include <iostream>

namespace {
void require(bool ok, const char* message)
{
    if (!ok) { std::cerr << message << '\n'; std::exit(EXIT_FAILURE); }
}
}

int main()
{
    using namespace fg;
    OtaBootHealth health(100);
    health.ready(OtaBootHealth::kStorage | OtaBootHealth::kAudit | OtaBootHealth::kGate | OtaBootHealth::kNetwork);
    require(health.evaluate(599) == OtaHealthDecision::Wait, "admin readiness required");
    health.ready(OtaBootHealth::kAdmin);
    require(health.evaluate(600) == OtaHealthDecision::Confirm, "all required subsystems healthy");
    require(health.evaluate(60100) == OtaHealthDecision::Reject, "deadline cannot be bypassed by late readiness");
    OtaBootHealth failed(1);
    failed.fail();
    failed.ready(OtaBootHealth::kRequired);
    require(failed.evaluate(2) == OtaHealthDecision::Reject, "explicit startup failure wins");
}
