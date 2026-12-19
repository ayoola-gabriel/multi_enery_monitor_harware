#include "lcd_display.h"

#include <Arduino.h>
#include <LiquidCrystal.h>
#include <RTClib.h>
#include <stdio.h>
#include <string.h>

#include "pins.h"

namespace {
constexpr uint8_t PAGE_COUNT = 7;
constexpr uint32_t PAGE_INTERVAL_MS = 5000;
// LCD display timezone only. The RTC, CSV logs, and cloud timestamps remain UTC.
constexpr int8_t LCD_UTC_OFFSET_HOURS = 1;

LiquidCrystal lcd(Pins::LcdRs, Pins::LcdEnable, Pins::LcdD4, Pins::LcdD5,
                  Pins::LcdD6, Pins::LcdD7);
char displayedRows[2][17] = {{0}, {0}};
uint8_t currentPage = 0;
uint32_t lastPageChangeAt = 0;
enum class Overlay : uint8_t { None, ResetHold, PairingPin };
Overlay activeOverlay = Overlay::None;

void writeRow(uint8_t row, const char *text) {
  char padded[17];
  memset(padded, ' ', sizeof(padded) - 1);
  padded[sizeof(padded) - 1] = '\0';
  if (text != nullptr) {
    const size_t textLength = strnlen(text, sizeof(padded) - 1);
    memcpy(padded, text, textLength);
  }
  if (strncmp(displayedRows[row], padded, sizeof(padded)) == 0) return;

  lcd.setCursor(0, row);
  lcd.write(reinterpret_cast<const uint8_t *>(padded), sizeof(padded) - 1);
  memcpy(displayedRows[row], padded, sizeof(padded));
}

bool getLocalDateTime(const char *timestamp, DateTime &localTime) {
  if (timestamp == nullptr || strlen(timestamp) != 19 || timestamp[4] != '-' ||
      timestamp[7] != '-' || timestamp[10] != 'T' || timestamp[13] != ':' ||
      timestamp[16] != ':') {
    return false;
  }

  int year, month, day, hour, minute, second;
  if (sscanf(timestamp, "%4d-%2d-%2dT%2d:%2d:%2d", &year, &month, &day,
             &hour, &minute, &second) != 6) {
    return false;
  }

  const DateTime utcTime(year, month, day, hour, minute, second);
  if (!utcTime.isValid()) return false;
  localTime = utcTime + TimeSpan(0, LCD_UTC_OFFSET_HOURS, 0, 0);
  return localTime.isValid();
}

void render(const PzemMeter::Reading *reading, const char *timestamp,
            bool wifiConnected, bool internetConnected, uint32_t sdFreeMb,
            bool sdAvailable) {
  char row1[17] = {};
  char row2[17] = {};

  switch (currentPage) {
    case 0:
      if (reading != nullptr) {
        snprintf(row1, sizeof(row1), "Voltage %6.1fV", reading->voltage);
        snprintf(row2, sizeof(row2), "Current %6.3fA", reading->current);
      } else {
        snprintf(row1, sizeof(row1), "Voltage --");
        snprintf(row2, sizeof(row2), "Current --");
      }
      break;
    case 1:
      if (reading != nullptr) {
        snprintf(row1, sizeof(row1), "Power %8.1fW", reading->power);
        snprintf(row2, sizeof(row2), "Energy %6.2fkWh", reading->energy);
      } else {
        snprintf(row1, sizeof(row1), "Power --");
        snprintf(row2, sizeof(row2), "Energy --");
      }
      break;
    case 2:
      if (reading != nullptr) {
        snprintf(row1, sizeof(row1), "Freq %5.1f Hz", reading->frequency);
        snprintf(row2, sizeof(row2), "PF %1.2f", reading->powerFactor);
      } else {
        snprintf(row1, sizeof(row1), "Frequency --");
        snprintf(row2, sizeof(row2), "Power factor --");
      }
      break;
    case 3:
      {
        DateTime localTime;
        if (getLocalDateTime(timestamp, localTime)) {
          snprintf(row1, sizeof(row1), "Date %04u-%02u-%02u", localTime.year(),
                   localTime.month(), localTime.day());
          snprintf(row2, sizeof(row2), "UTC%+d %02u:%02u:%02u",
                   LCD_UTC_OFFSET_HOURS, localTime.hour(), localTime.minute(),
                   localTime.second());
        } else {
          snprintf(row1, sizeof(row1), "Date --");
          snprintf(row2, sizeof(row2), "UTC%+d UNSYNCED", LCD_UTC_OFFSET_HOURS);
        }
      }
      break;
    case 4:
      snprintf(row1, sizeof(row1), "WiFi Status");
      snprintf(row2, sizeof(row2), "%s", wifiConnected ? "Connected" : "Disconnected");
      break;
    case 5:
      snprintf(row1, sizeof(row1), "Internet Status");
      snprintf(row2, sizeof(row2), "%s", internetConnected ? "Connected" : "Not connected");
      break;
    default:
      snprintf(row1, sizeof(row1), "SD free memory");
      if (!sdAvailable) {
        snprintf(row2, sizeof(row2), "Card unavailable");
      } else if (sdFreeMb < 100) {
        snprintf(row2, sizeof(row2), "LOW %lu MB free",
                 static_cast<unsigned long>(sdFreeMb));
      } else {
        snprintf(row2, sizeof(row2), "%lu MB free",
                 static_cast<unsigned long>(sdFreeMb));
      }
      break;
  }

  writeRow(0, row1);
  writeRow(1, row2);
}
}  // namespace

