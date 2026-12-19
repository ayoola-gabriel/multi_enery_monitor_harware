#include "upload_queue.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <SD.h>
#include <stdio.h>
#include <string.h>

#include "sd_storage.h"

namespace {
constexpr char QUEUE_DIR[] = "/queue";
constexpr char ACTIVE_PATH[] = "/queue/.active.tmp";
constexpr char REPAIR_PATH[] = "/queue/.repair.tmp";
// One row per queue file matches the one-row-per-minute upload request.
constexpr size_t MAX_BATCH_RECORDS = 1;
constexpr size_t MAX_LINE_LENGTH = 511;

size_t activeRecordCount = 0;
bool queueReady = false;

bool serializeRecord(const Telemetry &record, char *buffer, size_t capacity,
                     size_t &length) {
  JsonDocument document;
  JsonObject row = document.to<JsonObject>();
  row["id"] = record.recordId;
  row["device_id"] = record.deviceId;
  row["timestamp"] = record.timestamp;
  row["voltage"] = record.voltage;
  row["current"] = record.current;
  row["power"] = record.power;
  row["energy"] = record.energy;
  row["frequency"] = record.frequency;
  row["power_factor"] = record.powerFactor;
  length = serializeJson(document, buffer, capacity);
  return length > 0 && length < capacity;
}

bool parseRecord(const char *line, Telemetry &record) {
  JsonDocument document;
  if (deserializeJson(document, line) != DeserializationError::Ok ||
      !document.is<JsonObject>()) return false;
  const JsonVariant voltage = document["voltage"];
  const JsonVariant current = document["current"];
  const JsonVariant power = document["power"];
  const JsonVariant energy = document["energy"];
  const JsonVariant frequency = document["frequency"];
  const JsonVariant powerFactor = document["power_factor"];
  const auto isNumber = [](JsonVariant value) {
    return value.is<float>() || value.is<int32_t>() || value.is<uint32_t>();
  };
  const char *id = document["id"] | "";
  const char *deviceId = document["device_id"] | "";
  const char *timestamp = document["timestamp"] | "";
  if (id[0] == '\0' || deviceId[0] == '\0' || strlen(timestamp) != 19 ||
      strlen(id) >= sizeof(record.recordId) ||
      strlen(deviceId) >= sizeof(record.deviceId) ||
      strlen(timestamp) >= sizeof(record.timestamp) ||
      !isNumber(voltage) || !isNumber(current) || !isNumber(power) ||
      !isNumber(energy) || !isNumber(frequency) || !isNumber(powerFactor)) return false;

  snprintf(record.recordId, sizeof(record.recordId), "%s", id);
  snprintf(record.deviceId, sizeof(record.deviceId), "%s", deviceId);
  snprintf(record.timestamp, sizeof(record.timestamp), "%s", timestamp);
  record.voltage = document["voltage"].as<float>();
  record.current = document["current"].as<float>();
  record.power = document["power"].as<float>();
  record.energy = document["energy"].as<float>();
  record.frequency = document["frequency"].as<float>();
  record.powerFactor = document["power_factor"].as<float>();
  return true;
}

bool readLine(File &file, char *line, size_t capacity) {
  if (!file.available()) return false;
  const size_t length = file.readBytesUntil('\n', line, capacity - 1);
  if (length == 0 || length >= capacity - 1) return false;
  line[length] = '\0';
  return true;
}

bool makeBatchPath(const Telemetry &first, char *path, size_t capacity) {
  if (strlen(first.timestamp) != 19 || first.recordId[0] == '\0') return false;
  char dateDirectory[32];
  const int dateLength = snprintf(dateDirectory, sizeof(dateDirectory),
                                  "%s/%.4s%.2s%.2s", QUEUE_DIR,
                                  first.timestamp, first.timestamp + 5,
                                  first.timestamp + 8);
  if (dateLength <= 0 || static_cast<size_t>(dateLength) >= sizeof(dateDirectory)) return false;
  if (!SD.exists(dateDirectory) && !SD.mkdir(dateDirectory)) return false;

  char hourDirectory[40];
  const int hourLength = snprintf(hourDirectory, sizeof(hourDirectory), "%s/%.2s",
                                  dateDirectory, first.timestamp + 11);
  if (hourLength <= 0 || static_cast<size_t>(hourLength) >= sizeof(hourDirectory)) return false;
  if (!SD.exists(hourDirectory) && !SD.mkdir(hourDirectory)) return false;

  char base[64];
  const int length = snprintf(base, sizeof(base), "B_%.2s%.2s%.2s_%s.jsonl",
                             first.timestamp + 14, first.timestamp + 17,
                             first.timestamp + 11, first.recordId);
  if (length <= 0 || static_cast<size_t>(length) >= sizeof(base)) return false;
  const int fullLength = snprintf(path, capacity, "%s/%s", hourDirectory, base);
  return fullLength > 0 && static_cast<size_t>(fullLength) < capacity;
}

bool onlyDigits(const char *text, size_t expectedLength) {
  if (strlen(text) != expectedLength) return false;
  for (size_t i = 0; i < expectedLength; ++i) {
    if (text[i] < '0' || text[i] > '9') return false;
  }
  return true;
}

bool smallestChildDirectory(const char *parent, size_t nameLength,
                            char *smallest, size_t smallestCapacity) {
  smallest[0] = '\0';
  File directory = SD.open(parent);
  if (!directory || !directory.isDirectory()) {
    if (directory) directory.close();
    return false;
  }
  File entry = directory.openNextFile();
  while (entry) {
    if (entry.isDirectory()) {
      const char *name = entry.name();
      const char *base = strrchr(name, '/');
      base = base == nullptr ? name : base + 1;
      if (onlyDigits(base, nameLength) &&
          (smallest[0] == '\0' || strcmp(base, smallest) < 0)) {
        snprintf(smallest, smallestCapacity, "%s", base);
      }
    }
    entry.close();
    entry = directory.openNextFile();
  }
  directory.close();
  return smallest[0] != '\0';
}

bool smallestBatchFile(const char *directoryPath, char *smallest,
                       size_t smallestCapacity) {
  smallest[0] = '\0';
  File directory = SD.open(directoryPath);
  if (!directory || !directory.isDirectory()) {
    if (directory) directory.close();
    return false;
  }
  File entry = directory.openNextFile();
  while (entry) {
    if (!entry.isDirectory()) {
      const char *name = entry.name();
      const char *base = strrchr(name, '/');
      base = base == nullptr ? name : base + 1;
      if (strncmp(base, "B_", 2) == 0 && strstr(base, ".jsonl") != nullptr &&
          (smallest[0] == '\0' || strcmp(base, smallest) < 0)) {
        snprintf(smallest, smallestCapacity, "%s", base);
      }
    }
    entry.close();
    entry = directory.openNextFile();
  }
  directory.close();
  return smallest[0] != '\0';
}

bool removeDirectoryIfEmpty(const char *path) {
  File directory = SD.open(path);
  if (!directory || !directory.isDirectory()) {
    if (directory) directory.close();
    return false;
  }
  File entry = directory.openNextFile();
  const bool empty = !entry;
  if (entry) entry.close();
  directory.close();
  return empty && SD.rmdir(path);
}

bool sealCurrentLocked() {
  if (!SD.exists(ACTIVE_PATH)) {
    activeRecordCount = 0;
    return true;
  }
  File file = SD.open(ACTIVE_PATH, FILE_READ);
  if (!file) return false;
  if (file.size() == 0) {
    file.close();
    const bool removed = SD.remove(ACTIVE_PATH);
    activeRecordCount = 0;
    return removed;
  }

  char line[MAX_LINE_LENGTH + 1] = {};
  Telemetry first{};
  if (!readLine(file, line, sizeof(line)) || !parseRecord(line, first)) {
    file.close();
    Serial.println(F("[QUEUE] Active journal is unreadable; leaving it on SD."));
    return false;
  }
  file.close();

  char destination[128];
  if (!makeBatchPath(first, destination, sizeof(destination))) return false;
  if (SD.exists(destination)) {
    // Record IDs are expected to be unique. Do not overwrite an existing batch.
    Serial.println(F("[QUEUE] Batch filename collision; active journal retained."));
    return false;
  }
  if (!SD.rename(ACTIVE_PATH, destination)) {
    Serial.println(F("[QUEUE] Could not atomically seal active batch."));
    return false;
  }
  Serial.printf("[QUEUE] Sealed %u records as %s.\n",
                static_cast<unsigned>(activeRecordCount), destination);
  activeRecordCount = 0;
  return true;
}

bool countActiveLocked(size_t &count) {
  count = 0;
  if (!SD.exists(ACTIVE_PATH)) return true;
  File file = SD.open(ACTIVE_PATH, FILE_READ);
  if (!file) return false;
  char line[MAX_LINE_LENGTH + 1] = {};
  while (file.available()) {
    Telemetry record{};
    if (!readLine(file, line, sizeof(line)) || !parseRecord(line, record)) {
      file.close();
      Serial.println(F("[QUEUE] Active journal contains an invalid record; preserving it."));
      return false;
    }
    ++count;
    if (count > MAX_BATCH_RECORDS) {
      file.close();
      Serial.println(F("[QUEUE] Active journal exceeds batch limit; preserving it."));
      return false;
    }
  }
  file.close();
  return true;
}

bool recoverInterruptedRenameLocked() {
  // If power failed between the two rename steps of a tail repair, prefer the
  // fully written repair file; otherwise restore the untouched journal.
  if (!SD.exists(ACTIVE_PATH)) {
    if (SD.exists(REPAIR_PATH)) {
      if (!SD.rename(REPAIR_PATH, ACTIVE_PATH)) return false;
    } else {
      File directory = SD.open(QUEUE_DIR);
      if (directory) {
        File entry = directory.openNextFile();
        while (entry) {
          const char *name = entry.name();
          const char *base = strrchr(name, '/');
          base = base == nullptr ? name : base + 1;
          if (strncmp(base, "C_", 2) == 0 && strstr(base, ".bak") != nullptr) {
            char backup[128];
            snprintf(backup, sizeof(backup), "%s/%s", QUEUE_DIR, base);
            entry.close();
            directory.close();
            if (!SD.rename(backup, ACTIVE_PATH)) return false;
            break;
          }
          entry.close();
          entry = directory.openNextFile();
        }
        if (entry) entry.close();
        directory.close();
      }
    }
  } else if (SD.exists(REPAIR_PATH)) {
    SD.remove(REPAIR_PATH);
  }
  return true;
}

bool repairActiveTailLocked(size_t &validCount) {
  validCount = 0;
  File source = SD.open(ACTIVE_PATH, FILE_READ);
  if (!source) return false;
  if (SD.exists(REPAIR_PATH)) SD.remove(REPAIR_PATH);
  File repaired = SD.open(REPAIR_PATH, FILE_WRITE);
  if (!repaired) {
    source.close();
    return false;
  }

  char line[MAX_LINE_LENGTH + 1] = {};
  bool invalidTail = false;
  while (source.available()) {
    Telemetry record{};
    if (!readLine(source, line, sizeof(line)) || !parseRecord(line, record)) {
      invalidTail = true;
      break;
    }
    const size_t length = strlen(line);
    if (repaired.write(reinterpret_cast<const uint8_t *>(line), length) != length ||
        repaired.write(static_cast<uint8_t>('\n')) != 1) {
      source.close();
      repaired.close();
      SD.remove(REPAIR_PATH);
      return false;
    }
    ++validCount;
  }
  source.close();
  repaired.flush();
  repaired.close();
  if (!invalidTail) {
    SD.remove(REPAIR_PATH);
    return true;
  }

  char backup[128] = {};
  bool backupPathFound = false;
  for (uint8_t suffix = 0; suffix < 10; ++suffix) {
    snprintf(backup, sizeof(backup), "%s/C_%08lX_%u.bak", QUEUE_DIR,
             static_cast<unsigned long>(millis()), static_cast<unsigned>(suffix));
    if (!SD.exists(backup)) {
      backupPathFound = true;
      break;
    }
  }
  if (!backupPathFound || !SD.rename(ACTIVE_PATH, backup)) {
    SD.remove(REPAIR_PATH);
    return false;
  }
  if (!SD.rename(REPAIR_PATH, ACTIVE_PATH)) {
    SD.rename(backup, ACTIVE_PATH);
    return false;
  }
  Serial.println(F("[QUEUE] Recovered complete journal rows; damaged tail preserved as .bak."));
  return true;
}
}  // namespace

