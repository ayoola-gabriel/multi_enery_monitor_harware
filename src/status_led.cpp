#include "status_led.h"

#include <Arduino.h>
#include <math.h>
#include <stdint.h>

#include "pins.h"
#include "preferences_store.h"

namespace {
constexpr uint32_t PULSE_DURATION_MS = 100;
constexpr uint32_t BUTTON_PULSE_DURATION_MS = 160;
constexpr uint32_t PULSE_GAP_MS = 150;
constexpr uint32_t LOW_STORAGE_BLINK_INTERVAL_MS = 1000;

uint32_t processedThreshold = 0;
uint32_t currentThreshold = 0;
uint32_t pulseStartedAt = 0;
uint32_t pulseEndedAt = 0;
bool thresholdInitialized = false;
bool hasEnergyValue = false;
bool pulseActive = false;
bool buttonPulsePending = false;
bool lowStorageWarning = false;
uint32_t activePulseDurationMs = PULSE_DURATION_MS;
uint32_t lastLowStoragePulseAt = 0;
}

namespace StatusLed {
void begin() {
  pinMode(Pins::StatusLed, OUTPUT);
  digitalWrite(Pins::StatusLed, LOW);
  thresholdInitialized = PreferencesStore::hasEnergyThreshold();
  if (thresholdInitialized) {
    processedThreshold = PreferencesStore::lastEnergyThreshold();
  }
  Serial.println(F("[LED] Status LED ready; pulses indicate whole-kWh crossings."));
}

void onEnergy(float energyKwh) {
  if (!isfinite(energyKwh) || energyKwh < 0.0f ||
      energyKwh >= 4294967295.0f) {
    return;
  }

  currentThreshold = static_cast<uint32_t>(floorf(energyKwh));
  hasEnergyValue = true;

  // On first use, establish the current meter total as the baseline. This
  // avoids replaying old kWh crossings after a fresh Preferences setup.
  if (!thresholdInitialized) {
    processedThreshold = currentThreshold;
    thresholdInitialized = PreferencesStore::setLastEnergyThreshold(processedThreshold);
  }
}

void onButtonPress() { buttonPulsePending = true; }

void setLowStorageWarning(bool enabled) {
  if (enabled && !lowStorageWarning) {
    lastLowStoragePulseAt = millis() - LOW_STORAGE_BLINK_INTERVAL_MS;
  }
  lowStorageWarning = enabled;
}

void update() {
  const uint32_t now = millis();
  if (pulseActive) {
    if (now - pulseStartedAt >= activePulseDurationMs) {
      digitalWrite(Pins::StatusLed, LOW);
      pulseActive = false;
      pulseEndedAt = now;
    }
    return;
  }

  if (buttonPulsePending) {
    buttonPulsePending = false;
    digitalWrite(Pins::StatusLed, HIGH);
    pulseStartedAt = now;
    activePulseDurationMs = BUTTON_PULSE_DURATION_MS;
    pulseActive = true;
    return;
  }

  const bool energyPulseDue = hasEnergyValue && thresholdInitialized &&
                              now - pulseEndedAt >= PULSE_GAP_MS &&
                              currentThreshold > processedThreshold;
  if (!energyPulseDue && lowStorageWarning &&
      now - lastLowStoragePulseAt >= LOW_STORAGE_BLINK_INTERVAL_MS) {
    digitalWrite(Pins::StatusLed, HIGH);
    pulseStartedAt = now;
    lastLowStoragePulseAt = now;
    activePulseDurationMs = PULSE_DURATION_MS;
    pulseActive = true;
    return;
  }

  if (!energyPulseDue) return;

  // Persist each threshold before pulsing. If energy jumps several kWh,
  // subsequent updates pulse once per crossed threshold.
  const uint32_t nextThreshold = processedThreshold + 1;
  if (!PreferencesStore::setLastEnergyThreshold(nextThreshold)) {
    Serial.println(F("[LED] Could not persist energy threshold; pulse deferred."));
    return;
  }
  processedThreshold = nextThreshold;
  digitalWrite(Pins::StatusLed, HIGH);
  pulseStartedAt = now;
  activePulseDurationMs = PULSE_DURATION_MS;
  pulseActive = true;
}
}  // namespace StatusLed
