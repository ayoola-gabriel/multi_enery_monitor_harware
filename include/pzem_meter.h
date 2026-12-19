#pragma once

namespace PzemMeter {
struct Reading {
  float voltage;
  float current;
  float power;
  float energy;
  float frequency;
  float powerFactor;
};

void begin();
bool read(Reading &reading);
}  // namespace PzemMeter
