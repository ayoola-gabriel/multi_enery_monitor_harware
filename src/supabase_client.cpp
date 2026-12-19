#include "supabase_client.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <RTClib.h>
#include <stdarg.h>
#include <time.h>
#include <stdio.h>
#include <string.h>

#include "supabase_root_ca.h"
#include "upload_queue.h"
#include "wifi_manager.h"

namespace {
// Simplified upload mode: one telemetry row per HTTP request.
constexpr size_t BATCH_LIMIT = 1;
constexpr size_t PAYLOAD_CAPACITY = 6144;
constexpr uint32_t UPLOAD_INTERVAL_MS = 60000;
constexpr uint32_t RETRY_INTERVAL_MS = 60000;
constexpr uint32_t DRAIN_INTERVAL_MS = 60000;
constexpr uint32_t HTTP_TIMEOUT_MS = 20000;
constexpr char FUNCTION_NAME[] = "telemetry-ingest";

PreferencesStore::DeviceConfig uploadConfig{};
uint32_t nextSyncAt = 0;
uint32_t nextBatchAttemptAt = 0;
uint32_t successfulSyncAt = 0;
bool syncPending = false;
bool drainingQueue = false;
bool cloudStarted = false;
// Keep the large working buffers out of the FreeRTOS task stack. They are
// private to the single upload worker and remain valid throughout HTTP POST.
Telemetry uploadBatchBuffer[BATCH_LIMIT]{};
char uploadPayload[PAYLOAD_CAPACITY]{};

bool parseIsoTimestamp(const char *text, uint32_t &unixTime) {
  int year, month, day, hour, minute, second;
  if (sscanf(text, "%4d-%2d-%2dT%2d:%2d:%2d",
             &year, &month, &day, &hour, &minute, &second) != 6) return false;
  if (year < 2020 || month < 1 || month > 12 || day < 1 || day > 31 ||
      hour > 23 || minute > 59 || second > 59) return false;
  unixTime = DateTime(year, month, day, hour, minute, second).unixtime();
  return true;
}

bool appendPayload(char *&cursor, size_t &remaining, const char *format, ...) {
  va_list args;
  va_start(args, format);
  const int written = vsnprintf(cursor, remaining, format, args);
  va_end(args);
  if (written < 0 || static_cast<size_t>(written) >= remaining) return false;
  cursor += written;
  remaining -= static_cast<size_t>(written);
  return true;
}

bool appendJsonString(char *&cursor, size_t &remaining, const char *value) {
  if (!appendPayload(cursor, remaining, "\"")) return false;
  for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p) {
    if (*p == '"' || *p == '\\') {
      if (!appendPayload(cursor, remaining, "\\%c", *p)) return false;
    } else if (*p < 0x20) {
      if (!appendPayload(cursor, remaining, "\\u%04x", *p)) return false;
    } else if (!appendPayload(cursor, remaining, "%c", *p)) {
      return false;
    }
  }
  return appendPayload(cursor, remaining, "\"");
}

bool appendJsonNumber(char *&cursor, size_t &remaining, float value) {
  return appendPayload(cursor, remaining, "%.3f", static_cast<double>(value));
}

bool serializeBatch(const Telemetry *batch, size_t count, size_t &payloadSize) {
  if (count != 1) return false;
  char *cursor = uploadPayload;
  size_t remaining = sizeof(uploadPayload);
  const Telemetry &record = batch[0];
  if (!appendPayload(cursor, remaining, "{\"id\":" ) ||
      !appendJsonString(cursor, remaining, record.recordId) ||
      !appendPayload(cursor, remaining, ",\"device_id\":" ) ||
      !appendJsonString(cursor, remaining, record.deviceId) ||
      !appendPayload(cursor, remaining, ",\"timestamp\":" ) ||
      !appendJsonString(cursor, remaining, record.timestamp) ||
      !appendPayload(cursor, remaining, ",\"voltage\":" ) || !appendJsonNumber(cursor, remaining, record.voltage) ||
      !appendPayload(cursor, remaining, ",\"current\":" ) || !appendJsonNumber(cursor, remaining, record.current) ||
      !appendPayload(cursor, remaining, ",\"power\":" ) || !appendJsonNumber(cursor, remaining, record.power) ||
      !appendPayload(cursor, remaining, ",\"energy\":" ) || !appendJsonNumber(cursor, remaining, record.energy) ||
      !appendPayload(cursor, remaining, ",\"frequency\":" ) || !appendJsonNumber(cursor, remaining, record.frequency) ||
      !appendPayload(cursor, remaining, ",\"power_factor\":" ) || !appendJsonNumber(cursor, remaining, record.powerFactor) ||
      !appendPayload(cursor, remaining, "}")) {
    Serial.println(F("[CLOUD] Record serialization failed; retaining queue file."));
    return false;
  }
  payloadSize = static_cast<size_t>(cursor - uploadPayload);
  return true;
}

