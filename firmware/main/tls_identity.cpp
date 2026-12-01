#include "tls_identity.hpp"
#include "device_tls/identity_esp.hpp"

namespace fg {
bool TlsIdentity::initialize(KeyValueStore& storage, const std::string& hostname)
{
    static device_tls::EspBackend backend;
    static device_tls::StorageFaultLatch latch;
    device_tls::Identity identity(backend, latch);
    if (!identity.initialize(storage, {"tls_identity", hostname + ".local", "Finger Gate"})) return false;
    certificate_ = identity.certificate();
    key_ = identity.private_key();
    return true;
}
}
