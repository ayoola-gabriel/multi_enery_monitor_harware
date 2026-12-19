#include "measurement_task.h"

#include <Arduino.h>
#include <esp_system.h>
#include <string.h>

#include "rtc_clock.h"
#include "telemetry.h"
#include "telemetry_logger.h"

namespace {
constexpr uint32_t DEFAULT_INTERVAL_MS = 1000;
constexpr uint32_t SD_ERROR_REPORT_INTERVAL_MS = 10000;
TaskHandle_t measurementHandle = nullptr;
QueueHandle_t sampleQueue = nullptr;
uint32_t measurementIntervalMs = DEFAULT_INTERVAL_MS;
char configuredDeviceId[33] = {};
portMUX_TYPE deviceIdMux = portMUX_INITIALIZER_UNLOCKED;
void measurementLoop(void *) {
  TickType_t wakeAt = xTaskGetTickCount();
  uint32_t lastSdErrorAt = 0;
  bool sdErrorReported = false;
  for (;;) {
    MeasurementTask::Sample sample{};
    PzemMeter::Reading reading{};
    if (PzemMeter::read(reading)) {
      sample.valid = true;
      sample.reading = reading;
      sample.timestampValid = RtcClock::getIso8601(sample.timestamp,
                                                    sizeof(sample.timestamp));
      if (sample.timestampValid) {
        Telemetry telemetry{};
        char deviceId[sizeof(configuredDeviceId)];
        portENTER_CRITICAL(&deviceIdMux);
        memcpy(deviceId, configuredDeviceId, sizeof(deviceId));
        portEXIT_CRITICAL(&deviceIdMux);
        snprintf(telemetry.timestamp, sizeof(telemetry.timestamp), "%s", sample.timestamp);
        const uint64_t hardwareId = ESP.getEfuseMac();
        snprintf(telemetry.recordId, sizeof(telemetry.recordId), "%012llX-%08lX",
                 static_cast<unsigned long long>(hardwareId),
                 static_cast<unsigned long>(esp_random()));
        if (deviceId[0] != '\0') {
          snprintf(telemetry.deviceId, sizeof(telemetry.deviceId), "%s", deviceId);
        } else {
          snprintf(telemetry.deviceId, sizeof(telemetry.deviceId), "%012llX",
                   static_cast<unsigned long long>(hardwareId));
        }
        telemetry.voltage = reading.voltage;
        telemetry.current = reading.current;
        telemetry.power = reading.power;
        telemetry.energy = reading.energy;
        telemetry.frequency = reading.frequency;
        telemetry.powerFactor = reading.powerFactor;
        sample.telemetry = telemetry;
        if (!TelemetryLogger::append(telemetry)) {
          const uint32_t now = millis();
          if (!sdErrorReported || now - lastSdErrorAt >= SD_ERROR_REPORT_INTERVAL_MS) {
            Serial.println(F("[LOG] SD logging unavailable; measurement was not stored."));
            lastSdErrorAt = now;
            sdErrorReported = true;
          }
        } else {
          sdErrorReported = false;
        }
      } else {
        Serial.printf("[MEASURE] time=UNSYNCED voltage=%.1f V current=%.3f A power=%.1f W energy=%.3f kWh frequency=%.1f Hz power_factor=%.2f\n",
                      reading.voltage, reading.current, reading.power,
                      reading.energy, reading.frequency, reading.powerFactor);
      }
    }

    if (sampleQueue != nullptr) xQueueOverwrite(sampleQueue, &sample);
    vTaskDelayUntil(&wakeAt, pdMS_TO_TICKS(measurementIntervalMs));
  }
}
}  // namespace

namespace MeasurementTask {
bool begin(const PreferencesStore::DeviceConfig *config) {
  if (measurementHandle != nullptr) return true;
  if (config != nullptr) {
    setDeviceId(config->deviceId);
    if (config->measurementIntervalMs != 0) measurementIntervalMs = config->measurementIntervalMs;
  }
  sampleQueue = xQueueCreate(1, sizeof(Sample));
  if (sampleQueue == nullptr) {
    Serial.println(F("[MEASURE] Could not create sample mailbox."));
    return false;
  }
  // This task performs PZEM reads and CSV writes. Cloud queueing stays in loop().
  if (xTaskCreate(measurementLoop, "measurement", 10240, nullptr, 2,
                  &measurementHandle) != pdPASS) {
    measurementHandle = nullptr;
    Serial.println(F("[MEASURE] Could not start measurement task."));
    return false;
  }
  Serial.printf("[MEASURE] Dedicated measurement and SD logging task started (%lu ms).\n",
                static_cast<unsigned long>(measurementIntervalMs));
  return true;
}

void setInterval(uint32_t intervalMs) {
  if (intervalMs != 0) measurementIntervalMs = intervalMs;
}

void setDeviceId(const char *deviceId) {
  if (deviceId == nullptr) return;
  portENTER_CRITICAL(&deviceIdMux);
  snprintf(configuredDeviceId, sizeof(configuredDeviceId), "%s", deviceId);
  portEXIT_CRITICAL(&deviceIdMux);
}

bool takeLatest(Sample &sample) {
  return sampleQueue != nullptr && xQueueReceive(sampleQueue, &sample, 0) == pdTRUE;
}
}  // namespace MeasurementTask
