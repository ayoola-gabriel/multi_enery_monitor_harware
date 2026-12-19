#include "ble_provisioning.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <NimBLEDevice.h>
#include <esp_system.h>
#include <string.h>

#include "preferences_store.h"
#include "rtc_clock.h"
#include "wifi_manager.h"

namespace {
constexpr char SERVICE_UUID[] = "4c721000-9c47-4fd2-a272-85eb00000000";
constexpr char DEVICE_INFO_UUID[] = "4c721001-9c47-4fd2-a272-85eb00000000";
constexpr char WIFI_CONFIG_UUID[] = "4c721002-9c47-4fd2-a272-85eb00000000";
constexpr char CLOUD_CONFIG_UUID[] = "4c721003-9c47-4fd2-a272-85eb00000000";
constexpr char PROVISION_STATUS_UUID[] = "4c721004-9c47-4fd2-a272-85eb00000000";
constexpr char TIME_SYNC_UUID[] = "4c721005-9c47-4fd2-a272-85eb00000000";
constexpr char WIFI_STATUS_UUID[] = "4c721006-9c47-4fd2-a272-85eb00000000";
constexpr char INTERNET_STATUS_UUID[] = "4c721007-9c47-4fd2-a272-85eb00000000";
constexpr char COMMAND_UUID[] = "4c721008-9c47-4fd2-a272-85eb00000000";
constexpr char DEVICE_AUTH_UUID[] = "4c721009-9c47-4fd2-a272-85eb00000000";
constexpr size_t MAX_JSON_LENGTH = 768;
enum class PendingWrite : uint8_t { None, Wifi, Cloud, DeviceAuth, Time, Command };

NimBLEServer *server = nullptr;
NimBLECharacteristic *deviceInfoCharacteristic = nullptr;
NimBLECharacteristic *wifiConfigCharacteristic = nullptr;
NimBLECharacteristic *cloudConfigCharacteristic = nullptr;
NimBLECharacteristic *deviceAuthCharacteristic = nullptr;
NimBLECharacteristic *provisionStatusCharacteristic = nullptr;
NimBLECharacteristic *timeSyncCharacteristic = nullptr;
NimBLECharacteristic *wifiStatusCharacteristic = nullptr;
NimBLECharacteristic *internetStatusCharacteristic = nullptr;
NimBLECharacteristic *commandCharacteristic = nullptr;

PreferencesStore::DeviceConfig stagedConfig{};
PreferencesStore::DeviceConfig pendingConfig{};
portMUX_TYPE pendingMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool configPending = false;
volatile bool timePending = false;
volatile bool commandPending = false;
volatile bool rawWritePending = false;
volatile bool advertisingRestartPending = false;
volatile bool securityDisconnectPending = false;
uint16_t securityDisconnectHandle = 0;
PendingWrite pendingWriteType = PendingWrite::None;
char pendingWriteJson[MAX_JSON_LENGTH] = {};
char pendingTimestamp[24] = {};
char pendingCommand[24] = {};
char provisionState[24] = "ready";
char publishedProvisionState[24] = {};
bool lastWifiConnected = false;
bool lastInternetConnected = false;
bool lastTimeSynchronized = false;
bool havePublishedStatus = false;
uint32_t pairingPasskey = 0;
bool pairingPinVisible = false;

void setProvisionState(const char *state) {
  portENTER_CRITICAL(&pendingMux);
  snprintf(provisionState, sizeof(provisionState), "%s", state);
  portEXIT_CRITICAL(&pendingMux);
}

void notifyValue(NimBLECharacteristic *characteristic, const char *value) {
  if (characteristic == nullptr) return;
  characteristic->setValue(value);
  characteristic->notify();
}

bool copyJsonString(JsonDocument &document, const char *key, char *destination,
                    size_t destinationSize, bool required) {
  JsonVariant value = document[key];
  if (value.isUnbound()) return !required;
  if (!value.is<const char *>()) return false;
  const char *text = value.as<const char *>();
  const size_t length = strlen(text);
  if (length >= destinationSize) return false;
  memcpy(destination, text, length + 1);
  return true;
}

PreferencesStore::DeviceConfig getStagedConfig() {
  PreferencesStore::DeviceConfig config{};
  portENTER_CRITICAL(&pendingMux);
  config = stagedConfig;
  portEXIT_CRITICAL(&pendingMux);
  return config;
}

void setStagedConfig(const PreferencesStore::DeviceConfig &config) {
  portENTER_CRITICAL(&pendingMux);
  stagedConfig = config;
  portEXIT_CRITICAL(&pendingMux);
}

bool parseJson(const char *raw, JsonDocument &document) {
  if (raw == nullptr || raw[0] == '\0' || strlen(raw) >= MAX_JSON_LENGTH) return false;
  return deserializeJson(document, raw) == DeserializationError::Ok && document.is<JsonObject>();
}

void processProvisioningWrite(PendingWrite type, const char *raw) {
  JsonDocument document;
  if (!parseJson(raw, document)) {
    Serial.println(F("[BLE] Invalid JSON payload or payload exceeds 768 bytes."));
    setProvisionState("invalid_json");
    return;
  }

  if (type == PendingWrite::Wifi || type == PendingWrite::Cloud ||
      type == PendingWrite::DeviceAuth) {
    PreferencesStore::DeviceConfig updated = getStagedConfig();
    bool valid = false;
    if (type == PendingWrite::Wifi) {
      valid = copyJsonString(document, "ssid", updated.wifiSsid,
                             sizeof(updated.wifiSsid), true) &&
              copyJsonString(document, "password", updated.wifiPassword,
                             sizeof(updated.wifiPassword), true) &&
              PreferencesStore::validateConfig(updated);
      setProvisionState(valid ? "saving_wifi" : "invalid_wifi");
    } else if (type == PendingWrite::Cloud) {
      valid = copyJsonString(document, "supabaseUrl", updated.supabaseUrl,
                             sizeof(updated.supabaseUrl), true) &&
              copyJsonString(document, "supabaseApiKey", updated.supabaseApiKey,
                             sizeof(updated.supabaseApiKey), true) &&
              strncmp(updated.supabaseUrl, "https://", 8) == 0 &&
              updated.supabaseApiKey[0] != '\0' &&
              PreferencesStore::validateConfig(updated);
      setProvisionState(valid ? "saving_cloud" : "invalid_cloud");
    } else {
      valid = copyJsonString(document, "deviceId", updated.deviceId,
                             sizeof(updated.deviceId), true) &&
              copyJsonString(document, "deviceSecret", updated.deviceSecret,
                             sizeof(updated.deviceSecret), true) &&
              strlen(updated.deviceSecret) >= 32 &&
              PreferencesStore::validateConfig(updated);
      setProvisionState(valid ? "saving_device_secret" : "invalid_device_secret");
    }
    if (valid) {
      portENTER_CRITICAL(&pendingMux);
      stagedConfig = updated;
      pendingConfig = updated;
      configPending = true;
      portEXIT_CRITICAL(&pendingMux);
    }
    return;
  }

  if (type == PendingWrite::Time) {
    const char *isoTime = document["timestamp"] | "";
    if (strlen(isoTime) != 19 || isoTime[4] != '-' || isoTime[7] != '-' ||
        isoTime[10] != 'T' || isoTime[13] != ':' || isoTime[16] != ':') {
      setProvisionState("invalid_time");
      return;
    }
    portENTER_CRITICAL(&pendingMux);
    snprintf(pendingTimestamp, sizeof(pendingTimestamp), "%s", isoTime);
    timePending = true;
    portEXIT_CRITICAL(&pendingMux);
    setProvisionState("syncing_time");
    return;
  }

  if (type == PendingWrite::Command) {
    const char *command = document["command"] | "";
    if (strcmp(command, "restart") != 0 && strcmp(command, "clearWifi") != 0) {
      setProvisionState("unknown_command");
      return;
    }
    portENTER_CRITICAL(&pendingMux);
    snprintf(pendingCommand, sizeof(pendingCommand), "%s", command);
    commandPending = true;
    portEXIT_CRITICAL(&pendingMux);
    setProvisionState("command_accepted");
  }
}

class ProvisioningServerCallbacks final : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *, NimBLEConnInfo &connInfo) override {
    Serial.printf("[BLE] Client connected: %s\n", connInfo.getAddress().toString().c_str());
    setProvisionState("pairing");
  }

  void onDisconnect(NimBLEServer *, NimBLEConnInfo &, int reason) override {
    (void)reason;
    portENTER_CRITICAL(&pendingMux);
    pairingPinVisible = false;
    portEXIT_CRITICAL(&pendingMux);
    setProvisionState("ready");
    portENTER_CRITICAL(&pendingMux);
    advertisingRestartPending = true;
    portEXIT_CRITICAL(&pendingMux);
  }

  uint32_t onPassKeyDisplay() override {
    portENTER_CRITICAL(&pendingMux);
    pairingPinVisible = true;
    portEXIT_CRITICAL(&pendingMux);
    Serial.printf("[BLE] Pairing passkey: %06lu\n", static_cast<unsigned long>(pairingPasskey));
    return pairingPasskey;
  }

  void onAuthenticationComplete(NimBLEConnInfo &connInfo) override {
    portENTER_CRITICAL(&pendingMux);
    pairingPinVisible = false;
    portEXIT_CRITICAL(&pendingMux);
    if (!connInfo.isEncrypted() || !connInfo.isAuthenticated()) {
      portENTER_CRITICAL(&pendingMux);
      securityDisconnectHandle = connInfo.getConnHandle();
      securityDisconnectPending = true;
      portEXIT_CRITICAL(&pendingMux);
      setProvisionState("security_failed");
      return;
    }
    setProvisionState("paired");
  }
} serverCallbacks;

