#pragma once

#include <stdint.h>

namespace PreferencesStore {
struct DeviceConfig {
  char wifiSsid[33];
  char wifiPassword[65];
  char supabaseUrl[129];
  char supabaseApiKey[257];
  char deviceId[33];
  char deviceSecret[513];
  uint32_t measurementIntervalMs;
  uint32_t uploadIntervalMs;
};

bool begin();
bool validateConfig(const DeviceConfig &config);
bool saveConfig(const DeviceConfig &config);
bool loadConfig(DeviceConfig &config);
bool clearConfig();
bool clearAll();
uint32_t lastSuccessfulSync();
bool setLastSuccessfulSync(uint32_t unixTime);
uint32_t lastEnergyThreshold();
bool hasEnergyThreshold();
bool setLastEnergyThreshold(uint32_t threshold);
}  // namespace PreferencesStore
