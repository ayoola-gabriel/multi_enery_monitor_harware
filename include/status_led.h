#pragma once

namespace StatusLed {
void begin();
void onEnergy(float energyKwh);
void onButtonPress();
void update();
}  // namespace StatusLed