class ProvisioningCharacteristicCallbacks final : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *characteristic, NimBLEConnInfo &connInfo) override {
    if (!connInfo.isEncrypted() || !connInfo.isAuthenticated()) {
      setProvisionState("write_rejected");
      return;
    }

    const std::string raw = characteristic->getValue();
    characteristic->setValue("");  // Do not retain credential JSON in the GATT value.
    PendingWrite type = PendingWrite::None;
    if (characteristic == wifiConfigCharacteristic) type = PendingWrite::Wifi;
    else if (characteristic == cloudConfigCharacteristic) type = PendingWrite::Cloud;
    else if (characteristic == deviceAuthCharacteristic) type = PendingWrite::DeviceAuth;
    else if (characteristic == timeSyncCharacteristic) type = PendingWrite::Time;
    else if (characteristic == commandCharacteristic) type = PendingWrite::Command;
    if (type == PendingWrite::None || raw.empty() || raw.size() >= MAX_JSON_LENGTH) {
      setProvisionState("invalid_json");
      return;
    }
    bool accepted = false;
    portENTER_CRITICAL(&pendingMux);
    if (!rawWritePending) {
      memcpy(pendingWriteJson, raw.data(), raw.size());
      pendingWriteJson[raw.size()] = '\0';
      pendingWriteType = type;
      rawWritePending = true;
      accepted = true;
    }
    portEXIT_CRITICAL(&pendingMux);
    if (!accepted) setProvisionState("write_busy");
  }
} characteristicCallbacks;

