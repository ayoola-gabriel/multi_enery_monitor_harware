#pragma once

#include <stdint.h>

namespace SdStorage {
bool initialize();
bool isInitialized();
bool lock(uint32_t timeoutMs);
void unlock();
}  // namespace SdStorage
