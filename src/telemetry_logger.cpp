#include "telemetry_logger.h"

#include <Arduino.h>
#include <SD.h>

#include "sd_storage.h"

namespace {
constexpr char LOGS_DIR[] = "/logs";
constexpr char QUEUE_DIR[] = "/queue";
constexpr char SYSTEM_DIR[] = "/system";
constexpr char CSV_HEADER[] = "timestamp,voltage,current,power,energy,frequency,power_factor\n";
volatile bool loggingEnabled = true;
}

namespace TelemetryLogger {
bool begin() {
  if (!SdStorage::isInitialized()) {
    Serial.println(F("[LOG] SD unavailable; local telemetry logging is disabled."));
    return false;
  }

  if (!SdStorage::lock(1000)) return false;
  const bool logsReady = SD.exists(LOGS_DIR) || SD.mkdir(LOGS_DIR);
  const bool queueReady = SD.exists(QUEUE_DIR) || SD.mkdir(QUEUE_DIR);
  const bool systemReady = SD.exists(SYSTEM_DIR) || SD.mkdir(SYSTEM_DIR);
  SdStorage::unlock();
  if (!logsReady || !queueReady || !systemReady) {
    Serial.println(F("[LOG] Failed to create required storage directories."));
    return false;
  }
  Serial.println(F("[LOG] /logs, /queue and /system ready."));
  return true;
}

void setEnabled(bool enabled) { loggingEnabled = enabled; }

bool append(const Telemetry &telemetry) {
  if (!loggingEnabled) return true;
  if (!SdStorage::isInitialized() || telemetry.timestamp[0] == '\0') return false;
  if (!SdStorage::lock(1000)) return false;
  if (!loggingEnabled || !SdStorage::isInitialized()) {
    SdStorage::unlock();
    return !loggingEnabled;
  }

  char path[32];
  snprintf(path, sizeof(path), "/logs/%.4s-%.2s-%.2s.csv",
           telemetry.timestamp, telemetry.timestamp + 5, telemetry.timestamp + 8);
  File file = SD.open(path, FILE_APPEND);
  if (!file) {
    SdStorage::unlock();
    Serial.printf("[LOG] Could not open %s for append.\n", path);
    return false;
  }

  if (file.size() == 0 && file.print(CSV_HEADER) != sizeof(CSV_HEADER) - 1) {
    file.close();
    SdStorage::unlock();
    Serial.printf("[LOG] Could not write CSV header to %s.\n", path);
    return false;
  }

  char row[160];
  const int length = snprintf(row, sizeof(row), "%s,%.2f,%.3f,%.2f,%.3f,%.1f,%.2f\n",
                              telemetry.timestamp, telemetry.voltage,
                              telemetry.current, telemetry.power, telemetry.energy,
                              telemetry.frequency, telemetry.powerFactor);
  if (length <= 0 || static_cast<size_t>(length) >= sizeof(row) ||
      file.write(reinterpret_cast<const uint8_t *>(row), static_cast<size_t>(length)) !=
          static_cast<size_t>(length)) {
    file.close();
    SdStorage::unlock();
    Serial.printf("[LOG] Failed to append measurement to %s.\n", path);
    return false;
  }

  file.flush();
  file.close();
  SdStorage::unlock();
  return true;
}
}  // namespace TelemetryLogger
