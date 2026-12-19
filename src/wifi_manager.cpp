#include "wifi_manager.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <string.h>

namespace {
constexpr char INTERNET_CHECK_URL[] = "http://connectivitycheck.gstatic.com/generate_204";
constexpr uint32_t INITIAL_RETRY_MS = 5000;
constexpr uint32_t MAX_RETRY_MS = 60000;
constexpr uint32_t CONNECTION_TIMEOUT_MS = 20000;
constexpr uint32_t INTERNET_CHECK_INTERVAL_MS = 30000;
constexpr uint16_t HTTP_TIMEOUT_MS = 3000;
constexpr uint32_t INTERNET_RETRY_MS = 5000;

char wifiSsid[33] = {};
char wifiPassword[65] = {};
bool credentialsAvailable = false;
bool connectionAttempted = false;
bool attemptInProgress = false;
bool connectionStateKnown = false;
bool previousConnected = false;
bool wifiEventsRegistered = false;
bool disconnectReasonPending = false;
uint8_t lastDisconnectReason = 0;
uint32_t attemptStartedAt = 0;
uint32_t nextRetryAt = 0;
uint32_t retryIntervalMs = INITIAL_RETRY_MS;
volatile bool internetReachable = false;
uint32_t nextInternetCheckAt = 0;
bool internetCheckDue = true;

void onWifiEvent(arduino_event_id_t event, arduino_event_info_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    lastDisconnectReason = info.wifi_sta_disconnected.reason;
    disconnectReasonPending = true;
  }
}

uint32_t nextRetryInterval() {
  return retryIntervalMs >= MAX_RETRY_MS / 2 ? MAX_RETRY_MS : retryIntervalMs * 2;
}

void startConnectionAttempt(uint32_t now) {
  Serial.printf("[WiFi] Starting connection attempt for '%s'.\n", wifiSsid);
  WiFi.begin(wifiSsid, wifiPassword);
  connectionAttempted = true;
  attemptInProgress = true;
  attemptStartedAt = now;
}

void checkInternet(uint32_t now) {
  if (WiFi.status() != WL_CONNECTED) {
    internetReachable = false;
    internetCheckDue = true;
    return;
  }
  if (!internetCheckDue && static_cast<int32_t>(now - nextInternetCheckAt) < 0) return;

  internetCheckDue = false;
  bool reachable = false;
  WiFiClient client;
  HTTPClient http;
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (http.begin(client, INTERNET_CHECK_URL)) {
    const int status = http.GET();
    reachable = status == 204;
    http.end();
  }
  internetReachable = reachable;
  nextInternetCheckAt = millis() + (reachable ? INTERNET_CHECK_INTERVAL_MS : INTERNET_RETRY_MS);
}
}  // namespace

namespace WifiManager {
void begin(const PreferencesStore::DeviceConfig *config) {
  credentialsAvailable = config != nullptr && config->wifiSsid[0] != '\0' &&
                         config->wifiPassword[0] != '\0';
  if (credentialsAvailable) {
    snprintf(wifiSsid, sizeof(wifiSsid), "%s", config->wifiSsid);
    snprintf(wifiPassword, sizeof(wifiPassword), "%s", config->wifiPassword);
  } else {
    wifiSsid[0] = '\0';
    wifiPassword[0] = '\0';
  }

  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);  // Retry is managed below with a bounded schedule.
  if (!wifiEventsRegistered) {
    WiFi.onEvent(onWifiEvent, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    wifiEventsRegistered = true;
  }

  retryIntervalMs = INITIAL_RETRY_MS;
  internetReachable = false;
  if (credentialsAvailable) {
    if (connectionAttempted) {
      // Allow the station to complete the disconnect before reconfiguring its
      // credentials; calling begin() immediately can fail with ESP_ERR_WIFI_STATE.
      WiFi.disconnect(false, false);
      attemptInProgress = false;
      nextRetryAt = millis() + 500;
      Serial.printf("[WiFi] Updated saved credentials for '%s'; reconnect scheduled.\n", wifiSsid);
    } else {
      startConnectionAttempt(millis());
    }
  } else {
    connectionAttempted = false;
    attemptInProgress = false;
    Serial.println(F("[WiFi] No saved credentials; Wi-Fi remains available for provisioning."));
  }
  internetCheckDue = true;
}

void update() {
  const uint32_t now = millis();
  const bool connected = WiFi.status() == WL_CONNECTED;

  if (disconnectReasonPending) {
    const uint8_t reason = lastDisconnectReason;
    disconnectReasonPending = false;
    Serial.printf("[WiFi] Station disconnected (reason %u).\n", reason);
  }

  if (!connectionStateKnown || connected != previousConnected) {
    if (connected) {
      Serial.printf("[WiFi] Connected; IP address: %s.\n",
                    WiFi.localIP().toString().c_str());
      retryIntervalMs = INITIAL_RETRY_MS;
      attemptInProgress = false;
    } else if (connectionStateKnown) {
      Serial.println(F("[WiFi] Connection lost."));
      attemptInProgress = false;
      nextRetryAt = now + retryIntervalMs;
    }
    previousConnected = connected;
    connectionStateKnown = true;
  }

  if (connected || !credentialsAvailable || !connectionAttempted) return;

  if (attemptInProgress) {
    if (now - attemptStartedAt < CONNECTION_TIMEOUT_MS) return;
    Serial.printf("[WiFi] Connection attempt timed out; retrying in %lu ms.\n",
                  static_cast<unsigned long>(retryIntervalMs));
    attemptInProgress = false;
    WiFi.disconnect(false, false);
    nextRetryAt = now + retryIntervalMs;
    retryIntervalMs = nextRetryInterval();
    return;
  }

  if (static_cast<int32_t>(now - nextRetryAt) < 0) return;
  startConnectionAttempt(now);
}

void updateInternetCheck() { checkInternet(millis()); }

bool isConnected() { return WiFi.status() == WL_CONNECTED; }
bool hasCredentials() { return credentialsAvailable; }
bool internetAvailable() { return isConnected() && internetReachable; }
}  // namespace WifiManager