bool uploadBatch(const PreferencesStore::DeviceConfig &config,
                 const Telemetry *batch, size_t count) {
  if (count == 0 || WiFi.status() != WL_CONNECTED || config.supabaseUrl[0] == '\0' ||
      config.supabaseApiKey[0] == '\0' || config.deviceSecret[0] == '\0') {
    return false;
  }
  size_t payloadSize = 0;
  if (!serializeBatch(batch, count, payloadSize)) return false;

  char url[192];
  size_t baseLength = strnlen(config.supabaseUrl, sizeof(config.supabaseUrl));
  while (baseLength > 0 && config.supabaseUrl[baseLength - 1] == '/') --baseLength;
  const int urlLength = snprintf(url, sizeof(url), "%.*s/functions/v1/%s",
                                 static_cast<int>(baseLength), config.supabaseUrl,
                                 FUNCTION_NAME);
  if (urlLength <= 0 || static_cast<size_t>(urlLength) >= sizeof(url)) {
    Serial.println(F("[CLOUD] Supabase URL is too long; retaining row."));
    return false;
  }

  Serial.printf("[CLOUD] TLS starting; free heap=%lu, min free=%lu, largest block=%lu bytes.\n",
                static_cast<unsigned long>(ESP.getFreeHeap()),
                static_cast<unsigned long>(ESP.getMinFreeHeap()),
                static_cast<unsigned long>(ESP.getMaxAllocHeap()));
  WiFiClientSecure tls;
  tls.setInsecure();  // Accept any certificate; Supabase uses a valid CA-signed cert.
  HTTPClient http;
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(tls, url)) {
    Serial.println(F("[CLOUD] Could not start HTTPS request; retaining row."));
    return false;
  }
  http.addHeader("apikey", config.supabaseApiKey);
  http.addHeader("x-device-id", config.deviceId);
  http.addHeader("x-device-secret", config.deviceSecret);
  http.addHeader("Content-Type", "application/json");
  const int status = http.POST(reinterpret_cast<uint8_t *>(uploadPayload), payloadSize);
  http.end();

  if (status >= 200 && status < 300) {
    uint32_t syncedAt = 0;
    if (parseIsoTimestamp(batch[count - 1].timestamp, syncedAt)) {
      successfulSyncAt = syncedAt;
      syncPending = true;
    }
    Serial.printf("[CLOUD] Uploaded one telemetry row (HTTP %d).\n", status);
    return true;
  }
  if (status == 401 || status == 403) {
    Serial.printf("[CLOUD] Edge Function rejected device credentials or access (HTTP %d); retaining row.\n",
                  status);
  } else if (status < 0) {
    const String error = HTTPClient::errorToString(status);
    Serial.printf("[CLOUD] HTTPS request failed (%d: %s); retaining row.\n",
                  status, error.c_str());
  } else {
    Serial.printf("[CLOUD] Server returned HTTP %d; retaining row.\n", status);
  }
  return false;
}

}  // namespace

namespace SupabaseClient {
bool begin(const PreferencesStore::DeviceConfig *config) {
  if (config != nullptr) uploadConfig = *config;
  nextSyncAt = millis() + UPLOAD_INTERVAL_MS;
  nextBatchAttemptAt = millis();
  cloudStarted = true;
  char pendingPath[128];
  if (UploadQueue::oldestFile(pendingPath, sizeof(pendingPath))) {
    drainingQueue = true;
    nextBatchAttemptAt = millis();
  }
  Serial.println(F("[CLOUD] Cooperative Supabase synchronization ready."));
  return true;
}

void updateConfig(const PreferencesStore::DeviceConfig &config) {
  uploadConfig = config;
}

void requestSync() {
  if (!cloudStarted || drainingQueue) return;
  drainingQueue = true;
  nextBatchAttemptAt = millis();
}

bool takeSuccessfulSync(uint32_t &unixTime) {
  if (!syncPending) return false;
  unixTime = successfulSyncAt;
  syncPending = false;
  return true;
}

void update() {
  if (!cloudStarted) return;
  const uint32_t now = millis();
  if (!drainingQueue && static_cast<int32_t>(now - nextSyncAt) >= 0) {
    if (!UploadQueue::sealCurrent()) {
      Serial.println(F("[QUEUE] Could not seal current journal; pending files retained."));
    }
    drainingQueue = true;
    nextBatchAttemptAt = now;
  }
  if (!drainingQueue || static_cast<int32_t>(now - nextBatchAttemptAt) < 0) return;
  if (WiFi.status() != WL_CONNECTED) {
    nextBatchAttemptAt = now + 5000;
    return;
  }

  char queuedPath[128];
  if (!UploadQueue::oldestFile(queuedPath, sizeof(queuedPath))) {
    drainingQueue = false;
    nextSyncAt = now + UPLOAD_INTERVAL_MS;
    return;
  }

  size_t count = 0;
  if (!UploadQueue::loadBatch(queuedPath, uploadBatchBuffer, BATCH_LIMIT, count) ||
      !uploadBatch(uploadConfig, uploadBatchBuffer, count) ||
      !UploadQueue::acknowledge(queuedPath)) {
    nextBatchAttemptAt = now + RETRY_INTERVAL_MS;
    return;
  }
  // Maintain a maximum of one successful upload request per minute, including
  // when recovering queued rows after an outage.
  nextBatchAttemptAt = millis() + DRAIN_INTERVAL_MS;
}
}  // namespace SupabaseClient
