#pragma once

#include <Arduino.h>
#include <Wire.h>
#include <atomic>
#include <esp_timer.h>

namespace shooters {

constexpr uint8_t kSevenSegmentDigits[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};

class ShotDigits {
 public:
  ShotDigits(uint8_t dataPin, uint8_t clockPin, uint8_t latchPin,
             uint8_t pwmPin, bool reverseOrder)
      : dataPin_(dataPin), clockPin_(clockPin), latchPin_(latchPin),
        pwmPin_(pwmPin), reverseOrder_(reverseOrder) {}

  void begin() {
    digitalWrite(dataPin_, LOW);
    digitalWrite(clockPin_, LOW);
    digitalWrite(latchPin_, LOW);
    pinMode(dataPin_, OUTPUT);
    pinMode(clockPin_, OUTPUT);
    pinMode(latchPin_, OUTPUT);
    if (pwmPin_ == 0xFF) {
      latchFrame(0);
      esp_timer_create_args_t args = {};
      args.name = "shot-digits";
      args.dispatch_method = ESP_TIMER_TASK;
      args.arg = this;
      args.callback = [](void* arg) { static_cast<ShotDigits*>(arg)->refresh(); };
      if (esp_timer_create(&args, &refreshTimer_) == ESP_OK) {
        if (esp_timer_start_once(refreshTimer_, kPeriodUs) == ESP_OK) return;
        esp_timer_delete(refreshTimer_);
        refreshTimer_ = nullptr;
      }
      Serial.println("Shot dimming unavailable; using direct output");
      return;
    }
    digitalWrite(pwmPin_, LOW);
    pinMode(pwmPin_, OUTPUT);
    pwmReady_ = ledcAttach(pwmPin_, 1000, 8);
    setBrightness(100);
    writeRaw(0, 0, true);
  }

  void setBrightness(uint8_t percent) {
    if (percent > 100) percent = 100;
    brightnessPercent_ = percent;
    if (pwmPin_ == 0xFF) return;
    if (pwmReady_) {
      const uint32_t duty = (255U * percent + 50U) / 100U;
      ledcWrite(pwmPin_, duty);
    } else {
      digitalWrite(pwmPin_, percent == 0 ? LOW : HIGH);
    }
  }

  uint8_t brightness() const { return brightnessPercent_; }
  bool usesFrameDimming() const { return refreshTimer_ != nullptr; }
  uint32_t blankCycles() const { return blankCycles_.load(); }

  void showUpdate() { writeRaw(0x3E, 0x73, true); }  // U P

  void showIdle(uint8_t animation, uint64_t elapsedUs, uint8_t duration) {
    const uint32_t step = elapsedUs / 95000ULL;
    constexpr uint8_t ring[] = {0x03, 0x06, 0x0C, 0x18, 0x30, 0x21};
    switch (animation) {
      case 1: {  // One continuous trail around the perimeter of both digits.
        constexpr uint16_t path[] = {0x0100,0x0001,0x0002,0x0004,0x0008,0x0800,0x1000,0x2000};
        const uint16_t pair = path[step % 8] | path[(step + 1) % 8] | path[(step + 2) % 8];
        writeRaw(pair >> 8, pair & 255, false);
        break;
      }
      case 2: {  // Two horizontal bars bounce in opposite directions.
        constexpr uint8_t bars[] = {0x01,0x40,0x08,0x40};
        writeRaw(bars[(step / 2) % 4], bars[(step / 2 + 2) % 4], false);
        break;
      }
      case 3: {  // Build up both figures, then unwind.
        const unsigned pos = step % 12;
        const uint8_t mask = (1U << (1 + (pos <= 6 ? pos : 12 - pos))) - 1;
        writeRaw(mask, mask, false);
        break;
      }
      case 4: showNumber(duration); break;
      case 5: blank(); break;
      default: writeRaw(ring[step % 6], ring[5 - step % 6], false); break;
    }
  }

  void showNumber(uint8_t value, bool force = false) {
    if (value > 99) value = 99;
    writeRaw(kSevenSegmentDigits[value / 10],
             kSevenSegmentDigits[value % 10], force);
  }

  void blank(bool force = false) { writeRaw(0, 0, force); }

 private:
  // The timer task alone clocks both registers when no PWM pin is available.
  // Send one complete frame at each transition, keeping the two digits in sync.
  static constexpr uint32_t kPeriodUs = 4000;
  void refresh() {
    const uint32_t target = requestedFrame_.load();
    const uint32_t percent = brightnessPercent_.load();
    const bool dim = (target & 0xFFFF) && percent > 0 && percent < 100;
    const bool blankPhase = dim && nextBlank_;
    const uint32_t frame = (blankPhase || !percent) ? 0 : target;
    if (frame != displayedFrame_) {
      latchFrame(static_cast<uint16_t>(frame));
      displayedFrame_ = frame;
      if (blankPhase) ++blankCycles_;
    }
    nextBlank_ = dim && !blankPhase;
    const uint32_t onUs = kPeriodUs * percent / 100;
    const uint32_t waitUs = !dim ? kPeriodUs : (blankPhase ? kPeriodUs - onUs : onUs);
    esp_timer_start_once(refreshTimer_, waitUs);
  }

