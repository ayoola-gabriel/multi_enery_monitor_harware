#pragma once

#include <stdint.h>
#include "preferences_store.h"
#include "pzem_meter.h"
#include "telemetry.h"

namespace MeasurementTask {
struct Sample {
  bool valid;
  bool timestampValid;
  PzemMeter::Reading reading;
  char timestamp[24];
  Telemetry telemetry;
};

bool begin(const PreferencesStore::DeviceConfig *config);
void setInterval(uint32_t intervalMs);
void setDeviceId(const char *deviceId);
bool takeLatest(Sample &sample);
}
