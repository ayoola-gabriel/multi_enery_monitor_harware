#pragma once

#include "preferences_store.h"

namespace SupabaseClient {
bool begin(const PreferencesStore::DeviceConfig *config);
void updateConfig(const PreferencesStore::DeviceConfig &config);
void requestSync();
void update();
bool takeSuccessfulSync(uint32_t &unixTime);
}  // namespace SupabaseClient
