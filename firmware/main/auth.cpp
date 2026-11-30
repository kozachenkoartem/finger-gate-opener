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

device_auth::StorageResult convert(StoreResult result)
{
    switch (result) {
    case StoreResult::Ok: return device_auth::StorageResult::Ok;
    case StoreResult::NotFound: return device_auth::StorageResult::NotFound;
    case StoreResult::Corrupt: return device_auth::StorageResult::Corrupt;
    case StoreResult::Failed: return device_auth::StorageResult::Failed;
    }
    return device_auth::StorageResult::Failed;
}
}

device_auth::StorageResult CredentialStorageAdapter::load(std::vector<uint8_t>* value) const
{
    return convert(storage_.get(kRecordKey, value));
}

device_auth::StorageResult CredentialStorageAdapter::save(const std::vector<uint8_t>& value)
{
    return convert(storage_.put(kRecordKey, value));
}

AuthService::AuthService(KeyValueStore& storage) : AuthService(storage, boot_fault_latch()) {}
AuthService::AuthService(KeyValueStore& storage, device_auth::StorageFaultLatch& fault_latch)
    : storage_(storage), service_(storage_, fault_latch, kAdmin) {}
AuthResult AuthService::initialize() { return service_.initialize(kAdmin, true); }
}
