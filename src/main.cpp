#include <Arduino.h>
#include <esp_system.h>
#include <time.h>

#include "lcd_display.h"
#include "memory_debug.h"
#include "ble_provisioning.h"
#include "factory_reset.h"
#include "factory_reset_button.h"
#include "measurement_task.h"
#include "pins.h"
#include "preferences_store.h"
#include "pzem_meter.h"
#include "rtc_clock.h"
#include "sd_storage.h"
#include "status_led.h"
#include "supabase_client.h"
#include "telemetry_logger.h"
#include "upload_queue.h"
#include "wifi_manager.h"

namespace {
constexpr uint32_t DEFAULT_MEASUREMENT_INTERVAL_MS = 1000;
constexpr uint32_t CLOUD_RECORD_INTERVAL_MS = 60000;
constexpr uint32_t MEMORY_REPORT_INTERVAL_MS = 30000;
constexpr uint32_t NTP_RETRY_INTERVAL_MS = 5000;
constexpr uint32_t NTP_RESYNC_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL;
constexpr uint32_t SD_SPACE_REFRESH_INTERVAL_MS = 10000;
constexpr uint64_t LOW_SD_SPACE_BYTES = 100ULL * 1024ULL * 1024ULL;
uint32_t lastMemoryReportAt = 0;
uint32_t nextNtpCheckAt = 0;
uint32_t nextSdSpaceCheckAt = 0;
uint32_t sdFreeMegabytes = 0;
bool sdSpaceAvailable = false;
bool lowSdSpaceState = false;
bool ntpConfigured = false;
PreferencesStore::DeviceConfig deviceConfig{};
bool hasStoredConfig = false;
uint32_t nextCloudRecordAt = 0;
PzemMeter::Reading latestReading{};
Telemetry latestTelemetry{};
bool hasValidMeasurement = false;
bool hasLatestTelemetry = false;
bool queueWarningPrinted = false;
char latestTimestamp[24] = {};
bool internetStateKnown = false;
bool lastInternetAvailable = false;

void updateNtpTime(bool internetAvailable) {
  if (!internetAvailable) return;
  if (!ntpConfigured) {
    configTime(0, 0, "pool.ntp.org", "time.nist.gov", "time.google.com");
    ntpConfigured = true;
    nextNtpCheckAt = millis();
    Serial.println(F("[NTP] UTC synchronization requested."));
  }

  const uint32_t nowMs = millis();
  if (static_cast<int32_t>(nowMs - nextNtpCheckAt) < 0) return;
  const time_t ntpNow = time(nullptr);
  if (ntpNow < 1704067200) {
    nextNtpCheckAt = nowMs + NTP_RETRY_INTERVAL_MS;
    return;
  }

  RtcClock::correctFromUnix(static_cast<uint32_t>(ntpNow), 2);
  nextNtpCheckAt = nowMs + NTP_RESYNC_INTERVAL_MS;
}
}  // namespace

void setup() {
  Serial.begin(115200);

  // Keep the SD ground switch OFF during early boot. The storage module then
  // runs the existing tested power-cycle and mount recovery sequence.
  pinMode(Pins::SdGroundSwitch, OUTPUT);
  digitalWrite(Pins::SdGroundSwitch, LOW);

  pinMode(Pins::powerLED, OUTPUT);
  digitalWrite(Pins::powerLED, HIGH);

  if (!SdStorage::initialize()) {
    Serial.println(F("[STORAGE] SD initialization unavailable; continuing without SD."));
  }

  PreferencesStore::begin();
  hasStoredConfig = PreferencesStore::loadConfig(deviceConfig);
  if (!hasStoredConfig) {
    const uint64_t hardwareId = ESP.getEfuseMac();
    snprintf(deviceConfig.deviceId, sizeof(deviceConfig.deviceId), "%012llX",
             static_cast<unsigned long long>(hardwareId));
    deviceConfig.measurementIntervalMs = DEFAULT_MEASUREMENT_INTERVAL_MS;
    deviceConfig.uploadIntervalMs = 60000;
    hasStoredConfig = PreferencesStore::saveConfig(deviceConfig);
  }
  WifiManager::begin(hasStoredConfig ? &deviceConfig : nullptr);
  if (hasStoredConfig) {
    BleProvisioning::begin(deviceConfig.deviceId);
  } else {
    Serial.println(F("[BLE] Provisioning unavailable: device configuration could not be initialized."));
  }

  RtcClock::begin();

  PzemMeter::begin();
  TelemetryLogger::begin();
  UploadQueue::begin();
  StatusLed::begin();
  LcdDisplay::begin();
  LcdDisplay::print("Energy Monitor", "Initializing...");
  FactoryResetButton::begin();
  SupabaseClient::begin(hasStoredConfig ? &deviceConfig : nullptr);
  if (!MeasurementTask::begin(hasStoredConfig ? &deviceConfig : nullptr)) {
    Serial.println(F("[MEASURE] Critical: measurement task did not start."));
  }
  nextCloudRecordAt = millis() + CLOUD_RECORD_INTERVAL_MS;
}