namespace UploadQueue {
bool begin() {
  if (!SdStorage::isInitialized() || !SdStorage::lock(1000)) {
    Serial.println(F("[QUEUE] SD unavailable; durable upload queue disabled."));
    return false;
  }
  const bool directoryReady = SD.exists(QUEUE_DIR) || SD.mkdir(QUEUE_DIR);
  bool recovered = directoryReady && recoverInterruptedRenameLocked();
  if (recovered) {
    recovered = countActiveLocked(activeRecordCount);
    if (!recovered) {
      recovered = repairActiveTailLocked(activeRecordCount);
    }
  }
  if (recovered && activeRecordCount > 0) {
    recovered = sealCurrentLocked();
  }
  if (recovered) queueReady = true;
  SdStorage::unlock();
  Serial.println(recovered ? F("[QUEUE] SD upload queue ready; pending batches recovered.")
                           : F("[QUEUE] Queue recovery failed; active data preserved."));
  return recovered;
}

bool append(const Telemetry &record) {
  if (!queueReady || !SdStorage::isInitialized() || record.recordId[0] == '\0') return false;
  char line[MAX_LINE_LENGTH + 1];
  size_t length = 0;
  if (!serializeRecord(record, line, sizeof(line), length)) return false;
  if (!SdStorage::lock(1000)) return false;

  if (activeRecordCount >= MAX_BATCH_RECORDS && !sealCurrentLocked()) {
    SdStorage::unlock();
    return false;
  }
  File file = SD.open(ACTIVE_PATH, FILE_APPEND);
  if (!file) {
    SdStorage::unlock();
    Serial.println(F("[QUEUE] Could not open active queue journal."));
    return false;
  }
  const size_t bytesWritten = file.write(reinterpret_cast<const uint8_t *>(line), length);
  const size_t newlineWritten = file.write(static_cast<uint8_t>('\n'));
  file.flush();
  file.close();
  const bool saved = bytesWritten == length && newlineWritten == 1;
  if (saved) {
    ++activeRecordCount;
    if (activeRecordCount >= MAX_BATCH_RECORDS) sealCurrentLocked();
  }
  SdStorage::unlock();
  if (!saved) Serial.println(F("[QUEUE] Failed to persist telemetry; CSV remains on SD."));
  return saved;
}

bool sealCurrent() {
  if (!queueReady || !SdStorage::isInitialized() || !SdStorage::lock(1000)) return false;
  const bool result = sealCurrentLocked();
  SdStorage::unlock();
  return result;
}

bool oldestFile(char *path, size_t pathCapacity) {
  if (!queueReady || !SdStorage::isInitialized() || path == nullptr ||
      pathCapacity == 0 || !SdStorage::lock(1000)) return false;
  path[0] = '\0';
  bool found = false;
  // Queue batches are sharded by day and hour so a long outage does not leave
  // tens of thousands of entries in one directory scan.
  for (;;) {
    char dateName[16] = {};
    if (!smallestChildDirectory(QUEUE_DIR, 8, dateName, sizeof(dateName))) break;
    char datePath[40];
    snprintf(datePath, sizeof(datePath), "%s/%s", QUEUE_DIR, dateName);
    char hourName[8] = {};
    if (!smallestChildDirectory(datePath, 2, hourName, sizeof(hourName))) {
      removeDirectoryIfEmpty(datePath);
      continue;
    }
    char hourPath[48];
    snprintf(hourPath, sizeof(hourPath), "%s/%s", datePath, hourName);
    char batchName[80] = {};
    if (!smallestBatchFile(hourPath, batchName, sizeof(batchName))) {
      removeDirectoryIfEmpty(hourPath);
      removeDirectoryIfEmpty(datePath);
      continue;
    }
    const int length = snprintf(path, pathCapacity, "%s/%s", hourPath, batchName);
    found = length > 0 && static_cast<size_t>(length) < pathCapacity;
    break;
  }
  SdStorage::unlock();
  return found;
}

bool loadBatch(const char *path, Telemetry *records, size_t capacity,
               size_t &count) {
  count = 0;
  if (!queueReady || !SdStorage::isInitialized() || path == nullptr ||
      records == nullptr || capacity == 0 || !SdStorage::lock(1000)) return false;
  File file = SD.open(path, FILE_READ);
  if (!file) {
    SdStorage::unlock();
    return false;
  }
  char line[MAX_LINE_LENGTH + 1] = {};
  bool valid = true;
  const char *failure = nullptr;
  size_t failedLine = 0;
  while (file.available()) {
    if (count >= capacity) {
      failure = "record count exceeds test batch limit";
      failedLine = count + 1;
      valid = false;
      break;
    }
    if (!readLine(file, line, sizeof(line))) {
      failure = "could not read complete line";
      failedLine = count + 1;
      valid = false;
      break;
    }
    if (!parseRecord(line, records[count])) {
      failure = "invalid telemetry JSON or fields";
      failedLine = count + 1;
      valid = false;
      break;
    }
    ++count;
  }
  file.close();
  SdStorage::unlock();
  if (!valid || count == 0) {
    Serial.printf("[QUEUE] Batch unreadable: %s, line %u (%s); preserving file.\n",
                  path, static_cast<unsigned>(failedLine),
                  failure == nullptr ? "empty batch" : failure);
    return false;
  }
  return true;
}

bool acknowledge(const char *path) {
  if (!queueReady || !SdStorage::isInitialized() || path == nullptr ||
      strncmp(path, "/queue/", 7) != 0 || !SdStorage::lock(1000)) return false;
  const char *baseName = strrchr(path, '/');
  if (baseName == nullptr || strncmp(baseName + 1, "B_", 2) != 0 ||
      strstr(baseName + 1, ".jsonl") == nullptr) {
    SdStorage::unlock();
    return false;
  }
  const bool removed = SD.remove(path);
  if (removed) {
    char parent[128];
    snprintf(parent, sizeof(parent), "%s", path);
    char *separator = strrchr(parent, '/');
    if (separator != nullptr) {
      *separator = '\0';
      removeDirectoryIfEmpty(parent);
      separator = strrchr(parent, '/');
      if (separator != nullptr) {
        *separator = '\0';
        removeDirectoryIfEmpty(parent);
      }
    }
  }
  SdStorage::unlock();
  if (!removed) Serial.println(F("[QUEUE] Uploaded batch could not be removed; it will retry idempotently."));
  return removed;
}
}  // namespace UploadQueue
