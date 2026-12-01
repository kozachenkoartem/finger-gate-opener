#include "auth.hpp"

namespace fg {
namespace {
constexpr char kRecordKey[] = "admin_auth";
constexpr char kAdmin[] = "admin";

device_auth::StorageFaultLatch& boot_fault_latch()
{
    static device_auth::StorageFaultLatch latch;
    return latch;
}

}

AuthService::AuthService(KeyValueStore& storage) : AuthService(storage, boot_fault_latch()) {}
AuthService::AuthService(KeyValueStore& storage, device_auth::StorageFaultLatch& fault_latch)
    : storage_(storage, kRecordKey), service_(storage_, fault_latch, kAdmin) {}
AuthResult AuthService::initialize() { return service_.initialize(kAdmin, true); }
}
