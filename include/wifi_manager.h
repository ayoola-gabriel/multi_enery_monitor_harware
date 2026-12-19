#pragma once

#include "preferences_store.h"

namespace WifiManager {
void begin(const PreferencesStore::DeviceConfig *config);
void update();
void updateInternetCheck();
bool isConnected();
bool hasCredentials();
bool internetAvailable();
}  // namespace WifiManager