void publishStatus(bool wifiConnected, bool internetConnected, bool timeSynchronized) {
  char stateSnapshot[sizeof(provisionState)];
  PreferencesStore::DeviceConfig configSnapshot{};
  portENTER_CRITICAL(&pendingMux);
  snprintf(stateSnapshot, sizeof(stateSnapshot), "%s", provisionState);
  configSnapshot = stagedConfig;
  portEXIT_CRITICAL(&pendingMux);
  if (havePublishedStatus && wifiConnected == lastWifiConnected &&
      internetConnected == lastInternetConnected &&
      timeSynchronized == lastTimeSynchronized &&
      strcmp(stateSnapshot, publishedProvisionState) == 0) {
    return;
  }

  lastWifiConnected = wifiConnected;
  lastInternetConnected = internetConnected;
  lastTimeSynchronized = timeSynchronized;
  havePublishedStatus = true;
  snprintf(publishedProvisionState, sizeof(publishedProvisionState), "%s", stateSnapshot);

  char value[192];
  snprintf(value, sizeof(value),
           "{\"state\":\"%s\",\"wifiConfigured\":%s,\"wifiConnected\":%s,\"internetConnected\":%s,\"timeSynchronized\":%s}",
           stateSnapshot,
           (configSnapshot.wifiSsid[0] && configSnapshot.wifiPassword[0]) ? "true" : "false",
           wifiConnected ? "true" : "false",
           internetConnected ? "true" : "false",
           timeSynchronized ? "true" : "false");
  notifyValue(provisionStatusCharacteristic, value);

  snprintf(value, sizeof(value), "{\"connected\":%s}", wifiConnected ? "true" : "false");
  notifyValue(wifiStatusCharacteristic, value);
  snprintf(value, sizeof(value), "{\"reachable\":%s}", internetConnected ? "true" : "false");
  notifyValue(internetStatusCharacteristic, value);
}
}  // namespace

