#include "factory_reset.h"

#include <Arduino.h>
#include <esp_system.h>

#include "lcd_display.h"
#include "preferences_store.h"

namespace FactoryReset {
void execute() {
  Serial.println(F("[RESET] Clearing saved configuration; SD card data will be preserved."));
  LcdDisplay::print("FACTORY RESET", "Keeping SD data");
  const bool preferencesCleared = PreferencesStore::clearAll();

  Serial.printf("[RESET] Preferences clear %s; SD card left unchanged.\n",
                preferencesCleared ? "successful" : "FAILED");
  if (preferencesCleared) {
    LcdDisplay::print("Config cleared", "SD data kept");
  } else {
    LcdDisplay::print("Reset issue", "See Serial log");
  }

  delay(1200);
  ESP.restart();
}
}  // namespace FactoryReset
