#include "rtc_clock.h"

#include <Arduino.h>
#include <Wire.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "pins.h"

namespace {
RTC_DS3231 rtc;
bool rtcAvailable = false;
bool clockValid = false;
SemaphoreHandle_t rtcMutex = nullptr;
}

namespace RtcClock {
bool begin() {
  if (rtcMutex == nullptr) rtcMutex = xSemaphoreCreateMutex();
  if (rtcMutex == nullptr) {
    Serial.println(F("[RTC] Could not allocate RTC mutex."));
    return false;
  }
  Wire.begin(Pins::RtcSda, Pins::RtcScl);
  rtcAvailable = rtc.begin(&Wire);
  if (!rtcAvailable) {
    clockValid = false;
    Serial.println(F("[RTC] DS3231 not detected on I2C."));
    return false;
  }

  clockValid = !rtc.lostPower();
  if (clockValid) {
    Serial.println(F("[RTC] DS3231 detected; clock retained battery-backed time."));
  } else {
    Serial.println(F("[RTC] DS3231 detected, but its clock is unset. Waiting for time synchronization."));
  }
  return true;
}

bool isTimeValid() {
  if (rtcMutex == nullptr || xSemaphoreTake(rtcMutex, pdMS_TO_TICKS(100)) != pdTRUE) return false;
  const bool valid = rtcAvailable && clockValid;
  xSemaphoreGive(rtcMutex);
  return valid;
}

bool setDateTime(const DateTime &dateTime) {
  if (rtcMutex == nullptr || !dateTime.isValid() ||
      xSemaphoreTake(rtcMutex, pdMS_TO_TICKS(500)) != pdTRUE) {
    return false;
  }
  if (!rtcAvailable) {
    xSemaphoreGive(rtcMutex);
    return false;
  }
  rtc.adjust(dateTime);
  clockValid = true;
  xSemaphoreGive(rtcMutex);
  Serial.println(F("[RTC] Clock synchronized."));
  return true;
}

bool correctFromUnix(uint32_t unixTime, uint32_t toleranceSeconds) {
  if (unixTime < 1704067200UL || rtcMutex == nullptr ||
      xSemaphoreTake(rtcMutex, pdMS_TO_TICKS(500)) != pdTRUE) {
    return false;
  }
  if (!rtcAvailable) {
    xSemaphoreGive(rtcMutex);
    return false;
  }
  const DateTime ntpTime(unixTime);
  const DateTime rtcTime = rtc.now();
  if (!ntpTime.isValid() || !rtcTime.isValid()) {
    clockValid = false;
    xSemaphoreGive(rtcMutex);
    return false;
  }
  const uint32_t rtcUnix = rtcTime.unixtime();
  const uint32_t difference = rtcUnix > unixTime ? rtcUnix - unixTime : unixTime - rtcUnix;
  if (difference <= toleranceSeconds) {
    clockValid = true;
    xSemaphoreGive(rtcMutex);
    return false;
  }
  rtc.adjust(ntpTime);
  clockValid = true;
  xSemaphoreGive(rtcMutex);
  Serial.printf("[RTC] Corrected from NTP; offset was %lu seconds.\n",
                static_cast<unsigned long>(difference));
  return true;
}

bool getIso8601(char *buffer, size_t bufferSize) {
  if (buffer == nullptr || bufferSize < 20 || rtcMutex == nullptr ||
      xSemaphoreTake(rtcMutex, pdMS_TO_TICKS(100)) != pdTRUE) {
    return false;
  }
  if (!rtcAvailable || !clockValid) {
    xSemaphoreGive(rtcMutex);
    return false;
  }

  const DateTime current = rtc.now();
  if (!current.isValid()) {
    clockValid = false;
    xSemaphoreGive(rtcMutex);
    return false;
  }

  snprintf(buffer, bufferSize, "%04u-%02u-%02uT%02u:%02u:%02u",
           current.year(), current.month(), current.day(), current.hour(),
           current.minute(), current.second());
  xSemaphoreGive(rtcMutex);
  return true;
}
}  // namespace RtcClock
