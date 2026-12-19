#pragma once

#include <stddef.h>

namespace BleProvisioning {
bool begin(const char *deviceId);
// Call from loop(). Returns true when saved configuration changed.
bool update();
bool getPairingPin(char *buffer, size_t bufferSize);
void updateConnectionStatus(bool wifiConnected, bool internetConnected,
                            bool timeSynchronized);
}  // namespace BleProvisioning
