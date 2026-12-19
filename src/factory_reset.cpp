#include "factory_reset.h"

#include <Arduino.h>
#include <esp_system.h>

#include "lcd_display.h"
#include "preferences_store.h"
#include "sd_storage.h"
#include "telemetry_logger.h"

namespace FactoryReset {
void execute() {
  Serial.println(F("[RESET] Factory reset started; SD contents and saved configuration will be erased."));
  LcdDisplay::print("FACTORY RESET", "Formatting SD...");

  // Prevent the measurement task from creating new log entries during format.
  TelemetryLogger::setEnabled(false);
  const bool sdFormatted = SdStorage::formatForFactoryReset();
  const bool preferencesCleared = PreferencesStore::clearAll();

  Serial.printf("[RESET] SD format %s; Preferences clear %s.\n",
                sdFormatted ? "successful" : "FAILED",
                preferencesCleared ? "successful" : "FAILED");
  if (sdFormatted && preferencesCleared) {
    LcdDisplay::print("Reset complete", "Restarting...");
  } else {
    LcdDisplay::print("Reset issue", "See Serial log");
  }

  delay(1200);
  ESP.restart();
}
}  // namespace FactoryReset
