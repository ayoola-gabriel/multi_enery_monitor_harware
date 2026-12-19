#include "pzem_meter.h"

#include <Arduino.h>
#include <math.h>
#include <PZEM004Tv30.h>

#include "pins.h"

namespace {
PZEM004Tv30 meter(Serial2, Pins::PzemRx, Pins::PzemTx);
}

namespace PzemMeter {
void begin() {
  // The PZEM004Tv30 constructor starts Serial2 at 9600 baud on the configured
  // RX/TX pins. This function exists to make module startup explicit in main.
  Serial.println(F("[PZEM] UART2 initialized at 9600 baud."));
}

bool read(Reading &reading) {
  // The library fetches and caches all six registers on the first getter.
  // If that transaction fails, return immediately instead of triggering six
  // consecutive timeout/retry transactions from the remaining getters.
  reading.voltage = meter.voltage();
  if (!isfinite(reading.voltage)) {
    return false;
  }

  reading.current = meter.current();
  reading.power = meter.power();
  reading.energy = meter.energy();
  reading.frequency = meter.frequency();
  reading.powerFactor = meter.pf();

  return isfinite(reading.current) && reading.current >= 0.0f &&
         isfinite(reading.power) && reading.power >= 0.0f &&
         isfinite(reading.energy) && reading.energy >= 0.0f &&
         isfinite(reading.frequency) && reading.frequency > 0.0f &&
         isfinite(reading.powerFactor) && reading.powerFactor >= 0.0f &&
         reading.powerFactor <= 1.0f;
}
}  // namespace PzemMeter
