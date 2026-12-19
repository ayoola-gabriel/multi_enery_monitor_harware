#pragma once

#include <stdint.h>

#include "pzem_meter.h"

namespace LcdDisplay {
void begin();
void update(const PzemMeter::Reading *reading, const char *timestamp,
            bool wifiConnected, bool internetConnected, uint32_t sdFreeMb,
            bool sdAvailable);
void nextPage();
void showResetHold(uint8_t secondsRemaining);
void showPairingPin(const char *pin);
void clearPairingPin();
void print(const char *line1, const char *line2);
}  // namespace LcdDisplay
