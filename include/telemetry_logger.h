#pragma once

#include "telemetry.h"

namespace TelemetryLogger {
bool begin();
bool append(const Telemetry &telemetry);
}  // namespace TelemetryLogger
