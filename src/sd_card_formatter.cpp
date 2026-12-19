#include "sd_card_formatter.h"

#define DISABLE_FS_H_WARNING
#include <SdFat.h>

#include <Arduino.h>
#include <SPI.h>

#include "pins.h"

namespace SdCardFormatter {
bool formatFatVolume() {
  SdCardFactory cardFactory;
  SdCard *card = cardFactory.newCard(
      SdSpiConfig(Pins::SdCs, SHARED_SPI, SD_SCK_MHZ(4)));
  if (card == nullptr || card->errorCode() != 0) {
    Serial.println(F("[RESET] SdFat could not initialize the card for formatting."));
    return false;
  }

  const uint32_t sectors = card->sectorCount();
  if (sectors == 0) {
    Serial.println(F("[RESET] SD card reported zero sectors; format aborted."));
    return false;
  }

  alignas(4) uint8_t sectorBuffer[512];
  bool formatted = false;
  if (sectors > 67108864UL) {
    ExFatFormatter formatter;
    formatted = formatter.format(card, sectorBuffer, &Serial);
  } else {
    FatFormatter formatter;
    formatted = formatter.format(card, sectorBuffer, &Serial);
  }

  if (!formatted) {
    Serial.println(F("[RESET] SD filesystem format failed."));
    return false;
  }
  Serial.printf("[RESET] SD filesystem formatted (%lu sectors).\n",
                static_cast<unsigned long>(sectors));
  return true;
}
}  // namespace SdCardFormatter
