#pragma once

#include <stdint.h>

namespace SdStorage {
bool initialize();
bool isInitialized();
bool getFreeBytes(uint64_t &freeBytes);
bool lock(uint32_t timeoutMs);
void unlock();
}  // namespace SdStorage
