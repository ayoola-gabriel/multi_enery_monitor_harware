#include "lcd_display.h"

#include <Arduino.h>
#include <LiquidCrystal.h>
#include <string.h>

#include "pins.h"

namespace {
constexpr uint8_t PAGE_COUNT = 6;
constexpr uint32_t PAGE_INTERVAL_MS = 5000;

LiquidCrystal lcd(Pins::LcdRs, Pins::LcdEnable, Pins::LcdD4, Pins::LcdD5,
                  Pins::LcdD6, Pins::LcdD7);
char displayedRows[2][17] = {{0}, {0}};
uint8_t currentPage = 0;
uint32_t lastPageChangeAt = 0;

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

void render(const PzemMeter::Reading *reading, const char *timestamp,
            bool wifiConnected, bool internetConnected) {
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
      if (timestamp != nullptr && strlen(timestamp) >= 19) {
        snprintf(row1, sizeof(row1), "Date %.10s", timestamp);
        snprintf(row2, sizeof(row2), "Time %.8s", timestamp + 11);
      } else {
        snprintf(row1, sizeof(row1), "Date --");
        snprintf(row2, sizeof(row2), "Time UNSYNCED");
      }
      break;
    case 4:
      snprintf(row1, sizeof(row1), "WiFi Status");
      snprintf(row2, sizeof(row2), "%s", wifiConnected ? "Connected" : "Disconnected");
      break;
    default:
      snprintf(row1, sizeof(row1), "Internet Status");
      snprintf(row2, sizeof(row2), "%s", internetConnected ? "Connected" : "Not connected");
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
  lastPageChangeAt = millis();
  Serial.println(F("[LCD] 16x2 display ready."));
}

void update(const PzemMeter::Reading *reading, const char *timestamp,
            bool wifiConnected, bool internetConnected) {
  const uint32_t now = millis();
  const uint32_t elapsed = now - lastPageChangeAt;
  if (elapsed >= PAGE_INTERVAL_MS) {
    const uint32_t pagesElapsed = elapsed / PAGE_INTERVAL_MS;
    currentPage = static_cast<uint8_t>((currentPage + pagesElapsed) % PAGE_COUNT);
    lastPageChangeAt += pagesElapsed * PAGE_INTERVAL_MS;
  }
  render(reading, timestamp, wifiConnected, internetConnected);
}

void print(const char *line1, const char *line2) {
  writeRow(0, line1);
  writeRow(1, line2);
  }
}  // namespace LcdDisplay
