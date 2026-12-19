#pragma once

#include "telemetry.h"

namespace TelemetryLogger {
bool begin();
void setEnabled(bool enabled);
bool append(const Telemetry &telemetry);
}  // namespace TelemetryLogger
