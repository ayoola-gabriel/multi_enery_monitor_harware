#include "sd_storage.h"

#include <Arduino.h>
#include <SPI.h>
#include <SD.h>

#include "pins.h"
#include "sd_card_formatter.h"

namespace {
constexpr uint32_t SD_GROUND_OFF_MS = 100;
constexpr uint32_t SD_GROUND_SETTLE_MS = 100;
constexpr uint32_t SD_SPI_FREQUENCY_HZ = 4000000;
constexpr char LOG_DIR[] = "/logs";

bool sdInitialized = false;
SemaphoreHandle_t sdMutex = nullptr;

static void makeSdSpiPinsHighImpedance() {
  pinMode(Pins::SdCs, INPUT);
  pinMode(Pins::SdSck, INPUT);
  pinMode(Pins::SdMiso, INPUT);
  pinMode(Pins::SdMosi, INPUT);
}

static void stopSdSpiInterface() {
  SD.end();
  SPI.end();
  sdInitialized = false;
  makeSdSpiPinsHighImpedance();
}

static void cycleSdGroundSwitch(const char *reason) {
  Serial.printf("[SD SWITCH] %s; stopping SD/SPI and cycling ground switch.\n",
      reason ? reason : "Recovery requested");
  stopSdSpiInterface();

  // Preserve the tested low-side MOSFET OFF/ON recovery sequence.
  digitalWrite(Pins::SdGroundSwitch, LOW);
  delay(SD_GROUND_OFF_MS);
  digitalWrite(Pins::SdGroundSwitch, HIGH);
  delay(SD_GROUND_SETTLE_MS);
}

static bool tryMountSdCard() {
  stopSdSpiInterface();
  delay(100);

  pinMode(Pins::SdCs, OUTPUT);
  digitalWrite(Pins::SdCs, HIGH);
  SPI.begin(Pins::SdSck, Pins::SdMiso, Pins::SdMosi, Pins::SdCs);
  delay(100);

  if (SD.begin(Pins::SdCs, SPI, SD_SPI_FREQUENCY_HZ) &&
      SD.cardType() != CARD_NONE) {
    sdInitialized = true;
    Serial.println(F("[SD] Mount successful."));
    return true;
  }

  Serial.println(F("[SD] Mount failed."));
  stopSdSpiInterface();
  return false;
}
}  // namespace

namespace SdStorage {
bool initialize() {
  if (sdMutex == nullptr) sdMutex = xSemaphoreCreateMutex();
  if (sdMutex == nullptr) {
    Serial.println(F("[SD] Could not create storage mutex."));
    return false;
  }
  cycleSdGroundSwitch("Startup initialization");

  bool sdMounted = tryMountSdCard();
  if (!sdMounted) {
    Serial.println(F("[SD] First mount attempt failed; trying one ground-switch recovery."));
    cycleSdGroundSwitch("Mount retry");
    sdMounted = tryMountSdCard();
  }

  if (sdMounted) {
    const bool sdLogDirReady = SD.exists(LOG_DIR) || SD.mkdir(LOG_DIR);
    if (sdLogDirReady) {
      Serial.printf("[STORAGE] SD card detected; (%lu MB capacity).\n",
          static_cast<unsigned long>(SD.cardSize() / (1024UL * 1024UL)));
      return true;
    }
    Serial.println(F("[SD] Card mounted but /logs could not be created."));
    SD.end();
    SPI.end();
    sdInitialized = false;
  } else {
    Serial.println(F("[SD] No usable SD card detected after recovery; checking LittleFS fallback."));
    SD.end();
    SPI.end();
    sdInitialized = false;
  }

  return false;
}

bool isInitialized() { return sdInitialized; }

bool formatForFactoryReset() {
  // Keep the shared SD mutex held so no logger or queue caller can touch the
  // card while its filesystem is being destroyed and recreated.
  if (!lock(5000)) {
    Serial.println(F("[RESET] Could not lock SD storage for formatting."));
    return false;
  }
  if (!sdInitialized) {
    unlock();
    Serial.println(F("[RESET] SD card is unavailable; format skipped."));
    return false;
  }

  stopSdSpiInterface();
  cycleSdGroundSwitch("Factory reset format");
  pinMode(Pins::SdCs, OUTPUT);
  digitalWrite(Pins::SdCs, HIGH);
  SPI.begin(Pins::SdSck, Pins::SdMiso, Pins::SdMosi, Pins::SdCs);

  const bool formatted = SdCardFormatter::formatFatVolume();
  stopSdSpiInterface();
  unlock();
  if (!formatted) return false;

  // Prove that the existing Arduino SD stack can mount the freshly formatted
  // volume before factory reset reports success and reboots.
  Serial.println(F("[RESET] Verifying formatted card with the normal SD initializer."));
  return initialize();
}

bool lock(uint32_t timeoutMs) {
  return sdMutex != nullptr &&
         xSemaphoreTake(sdMutex, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
}
void unlock() {
  if (sdMutex != nullptr) xSemaphoreGive(sdMutex);
}
}  // namespace SdStorage
