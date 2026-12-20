#pragma once

// Existing ESP32 hardware wiring.
namespace Pins {
constexpr uint8_t SdCs = 5;
constexpr uint8_t SdSck = 18;
constexpr uint8_t SdMiso = 19;
constexpr uint8_t SdMosi = 23;
constexpr uint8_t SdGroundSwitch = 12;

constexpr uint8_t PzemRx = 16;
constexpr uint8_t PzemTx = 17;

constexpr uint8_t LcdRs = 25;
constexpr uint8_t LcdEnable = 33;
constexpr uint8_t LcdD4 = 32;
constexpr uint8_t LcdD5 = 26;
constexpr uint8_t LcdD6 = 27;
constexpr uint8_t LcdD7 = 14;

constexpr uint8_t RtcSda = 21;
constexpr uint8_t RtcScl = 22;

constexpr uint8_t StatusLed = 15;
constexpr uint8_t powerLED = 2;  // Onboard ESP32 LED, active HIGH.
constexpr uint8_t FactoryResetButton = 4;  // Momentary button from GPIO to GND.
}  // namespace Pins
