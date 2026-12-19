#pragma once

struct Telemetry {
  char recordId[32];
  char deviceId[33];
  char timestamp[21];
  float voltage;
  float current;
  float power;
  float energy;
  float frequency;
  float powerFactor;
};
