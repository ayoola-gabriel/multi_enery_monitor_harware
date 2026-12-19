#include "factory_reset_button.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>

#include "pins.h"

namespace {
constexpr uint32_t DEBOUNCE_MS = 45;
constexpr uint32_t RESET_HOLD_MS = 10000;
constexpr uint8_t EDGE_QUEUE_SIZE = 16;
portMUX_TYPE buttonMux = portMUX_INITIALIZER_UNLOCKED;
volatile uint32_t edgeTimes[EDGE_QUEUE_SIZE] = {};
volatile bool edgeLevels[EDGE_QUEUE_SIZE] = {};
volatile uint8_t edgeHead = 0;
volatile uint8_t edgeTail = 0;
volatile bool edgeOverflow = false;
volatile bool rawButtonDown = false;

bool stableButtonDown = false;
bool candidateButtonDown = false;
bool candidateInitialized = false;
bool longHoldTriggered = false;
bool pressPending = false;
bool shortPressPending = false;
bool factoryResetPending = false;
uint32_t candidateSince = 0;
uint32_t pressedAt = 0;

void IRAM_ATTR buttonEdge() {
  const uint32_t now = millis();
  const bool down = digitalRead(Pins::FactoryResetButton) == LOW;
  portENTER_CRITICAL_ISR(&buttonMux);
  if (down != rawButtonDown) {
    const uint8_t nextHead = static_cast<uint8_t>((edgeHead + 1) % EDGE_QUEUE_SIZE);
    if (nextHead == edgeTail) {
      edgeOverflow = true;
    } else {
      edgeTimes[edgeHead] = now;
      edgeLevels[edgeHead] = down;
      edgeHead = nextHead;
    }
    rawButtonDown = down;
  }
  portEXIT_CRITICAL_ISR(&buttonMux);
}

void commitCandidate(uint32_t transitionAt) {
  if (candidateButtonDown == stableButtonDown) return;
  stableButtonDown = candidateButtonDown;
  if (stableButtonDown) {
    pressedAt = transitionAt;
    longHoldTriggered = false;
    pressPending = true;
  } else {
    const uint32_t duration = transitionAt - pressedAt;
    if (duration >= RESET_HOLD_MS) {
      factoryResetPending = true;
      longHoldTriggered = true;
    } else {
      shortPressPending = true;
    }
  }
}

void settleCandidateBy(uint32_t until) {
  if (!candidateInitialized || candidateButtonDown == stableButtonDown ||
      until - candidateSince < DEBOUNCE_MS) {
    return;
  }
  commitCandidate(candidateSince + DEBOUNCE_MS);
}
}  // namespace

namespace FactoryResetButton {
void begin() {
  pinMode(Pins::FactoryResetButton, INPUT_PULLUP);
  const uint32_t now = millis();
  const bool initiallyDown = digitalRead(Pins::FactoryResetButton) == LOW;
  portENTER_CRITICAL(&buttonMux);
  edgeHead = 0;
  edgeTail = 0;
  edgeOverflow = false;
  rawButtonDown = initiallyDown;
  portEXIT_CRITICAL(&buttonMux);

  stableButtonDown = initiallyDown;
  candidateButtonDown = initiallyDown;
  candidateInitialized = true;
  candidateSince = now;
  pressedAt = initiallyDown ? now : 0;
  attachInterrupt(digitalPinToInterrupt(Pins::FactoryResetButton), buttonEdge, CHANGE);
  Serial.printf("[BUTTON] Debounced factory reset/page button ready on GPIO %u; hold 10 seconds to reset.\n",
                Pins::FactoryResetButton);
}

void update() {
  uint32_t localTimes[EDGE_QUEUE_SIZE];
  bool localLevels[EDGE_QUEUE_SIZE];
  uint8_t localCount = 0;
  bool overflowed = false;

  portENTER_CRITICAL(&buttonMux);
  overflowed = edgeOverflow;
  edgeOverflow = false;
  while (edgeTail != edgeHead && localCount < EDGE_QUEUE_SIZE) {
    localTimes[localCount] = edgeTimes[edgeTail];
    localLevels[localCount] = edgeLevels[edgeTail];
    ++localCount;
    edgeTail = static_cast<uint8_t>((edgeTail + 1) % EDGE_QUEUE_SIZE);
  }
  portEXIT_CRITICAL(&buttonMux);

  if (overflowed) {
    // On pathological contact noise, resync to the actual pin level and never
    // interpret lost edges as a long hold.
    Serial.println(F("[BUTTON] Edge queue overflow; resynchronizing without reset."));
    const uint32_t now = millis();
    stableButtonDown = digitalRead(Pins::FactoryResetButton) == LOW;
    candidateButtonDown = stableButtonDown;
    candidateSince = now;
    pressedAt = stableButtonDown ? now : 0;
    longHoldTriggered = false;
    pressPending = false;
    shortPressPending = false;
    factoryResetPending = false;
    return;
  }

  for (uint8_t i = 0; i < localCount; ++i) {
    settleCandidateBy(localTimes[i]);
    candidateButtonDown = localLevels[i];
    candidateSince = localTimes[i];
    candidateInitialized = true;
  }

  const uint32_t now = millis();
  settleCandidateBy(now);
  if (stableButtonDown && !longHoldTriggered && now - pressedAt >= RESET_HOLD_MS) {
    longHoldTriggered = true;
    factoryResetPending = true;
  }
}

bool isHeld() { return stableButtonDown; }

uint32_t heldMilliseconds() {
  return stableButtonDown ? millis() - pressedAt : 0;
}

bool takePress() {
  const bool pending = pressPending;
  pressPending = false;
  return pending;
}

bool takeShortPress() {
  const bool pending = shortPressPending;
  shortPressPending = false;
  return pending;
}

bool takeFactoryReset() {
  const bool pending = factoryResetPending;
  factoryResetPending = false;
  return pending;
}
}  // namespace FactoryResetButton