namespace BleProvisioning {
bool begin(const char *deviceId) {
  if (deviceId == nullptr || deviceId[0] == '\0') return false;

  PreferencesStore::loadConfig(stagedConfig);
  if (stagedConfig.deviceId[0] == '\0') {
    snprintf(stagedConfig.deviceId, sizeof(stagedConfig.deviceId), "%s", deviceId);
  }

  pairingPasskey = esp_random() % 1000000U;
  pairingPinVisible = false;
  NimBLEDevice::init("EnergyMeter");
  NimBLEDevice::setMTU(517);
  NimBLEDevice::setSecurityAuth(true, true, true);  // Bonding, MITM, Secure Connections.
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
  // NimBLE-Arduino invokes onPassKeyDisplay() when this value is its default
  // sentinel; the callback returns our per-boot random passkey and publishes it
  // to the LCD/main loop and Serial at the actual pairing event.
  NimBLEDevice::setSecurityPasskey(123456);
  NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
  NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);

  server = NimBLEDevice::createServer();
  server->setCallbacks(&serverCallbacks);
  NimBLEService *service = server->createService(SERVICE_UUID);

  deviceInfoCharacteristic = service->createCharacteristic(
      DEVICE_INFO_UUID, NIMBLE_PROPERTY::READ);
  wifiConfigCharacteristic = service->createCharacteristic(
      WIFI_CONFIG_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_AUTHEN);
  cloudConfigCharacteristic = service->createCharacteristic(
      CLOUD_CONFIG_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_AUTHEN);
  provisionStatusCharacteristic = service->createCharacteristic(
      PROVISION_STATUS_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY |
                                 NIMBLE_PROPERTY::READ_AUTHEN);
  timeSyncCharacteristic = service->createCharacteristic(
      TIME_SYNC_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_AUTHEN);
  wifiStatusCharacteristic = service->createCharacteristic(
      WIFI_STATUS_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY |
                            NIMBLE_PROPERTY::READ_AUTHEN);
  internetStatusCharacteristic = service->createCharacteristic(
      INTERNET_STATUS_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY |
                                NIMBLE_PROPERTY::READ_AUTHEN);
  commandCharacteristic = service->createCharacteristic(
      COMMAND_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_AUTHEN);
  deviceAuthCharacteristic = service->createCharacteristic(
      DEVICE_AUTH_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_AUTHEN);

  wifiConfigCharacteristic->setCallbacks(&characteristicCallbacks);
  cloudConfigCharacteristic->setCallbacks(&characteristicCallbacks);
  deviceAuthCharacteristic->setCallbacks(&characteristicCallbacks);
  timeSyncCharacteristic->setCallbacks(&characteristicCallbacks);
  commandCharacteristic->setCallbacks(&characteristicCallbacks);

  char deviceInfo[128];
  snprintf(deviceInfo, sizeof(deviceInfo),
           "{\"deviceId\":\"%s\",\"protocolVersion\":2,\"chip\":\"%s\"}",
           stagedConfig.deviceId, ESP.getChipModel());
  deviceInfoCharacteristic->setValue(deviceInfo);
  setProvisionState("ready");
  publishStatus(false, false, RtcClock::isTimeValid());

  NimBLEAdvertising *advertising = NimBLEDevice::getAdvertising();
  advertising->setName("EnergyMeter");
  advertising->addServiceUUID(SERVICE_UUID);
  NimBLEDevice::startAdvertising();

