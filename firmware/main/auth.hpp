#pragma once

#include "device_auth/service.hpp"
#include "device_auth/kv_storage.hpp"
#include "user_store.hpp"

namespace fg {
using AuthResult = device_auth::AuthResult;
using Session = device_auth::Session;

class AuthService {
public:
    explicit AuthService(KeyValueStore& storage);
    AuthService(KeyValueStore& storage, device_auth::StorageFaultLatch& fault_latch);
    AuthResult initialize();
    AuthResult login(const std::string& username, const std::string& password, uint64_t now_ms, Session* out)
    { return service_.login(username, password, now_ms, out); }
    AuthResult authorize(const std::string& token, const std::string& csrf, bool mutation,
                         bool allow_password_change, uint64_t now_ms, Session* out = nullptr)
    { return service_.authorize(token, csrf, mutation, allow_password_change, now_ms, out); }
    AuthResult change_password(const std::string& token, const std::string& csrf,
                               const std::string& password, uint64_t now_ms)
    { return service_.change_password(token, csrf, password, now_ms); }
    AuthResult logout(const std::string& token, const std::string& csrf, uint64_t now_ms)
    { return service_.logout(token, csrf, now_ms); }
    device_auth::AuthService& core() { return service_; }
private:
    device_auth::KvCredentialStorage storage_;
    device_auth::AuthService service_;
};
}