namespace LcdDisplay {
void begin() {
  lcd.begin(16, 2);
  memset(displayedRows, 0, sizeof(displayedRows));
  activeOverlay = Overlay::None;
  lastPageChangeAt = millis();
  Serial.printf("[LCD] 16x2 display ready; local display offset UTC%+d.\n",
                LCD_UTC_OFFSET_HOURS);
}

void update(const PzemMeter::Reading *reading, const char *timestamp,
            bool wifiConnected, bool internetConnected, uint32_t sdFreeMb,
            bool sdAvailable) {
  const uint32_t now = millis();
  const uint32_t elapsed = now - lastPageChangeAt;
  if (elapsed >= PAGE_INTERVAL_MS) {
    const uint32_t pagesElapsed = elapsed / PAGE_INTERVAL_MS;
    currentPage = static_cast<uint8_t>((currentPage + pagesElapsed) % PAGE_COUNT);
    lastPageChangeAt += pagesElapsed * PAGE_INTERVAL_MS;
  }
  if (activeOverlay != Overlay::None) return;
  render(reading, timestamp, wifiConnected, internetConnected, sdFreeMb,
         sdAvailable);
}

void nextPage() {
  currentPage = static_cast<uint8_t>((currentPage + 1) % PAGE_COUNT);
  lastPageChangeAt = millis();
  activeOverlay = Overlay::None;
}

void showResetHold(uint8_t secondsRemaining) {
  char row2[17];
  activeOverlay = Overlay::ResetHold;
  snprintf(row2, sizeof(row2), "Release: %us",
           static_cast<unsigned>(secondsRemaining));
  writeRow(0, "Hold for reset");
  writeRow(1, row2);
}

void showPairingPin(const char *pin) {
  if (pin == nullptr || activeOverlay == Overlay::ResetHold) return;
  char row2[17];
  activeOverlay = Overlay::PairingPin;
  snprintf(row2, sizeof(row2), "PIN: %.6s", pin);
  writeRow(0, "BLE Pairing PIN");
  writeRow(1, row2);
}

void clearPairingPin() {
  if (activeOverlay == Overlay::PairingPin) activeOverlay = Overlay::None;
}

void print(const char *line1, const char *line2) {
  activeOverlay = Overlay::None;
  writeRow(0, line1);
  writeRow(1, line2);
}
}  // namespace LcdDisplay
