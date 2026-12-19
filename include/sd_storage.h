#pragma once

#include <stdint.h>

namespace SdStorage {
bool initialize();
bool isInitialized();
bool formatForFactoryReset();
bool lock(uint32_t timeoutMs);
void unlock();
}  // namespace SdStorage