  Serial.println(F("[BLE] Secure provisioning service advertising."));
  Serial.printf("[BLE] Pairing passkey for this boot: %06lu\n",
                static_cast<unsigned long>(pairingPasskey));
  return true;
}

bool getPairingPin(char *buffer, size_t bufferSize) {
  if (buffer == nullptr || bufferSize < 7) return false;
  portENTER_CRITICAL(&pendingMux);
  const bool visible = pairingPinVisible;
  if (visible) {
    snprintf(buffer, bufferSize, "%06lu", static_cast<unsigned long>(pairingPasskey));
  }
  portEXIT_CRITICAL(&pendingMux);
  return visible;
}

bool update() {
  char rawJson[MAX_JSON_LENGTH] = {};
  PendingWrite rawType = PendingWrite::None;
  bool haveRawWrite = false;
  bool restartAdvertising = false;
  bool disconnectUnsecured = false;
  uint16_t disconnectHandle = 0;
  PreferencesStore::DeviceConfig updatedConfig{};
  char timestamp[24] = {};
  char command[24] = {};
  bool hasConfig = false;
  bool hasTime = false;
  bool hasCommand = false;

  portENTER_CRITICAL(&pendingMux);
  if (rawWritePending) {
    memcpy(rawJson, pendingWriteJson, sizeof(rawJson));
    rawType = pendingWriteType;
    pendingWriteJson[0] = '\0';
    pendingWriteType = PendingWrite::None;
    rawWritePending = false;
    haveRawWrite = true;
  }
  if (advertisingRestartPending) {
    advertisingRestartPending = false;
    restartAdvertising = true;
  }
  if (securityDisconnectPending) {
    securityDisconnectPending = false;
    disconnectHandle = securityDisconnectHandle;
    disconnectUnsecured = true;
  }
  if (configPending) {
    updatedConfig = pendingConfig;
    configPending = false;
    hasConfig = true;
  }
  if (timePending) {
    snprintf(timestamp, sizeof(timestamp), "%s", pendingTimestamp);
    timePending = false;
    hasTime = true;
  }
  if (commandPending) {
    snprintf(command, sizeof(command), "%s", pendingCommand);
    commandPending = false;
    hasCommand = true;
  }
  portEXIT_CRITICAL(&pendingMux);

  if (haveRawWrite) processProvisioningWrite(rawType, rawJson);
  if (disconnectUnsecured) {
    Serial.println(F("[BLE] Authenticated encryption failed; disconnecting client."));
    server->disconnect(disconnectHandle);
  }
  if (restartAdvertising) {
    Serial.println(F("[BLE] Client disconnected; advertising restarted."));
    NimBLEDevice::startAdvertising();
  }

  bool configChanged = false;
  if (hasConfig) {
    if (PreferencesStore::saveConfig(updatedConfig)) {
      setStagedConfig(updatedConfig);
      WifiManager::begin(&stagedConfig);
      configChanged = true;
      setProvisionState("saved");
      Serial.println(F("[BLE] Provisioned configuration saved."));
    } else {
      setProvisionState("save_failed");
    }
  }

  if (hasTime) {
    const DateTime dateTime(timestamp);
    if (RtcClock::setDateTime(dateTime)) {
      setProvisionState("time_synced");
    } else {
      setProvisionState("time_sync_failed");
    }
  }

  if (hasCommand) {
    if (strcmp(command, "clearWifi") == 0) {
      PreferencesStore::DeviceConfig updated = getStagedConfig();
      memset(updated.wifiSsid, 0, sizeof(updated.wifiSsid));
      memset(updated.wifiPassword, 0, sizeof(updated.wifiPassword));
      if (PreferencesStore::saveConfig(updated)) {
        setStagedConfig(updated);
        WifiManager::begin(&updated);
        configChanged = true;
        setProvisionState("wifi_cleared");
      } else {
        setProvisionState("save_failed");
      }
    } else if (strcmp(command, "restart") == 0) {
      Serial.println(F("[BLE] Restart command accepted."));
      ESP.restart();
    }
  }

  return configChanged;
}

void updateConnectionStatus(bool wifiConnected, bool internetConnected,
                            bool timeSynchronized) {
  publishStatus(wifiConnected, internetConnected, timeSynchronized);
}
}  // namespace BleProvisioning
