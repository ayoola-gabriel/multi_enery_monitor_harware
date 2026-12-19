#pragma once

#include <stddef.h>

#include "telemetry.h"

namespace UploadQueue {
bool begin();
bool append(const Telemetry &record);
bool sealCurrent();
bool oldestFile(char *path, size_t pathCapacity);
bool loadBatch(const char *path, Telemetry *records, size_t capacity,
               size_t &count);
bool acknowledge(const char *path);
}  // namespace UploadQueue
