#pragma once

#include <stdint.h>

namespace FactoryResetButton {
void begin();
void update();
bool isHeld();
uint32_t heldMilliseconds();
bool takeShortPress();
bool takeFactoryReset();
}  // namespace FactoryResetButton
