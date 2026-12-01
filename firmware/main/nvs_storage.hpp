#pragma once

#include "device_storage/nvs.hpp"

namespace fg {
class NvsKeyValueStore final : public device_storage::NvsStore {
public:
    NvsKeyValueStore() : device_storage::NvsStore("finger_gate") {}
};
}
