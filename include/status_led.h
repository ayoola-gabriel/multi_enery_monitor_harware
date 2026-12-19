#pragma once

namespace StatusLed {
void begin();
void onEnergy(float energyKwh);
void onButtonPress();
void setLowStorageWarning(bool enabled);
void update();
}  // namespace StatusLed
