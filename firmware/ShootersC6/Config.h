#pragma once

#include <stdint.h>
#include <pins_arduino.h>

namespace config {

// Use the printed XIAO pads. The C3 clock has the GAME leads reversed from the C6.
constexpr uint8_t kButtonPin = D1;      // arcade switch NO to GND
constexpr uint8_t kIrReceivePin = D2;   // receiver OUT, powered from 3V3
#if defined(ARDUINO_XIAO_ESP32C3)
constexpr uint8_t kDigitPwmPin = 0xFF;  // Five-pin digits: dim through the shift register.
constexpr uint8_t kI2cSdaPin = D5;      // GPIO7
constexpr uint8_t kI2cSclPin = D4;      // GPIO6
#else
constexpr uint8_t kDigitPwmPin = D3;    // Original C6 display has a PWM input.
constexpr uint8_t kI2cSdaPin = D4;      // GPIO22
constexpr uint8_t kI2cSclPin = D5;      // GPIO23
#endif
constexpr uint8_t kDigitClockPin = D8;  // 74HC595 SRCLK
constexpr uint8_t kDigitLatchPin = D9;  // 74HC595 RCLK
constexpr uint8_t kDigitDataPin = D10;  // 74HC595 SER

constexpr uint8_t kGameI2cAddress = 0x70;
constexpr uint8_t kGameBrightness = 14;  // VK16K33 range 0..15
constexpr uint32_t kSerialBaud = 115200;

// Common 21-key NEC remote, address 0x00.
constexpr uint16_t kIrRemoteAddress = 0x00;
constexpr uint16_t kIrGameToggleCommand = 0x43;  // Play/Pause
constexpr uint16_t kIrNextShotCommand = 0x40;    // Next
constexpr uint16_t kIrFullResetCommand = 0x46;   // CH
constexpr uint16_t kIrSleepCommand = 0x07;       // Volume-
constexpr uint64_t kIrResetHoldUs = 3000000ULL;
constexpr uint64_t kIrHoldReleaseTimeoutUs = 300000ULL;

constexpr uint8_t kDefaultShotSeconds = 30;
constexpr uint8_t kMinimumShotSeconds = 5;
constexpr uint8_t kMaximumShotSeconds = 99;
constexpr uint64_t kButtonDebounceUs = 20000ULL;
constexpr uint64_t kButtonHoldUs = 3000000ULL;
constexpr uint64_t kButtonSleepHoldUs = 8000000ULL;
constexpr uint64_t kFirmwareHoldUs = 15000000ULL;
static_assert(kFirmwareHoldUs > kButtonSleepHoldUs, "Update hold must follow sleep");
constexpr uint64_t kShotBlinkHalfPeriodUs = 250000ULL;  // two complete flashes/second
constexpr uint64_t kShotExpiryFlashDurationUs = 1000000ULL;
constexpr uint64_t kResetFlashDurationUs = 1000000ULL;
constexpr uint64_t kResetFlashHalfPeriodUs = 250000ULL;

// Bench diagnostic: each button press advances both large digits together
// through 00, 11, ... 99, then wraps to 00. Set false to restore the normal
// shot-clock button behavior.
constexpr bool kButtonDigitTestMode = false;

// The first byte shifted reaches the far digit. Change this to true only if
// the serial command `digits 12` is physically displayed as 21.
constexpr bool kReverseDigitOrder = false;

constexpr uint64_t kDigitDiagnosticUs = 10000000ULL;
constexpr uint64_t kGameRefreshUs = 100000ULL;
constexpr uint64_t kGameRetryUs = 5000000ULL;

constexpr int kPins[] = {
    kButtonPin, kIrReceivePin, kDigitPwmPin, kI2cSdaPin,
    kI2cSclPin, kDigitClockPin, kDigitLatchPin, kDigitDataPin};

constexpr bool pinIsUnique(unsigned i, unsigned j) {
  return j == 8 ? true : kPins[i] != kPins[j] && pinIsUnique(i, j + 1);
}

constexpr bool pinsAreUnique(unsigned i = 0) {
  return i == 8 ? true : pinIsUnique(i, i + 1) && pinsAreUnique(i + 1);
}

static_assert(pinsAreUnique(), "Two configured functions use the same GPIO");
static_assert(kMinimumShotSeconds >= 1 &&
                  kMinimumShotSeconds <= kDefaultShotSeconds &&
                  kDefaultShotSeconds <= kMaximumShotSeconds &&
                  kMaximumShotSeconds <= 99,
              "Shot duration must fit the two-digit display");
static_assert(kGameBrightness <= 15, "VK16K33 brightness must be 0..15");
static_assert(kButtonHoldUs > kButtonDebounceUs,
              "Hold duration must exceed debounce duration");
static_assert(kButtonSleepHoldUs > kButtonHoldUs,
              "Sleep hold must exceed reset hold duration");

}  // namespace config