  void latchFrame(uint16_t frame) {
    digitalWrite(latchPin_, LOW);
    shiftOut(dataPin_, clockPin_, MSBFIRST, frame >> 8);
    shiftOut(dataPin_, clockPin_, MSBFIRST, frame & 0xFF);
    digitalWrite(latchPin_, HIGH);
  }

  void writeRaw(uint8_t left, uint8_t right, bool force) {
    if (!force && haveFrame_ && left == lastLeft_ && right == lastRight_) return;
    const uint16_t frame = reverseOrder_ ? (right << 8) | left : (left << 8) | right;
    if (refreshTimer_) {
      // The extra bit lets forced refreshes re-latch even an identical value.
      if (force) refreshBit_ ^= 0x10000;
      requestedFrame_ = frame | refreshBit_;
    } else {
      latchFrame(frame);
    }
    lastLeft_ = left;
    lastRight_ = right;
    haveFrame_ = true;
  }

  uint8_t dataPin_;
  uint8_t clockPin_;
  uint8_t latchPin_;
  uint8_t pwmPin_;
  bool reverseOrder_;
  bool pwmReady_ = false;
  esp_timer_handle_t refreshTimer_ = nullptr;
  std::atomic<uint32_t> requestedFrame_{0}, brightnessPercent_{100}, blankCycles_{0};
  uint32_t displayedFrame_ = 0, refreshBit_ = 0;
  bool nextBlank_ = false;
  bool haveFrame_ = false;
  uint8_t lastLeft_ = 0;
  uint8_t lastRight_ = 0;
};

class GameDisplay {
 public:
  GameDisplay(TwoWire& wire, uint8_t address, uint8_t brightness)
      : wire_(wire), address_(address), brightness_(brightness) {}

  bool begin() {
    present_ = probe();
    if (!present_) return false;
    command(0x21);  // oscillator on
    command(0x81);  // display on, blink off
    command(static_cast<uint8_t>(0xE0 | (brightness_ & 0x0F)));
    haveFrame_ = false;
    showTime(0, true);
    return present_;
  }

  bool probe() {
    wire_.beginTransmission(address_);
    return wire_.endTransmission() == 0;
  }

  void showTime(uint16_t totalSeconds, bool force = false) {
    if (!present_) return;
    if (totalSeconds > 5999) totalSeconds = 5999;
    if (!force && haveFrame_ && !showingBlank_ && totalSeconds == lastSeconds_) return;

    const uint8_t minutes = totalSeconds / 60;
    const uint8_t seconds = totalSeconds % 60;
    const uint16_t words[5] = {
        kSevenSegmentDigits[minutes / 10],
        kSevenSegmentDigits[minutes % 10],
        0x0002,  // genuine NULLLAB/Emakefun VK16K33 colon mapping
        kSevenSegmentDigits[seconds / 10],
        kSevenSegmentDigits[seconds % 10]};

    writeFrame(words);
    if (present_) {
      lastSeconds_ = totalSeconds;
      haveFrame_ = true;
      showingBlank_ = false;
    }
  }

  void showLetters(const uint8_t* letters) {
    if (!present_) return;
    const uint16_t words[5] = {letters[0], letters[1], 0, letters[2], letters[3]};
    writeFrame(words);
    haveFrame_ = false;  // The next time frame must restore the colon, even at 00:00.
  }

  void blank(bool force = false) {
    if (!present_) return;
    if (!force && haveFrame_ && showingBlank_) return;

    wire_.beginTransmission(address_);
    wire_.write(static_cast<uint8_t>(0x00));
    for (uint8_t i = 0; i < 10; ++i) wire_.write(static_cast<uint8_t>(0x00));
    present_ = wire_.endTransmission() == 0;
    if (present_) {
      haveFrame_ = true;
      showingBlank_ = true;
    }
  }

  void sleep() {
    if (!present_) return;
    command(0x80);  // display off; retain display RAM
    haveFrame_ = false;
  }

  void wake() {
    if (!present_) return;
    command(0x81);  // display on, blink off
    haveFrame_ = false;
    showingBlank_ = false;
  }

  void setBrightness(uint8_t brightness) {
    if (brightness > 15) brightness = 15;
    brightness_ = brightness;
    if (present_) command(static_cast<uint8_t>(0xE0 | brightness_));
  }

  uint8_t brightness() const { return brightness_; }

  bool present() const { return present_; }

 private:
  void writeFrame(const uint16_t (&words)[5]) {
    wire_.beginTransmission(address_);
    wire_.write(static_cast<uint8_t>(0x00));
    for (const auto word : words) {
      wire_.write(static_cast<uint8_t>(word));
      wire_.write(static_cast<uint8_t>(word >> 8));
    }
    present_ = wire_.endTransmission() == 0;
  }

  void command(uint8_t value) {
    wire_.beginTransmission(address_);
    wire_.write(value);
    present_ = wire_.endTransmission() == 0;
  }

  TwoWire& wire_;
  uint8_t address_;
  uint8_t brightness_;
  bool present_ = false;
  bool haveFrame_ = false;
  bool showingBlank_ = false;
  uint16_t lastSeconds_ = 0;
};

}  // namespace shooters
