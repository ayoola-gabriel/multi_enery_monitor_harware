#include "preferences_store.h"

#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

namespace {
Preferences preferences;
bool preferencesReady = false;
constexpr char NAMESPACE[] = "energy";
constexpr char CONFIG_KEY[] = "config";

// Older NVS layout used a device-auth token. It is discarded during migration;
// the new Edge Function requires a separately provisioned device secret.
struct LegacyDeviceConfig {
  char wifiSsid[33];
  char wifiPassword[65];
  char supabaseUrl[129];
  char supabaseApiKey[257];
  char deviceId[33];
  char deviceAuthToken[129];
  uint32_t measurementIntervalMs;
  uint32_t uploadIntervalMs;
};

template <size_t N>
bool isTerminated(const char (&value)[N]) {
  return memchr(value, '\0', N) != nullptr;
}
}  // namespace

namespace PreferencesStore {
bool begin() {
  if (preferencesReady) return true;
  preferencesReady = preferences.begin(NAMESPACE, false);
  Serial.println(preferencesReady ? F("[PREFS] Preferences ready.")
                                 : F("[PREFS] Preferences initialization failed."));
  return preferencesReady;
}

bool validateConfig(const DeviceConfig &config) {
  if (!isTerminated(config.wifiSsid) || !isTerminated(config.wifiPassword) ||
      !isTerminated(config.supabaseUrl) || !isTerminated(config.supabaseApiKey) ||
      !isTerminated(config.deviceId) || !isTerminated(config.deviceSecret)) {
    return false;
  }

  const bool hasSsid = config.wifiSsid[0] != '\0';
  const bool hasPassword = config.wifiPassword[0] != '\0';
  if (hasSsid != hasPassword || config.deviceId[0] == '\0') return false;
  if (config.measurementIntervalMs == 0 || config.measurementIntervalMs > 60000 ||
      config.uploadIntervalMs == 0) {
    return false;
  }
  return true;
}

bool saveConfig(const DeviceConfig &config) {
  if (!begin() || !validateConfig(config)) {
    Serial.println(F("[PREFS] Refusing invalid device configuration."));
    return false;
  }
  const size_t saved = preferences.putBytes(CONFIG_KEY, &config, sizeof(config));
  if (saved != sizeof(config)) {
    Serial.println(F("[PREFS] Configuration write failed."));
    return false;
  }
  return true;
}

bool loadConfig(DeviceConfig &config) {
  if (!begin()) return false;
  const size_t storedLength = preferences.getBytesLength(CONFIG_KEY);
  if (storedLength == sizeof(LegacyDeviceConfig)) {
    LegacyDeviceConfig old{};
    if (preferences.getBytes(CONFIG_KEY, &old, sizeof(old)) != sizeof(old)) return false;
    DeviceConfig migrated{};
    memcpy(migrated.wifiSsid, old.wifiSsid, sizeof(old.wifiSsid));
    memcpy(migrated.wifiPassword, old.wifiPassword, sizeof(old.wifiPassword));
    memcpy(migrated.supabaseUrl, old.supabaseUrl, sizeof(old.supabaseUrl));
    memcpy(migrated.supabaseApiKey, old.supabaseApiKey, sizeof(old.supabaseApiKey));
    memcpy(migrated.deviceId, old.deviceId, sizeof(old.deviceId));
    migrated.measurementIntervalMs = old.measurementIntervalMs;
    migrated.uploadIntervalMs = old.uploadIntervalMs;
    if (!validateConfig(migrated) ||
        preferences.putBytes(CONFIG_KEY, &migrated, sizeof(migrated)) != sizeof(migrated)) {
      Serial.println(F("[PREFS] Configuration migration failed; retaining old record."));
      return false;
    }
    config = migrated;
    Serial.println(F("[PREFS] Configuration upgraded for longer device tokens."));
    return true;
  }
  if (storedLength != sizeof(config)) return false;
  DeviceConfig loaded{};
  if (preferences.getBytes(CONFIG_KEY, &loaded, sizeof(loaded)) != sizeof(loaded) ||
      !validateConfig(loaded)) {
    Serial.println(F("[PREFS] Stored configuration is invalid."));
    return false;
  }
  Serial.printf("[PREFS] Configuration loaded (Wi-Fi=%s, cloud=%s, measurement=%lu ms, upload=%lu ms).\n",
                loaded.wifiSsid[0] != '\0' ? "configured" : "unset",
                loaded.supabaseUrl[0] != '\0' ? "configured" : "unset",
                static_cast<unsigned long>(loaded.measurementIntervalMs),
                static_cast<unsigned long>(loaded.uploadIntervalMs));

  config = loaded;
  return true;
}

bool clearConfig() {
  return begin() && preferences.remove(CONFIG_KEY);
}

bool clearAll() {
  if (!begin()) return false;
  const bool cleared = preferences.clear();
  if (!cleared) Serial.println(F("[PREFS] Could not clear the energy namespace."));
  return cleared;
}

uint32_t lastSuccessfulSync() {
  return begin() ? preferences.getUInt("last_sync", 0) : 0;
}

bool setLastSuccessfulSync(uint32_t unixTime) {
  return begin() && preferences.putUInt("last_sync", unixTime) == sizeof(uint32_t);
}

uint32_t lastEnergyThreshold() {
  return begin() ? preferences.getUInt("energy_kwh", 0) : 0;
}

bool hasEnergyThreshold() {
  return begin() && preferences.isKey("energy_kwh");
}

bool setLastEnergyThreshold(uint32_t threshold) {
  return begin() && preferences.putUInt("energy_kwh", threshold) == sizeof(uint32_t);
}
}  // namespace PreferencesStore