void loop() {
  const uint32_t now = millis();
  FactoryResetButton::update();
  if (FactoryResetButton::takeFactoryReset()) {
    FactoryReset::execute();
  }
  if (FactoryResetButton::takePress()) {
    StatusLed::onButtonPress();
  }
  if (FactoryResetButton::takeShortPress()) {
    LcdDisplay::nextPage();
  }
  if (FactoryResetButton::isHeld()) {
    const uint32_t heldMs = FactoryResetButton::heldMilliseconds();
    const uint8_t secondsRemaining = static_cast<uint8_t>(
        (10000UL - heldMs + 999UL) / 1000UL);
    LcdDisplay::showResetHold(secondsRemaining);
  }

  if (static_cast<int32_t>(now - nextSdSpaceCheckAt) >= 0) {
    nextSdSpaceCheckAt = now + SD_SPACE_REFRESH_INTERVAL_MS;
    uint64_t freeBytes = 0;
    sdSpaceAvailable = SdStorage::getFreeBytes(freeBytes);
    if (sdSpaceAvailable) {
      sdFreeMegabytes = static_cast<uint32_t>(freeBytes / (1024ULL * 1024ULL));
    }
    const bool lowSpace = sdSpaceAvailable && freeBytes < LOW_SD_SPACE_BYTES;
    StatusLed::setLowStorageWarning(lowSpace);
    if (lowSpace != lowSdSpaceState) {
      Serial.printf("[STORAGE] SD free space %s 100 MB threshold (%lu MB available).\n",
                    lowSpace ? "below" : "above",
                    static_cast<unsigned long>(sdFreeMegabytes));
      lowSdSpaceState = lowSpace;
    }
  }

  // if (now - lastMemoryReportAt >= MEMORY_REPORT_INTERVAL_MS) {
  //   lastMemoryReportAt = now;
  //   MemoryDebug::report();
  // }
  WifiManager::update();
  WifiManager::updateInternetCheck();
  
  if (BleProvisioning::update()) {
    hasStoredConfig = PreferencesStore::loadConfig(deviceConfig);
    if (hasStoredConfig) {
      MeasurementTask::setInterval(deviceConfig.measurementIntervalMs);
      MeasurementTask::setDeviceId(deviceConfig.deviceId);
      SupabaseClient::updateConfig(deviceConfig);
    }
  }

  MeasurementTask::Sample sample{};
  if (MeasurementTask::takeLatest(sample)) {
    hasValidMeasurement = sample.valid;
    hasLatestTelemetry = sample.valid && sample.timestampValid;
    if (sample.valid) {
      latestReading = sample.reading;
      StatusLed::onEnergy(sample.reading.energy);
      snprintf(latestTimestamp, sizeof(latestTimestamp), "%s",
               sample.timestampValid ? sample.timestamp : "");
      if (hasLatestTelemetry) latestTelemetry = sample.telemetry;
    }
  }

  if (static_cast<int32_t>(now - nextCloudRecordAt) >= 0) {
    if (hasLatestTelemetry && UploadQueue::append(latestTelemetry)) {
      queueWarningPrinted = false;
      Serial.printf("[QUEUE] Scheduled one telemetry row for %s.\n",
                    latestTelemetry.timestamp);
      SupabaseClient::requestSync();
      nextCloudRecordAt = now + CLOUD_RECORD_INTERVAL_MS;
    } else {
      if (hasLatestTelemetry && !queueWarningPrinted) {
        Serial.println(F("[QUEUE] Could not store minute telemetry row; retrying shortly."));
        queueWarningPrinted = true;
      }
      nextCloudRecordAt = now + 1000;
    }
  }

  SupabaseClient::update();
  uint32_t successfulSync = 0;
  if (SupabaseClient::takeSuccessfulSync(successfulSync)) {
    PreferencesStore::setLastSuccessfulSync(successfulSync);
  }
  const bool internetAvailable = WifiManager::internetAvailable();
  updateNtpTime(internetAvailable);
  if (!internetStateKnown || internetAvailable != lastInternetAvailable) {
    if (internetAvailable) {
      Serial.println(F("[NET] Internet connectivity confirmed."));
    } else if (internetStateKnown) {
      Serial.println(F("[NET] Internet connectivity lost."));
    }
    lastInternetAvailable = internetAvailable;
    internetStateKnown = true;
  }

  StatusLed::update();

  BleProvisioning::updateConnectionStatus(WifiManager::isConnected(),
                                          internetAvailable,
                                          RtcClock::isTimeValid());

  char pairingPin[7] = {};
  if (BleProvisioning::getPairingPin(pairingPin, sizeof(pairingPin))) {
    LcdDisplay::showPairingPin(pairingPin);
  } else {
    LcdDisplay::clearPairingPin();
  }
  
  LcdDisplay::update(hasValidMeasurement ? &latestReading : nullptr,
                     latestTimestamp[0] != '\0' ? latestTimestamp : nullptr,
                     WifiManager::isConnected(), internetAvailable,
                     sdFreeMegabytes, sdSpaceAvailable);
}
