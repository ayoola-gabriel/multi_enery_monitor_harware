#include "factory_reset_button.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>

#include "pins.h"

namespace {
constexpr uint32_t DEBOUNCE_MS = 45;
constexpr uint32_t RESET_HOLD_MS = 10000;
portMUX_TYPE buttonMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool buttonDown = false;
volatile bool longHoldTriggered = false;
volatile bool shortPressPending = false;
volatile bool factoryResetPending = false;
volatile uint32_t pressedAt = 0;
volatile uint32_t lastEdgeAt = 0;

void IRAM_ATTR buttonEdge() {
  const uint32_t now = millis();
  const bool down = digitalRead(Pins::FactoryResetButton) == LOW;

  portENTER_CRITICAL_ISR(&buttonMux);
  if (now - lastEdgeAt < DEBOUNCE_MS) {
    portEXIT_CRITICAL_ISR(&buttonMux);
    return;
  }
  lastEdgeAt = now;

  if (down && !buttonDown) {
    buttonDown = true;
    longHoldTriggered = false;
    pressedAt = now;
  } else if (!down && buttonDown) {
    const uint32_t duration = now - pressedAt;
    buttonDown = false;
    if (duration >= RESET_HOLD_MS) {
      factoryResetPending = true;
      longHoldTriggered = true;
    } else if (!longHoldTriggered && duration >= DEBOUNCE_MS) {
      shortPressPending = true;
    }
  }
  portEXIT_CRITICAL_ISR(&buttonMux);
}
}  // namespace

namespace FactoryResetButton {
void begin() {
  pinMode(Pins::FactoryResetButton, INPUT_PULLUP);
  portENTER_CRITICAL(&buttonMux);
  buttonDown = digitalRead(Pins::FactoryResetButton) == LOW;
  pressedAt = buttonDown ? millis() : 0;
  lastEdgeAt = millis();
  portEXIT_CRITICAL(&buttonMux);
  attachInterrupt(digitalPinToInterrupt(Pins::FactoryResetButton), buttonEdge, CHANGE);
  Serial.printf("[BUTTON] Factory reset/page button ready on GPIO %u; hold 10 seconds to reset.\n",
                Pins::FactoryResetButton);
}

void update() {
  portENTER_CRITICAL(&buttonMux);
  if (buttonDown && !longHoldTriggered && millis() - pressedAt >= RESET_HOLD_MS) {
    longHoldTriggered = true;
    factoryResetPending = true;
  }
  portEXIT_CRITICAL(&buttonMux);
}

bool isHeld() {
  portENTER_CRITICAL(&buttonMux);
  const bool held = buttonDown;
  portEXIT_CRITICAL(&buttonMux);
  return held;
}

uint32_t heldMilliseconds() {
  portENTER_CRITICAL(&buttonMux);
  const uint32_t duration = buttonDown ? millis() - pressedAt : 0;
  portEXIT_CRITICAL(&buttonMux);
  return duration;
}

bool takeShortPress() {
  portENTER_CRITICAL(&buttonMux);
  const bool pending = shortPressPending;
  shortPressPending = false;
  portEXIT_CRITICAL(&buttonMux);
  return pending;
}

bool takeFactoryReset() {
  portENTER_CRITICAL(&buttonMux);
  const bool pending = factoryResetPending;
  factoryResetPending = false;
  portEXIT_CRITICAL(&buttonMux);
  return pending;
}
}  // namespace FactoryResetButton
