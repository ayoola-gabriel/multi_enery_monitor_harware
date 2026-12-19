#pragma once

#include <stddef.h>
#include <RTClib.h>

namespace RtcClock {
bool begin();
bool isTimeValid();
bool setDateTime(const DateTime &dateTime);
bool correctFromUnix(uint32_t unixTime, uint32_t toleranceSeconds);
bool getIso8601(char *buffer, size_t bufferSize);
}  // namespace RtcClock
