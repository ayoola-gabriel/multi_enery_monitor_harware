#pragma once

namespace BleProvisioning {
bool begin(const char *deviceId);
// Call from loop(). Returns true when saved configuration changed.
bool update();
void updateConnectionStatus(bool wifiConnected, bool internetConnected,
                            bool timeSynchronized);
}  // namespace BleProvisioning
