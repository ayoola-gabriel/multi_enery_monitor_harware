#pragma once

#include <stdint.h>

#include "pzem_meter.h"

namespace LcdDisplay {
void begin();
void update(const PzemMeter::Reading *reading, const char *timestamp,
            bool wifiConnected, bool internetConnected);
void nextPage();
void showResetHold(uint8_t secondsRemaining);
void print(const char *line1, const char *line2);
}  // namespace LcdDisplay
