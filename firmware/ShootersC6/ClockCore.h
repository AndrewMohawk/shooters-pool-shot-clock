#pragma once

#include <stddef.h>
#include <stdint.h>

namespace shooters {

constexpr uint64_t kUsPerSecond = 1000000ULL;
constexpr uint64_t kMaximumGameSeconds = 99ULL * 60ULL + 59ULL;
constexpr size_t kGameHistoryCapacity = 20;
constexpr uint32_t kGameHistoryMagic = 0x53484748UL;  // "SHGH"
constexpr uint16_t kGameHistoryVersion = 1;

enum class ShotState : uint8_t { Ready, Running, Paused, Expired };

class ShotClock {
 public:
  explicit ShotClock(uint8_t durationSeconds) : durationSeconds_(durationSeconds) {}

  void setDuration(uint8_t seconds) { durationSeconds_ = seconds; }

  void start(uint64_t nowUs) {
    deadlineUs_ = nowUs + static_cast<uint64_t>(durationSeconds_) * kUsPerSecond;
    pausedRemainingUs_ = 0;
    state_ = ShotState::Running;
  }

  void cancel() {
    pausedRemainingUs_ = 0;
    state_ = ShotState::Ready;
  }

  void pause(uint64_t nowUs) {
    if (state_ != ShotState::Running) return;
    if (nowUs >= deadlineUs_) {
      pausedRemainingUs_ = 0;
      state_ = ShotState::Expired;
      return;
    }
    pausedRemainingUs_ = deadlineUs_ - nowUs;
    state_ = ShotState::Paused;
  }

  void resume(uint64_t nowUs) {
    if (state_ != ShotState::Paused) return;
    deadlineUs_ = nowUs + pausedRemainingUs_;
    state_ = ShotState::Running;
  }

  bool tick(uint64_t nowUs) {
    if (state_ == ShotState::Running && nowUs >= deadlineUs_) {
      state_ = ShotState::Expired;
      return true;
    }
    return false;
  }

  uint8_t displayedSeconds(uint64_t nowUs) const {
    if (state_ == ShotState::Ready) return durationSeconds_;
    if (state_ == ShotState::Expired) return 0;
    const uint64_t remainingUs = state_ == ShotState::Paused
                                     ? pausedRemainingUs_
                                     : nowUs < deadlineUs_ ? deadlineUs_ - nowUs : 0;
    const uint64_t seconds =
        remainingUs / kUsPerSecond + (remainingUs % kUsPerSecond != 0);
    return static_cast<uint8_t>(seconds);
  }

  bool displayVisible(uint64_t nowUs, uint64_t blinkHalfPeriodUs,
                      uint64_t blinkDurationUs) const {
    if (state_ != ShotState::Expired) return true;
    const uint64_t sinceExpiry = nowUs >= deadlineUs_ ? nowUs - deadlineUs_ : 0;
    if (sinceExpiry >= blinkDurationUs) return true;
    return ((sinceExpiry / blinkHalfPeriodUs) & 1ULL) == 0;
  }

  ShotState state() const { return state_; }
  uint8_t durationSeconds() const { return durationSeconds_; }

 private:
  ShotState state_ = ShotState::Ready;
  uint8_t durationSeconds_;
  uint64_t deadlineUs_ = 0;
  uint64_t pausedRemainingUs_ = 0;
};

enum class GameState : uint8_t { Idle, Running, Paused };

class GameClock {
 public:
  void startIfIdle(uint64_t nowUs) {
    if (state_ != GameState::Idle) return;
    runningSinceUs_ = nowUs;
    state_ = GameState::Running;
  }

  void pause(uint64_t nowUs) {
    if (state_ != GameState::Running) return;
    accumulatedUs_ = elapsedUs(nowUs);
    state_ = GameState::Paused;
  }

  void resume(uint64_t nowUs) {
    if (state_ == GameState::Idle) {
      startIfIdle(nowUs);
      return;
    }
    if (state_ != GameState::Paused) return;
    runningSinceUs_ = nowUs;
    state_ = GameState::Running;
  }

  void toggle(uint64_t nowUs) {
    if (state_ == GameState::Running) pause(nowUs);
    else resume(nowUs);
  }

  void reset() {
    state_ = GameState::Idle;
    accumulatedUs_ = 0;
    runningSinceUs_ = 0;
  }

  uint64_t elapsedUs(uint64_t nowUs) const {
    uint64_t value = accumulatedUs_;
    if (state_ == GameState::Running && nowUs >= runningSinceUs_) {
      value += nowUs - runningSinceUs_;
    }
    const uint64_t maximumUs = kMaximumGameSeconds * kUsPerSecond;
    return value > maximumUs ? maximumUs : value;
  }

  uint16_t elapsedSeconds(uint64_t nowUs) const {
    return static_cast<uint16_t>(elapsedUs(nowUs) / kUsPerSecond);
  }

  GameState state() const { return state_; }

 private:
  GameState state_ = GameState::Idle;
  uint64_t accumulatedUs_ = 0;
  uint64_t runningSinceUs_ = 0;
};

struct GameHistorySnapshot {
  uint32_t magic = kGameHistoryMagic;
  uint16_t version = kGameHistoryVersion;
  uint16_t recentCount = 0;
  uint16_t nextIndex = 0;
  uint16_t reserved = 0;
  uint32_t completedGames = 0;
  uint64_t totalSeconds = 0;
  uint16_t recentSeconds[kGameHistoryCapacity] = {};
};

class GameHistory {
 public:
  bool restore(const GameHistorySnapshot& candidate) {
    if (!valid(candidate)) {
      clear();
      return false;
    }
    snapshot_ = candidate;
    return true;
  }

  bool record(uint16_t seconds) {
    if (seconds == 0 || seconds > kMaximumGameSeconds ||
        snapshot_.completedGames == UINT32_MAX ||
        UINT64_MAX - snapshot_.totalSeconds < seconds) {
      return false;
    }

    snapshot_.recentSeconds[snapshot_.nextIndex] = seconds;
    snapshot_.nextIndex = static_cast<uint16_t>(
        (snapshot_.nextIndex + 1U) % kGameHistoryCapacity);
    if (snapshot_.recentCount < kGameHistoryCapacity) {
      ++snapshot_.recentCount;
    }
    ++snapshot_.completedGames;
    snapshot_.totalSeconds += seconds;
    return true;
  }

  void clear() { snapshot_ = GameHistorySnapshot{}; }

  uint16_t averageSeconds() const {
    if (snapshot_.completedGames == 0) return 0;
    return static_cast<uint16_t>(
        (snapshot_.totalSeconds + snapshot_.completedGames / 2U) /
        snapshot_.completedGames);
  }

  uint16_t recentSeconds(size_t newestOffset) const {
    if (newestOffset >= snapshot_.recentCount) return 0;
    const size_t index =
        (snapshot_.nextIndex + kGameHistoryCapacity - 1U - newestOffset) %
        kGameHistoryCapacity;
    return snapshot_.recentSeconds[index];
  }

  uint16_t lastGameSeconds() const { return recentSeconds(0); }
  uint16_t recentCount() const { return snapshot_.recentCount; }
  uint32_t completedGames() const { return snapshot_.completedGames; }
  uint64_t totalSeconds() const { return snapshot_.totalSeconds; }
  const GameHistorySnapshot& snapshot() const { return snapshot_; }

 private:
  static bool valid(const GameHistorySnapshot& candidate) {
    const uint32_t capacity = static_cast<uint32_t>(kGameHistoryCapacity);
    const uint32_t expectedRecentCount =
        candidate.completedGames < capacity ? candidate.completedGames : capacity;
    if (candidate.magic != kGameHistoryMagic ||
        candidate.version != kGameHistoryVersion ||
        candidate.recentCount > kGameHistoryCapacity ||
        candidate.nextIndex >= kGameHistoryCapacity ||
        candidate.recentCount != expectedRecentCount ||
        (candidate.recentCount < kGameHistoryCapacity &&
         candidate.nextIndex != candidate.recentCount)) {
      return false;
    }

    uint64_t minimumTotalSeconds =
        static_cast<uint64_t>(candidate.completedGames - candidate.recentCount);
    for (size_t index = 0; index < candidate.recentCount; ++index) {
      if (candidate.recentSeconds[index] == 0 ||
          candidate.recentSeconds[index] > kMaximumGameSeconds) {
        return false;
      }
      minimumTotalSeconds += candidate.recentSeconds[index];
    }
    const uint64_t maximumTotalSeconds =
        static_cast<uint64_t>(candidate.completedGames) * kMaximumGameSeconds;
    return candidate.totalSeconds >= minimumTotalSeconds &&
           candidate.totalSeconds <= maximumTotalSeconds;
  }

  GameHistorySnapshot snapshot_;
};

// IDs 0..3 are moving effects, 4 and 5 are static choices, and 6 shuffles.
constexpr uint8_t kRandomAnimation = 6;
constexpr uint64_t kAnimationIntervalUs = 4000000ULL;

class IdleRotation {
 public:
  uint8_t next(uint32_t draw) {
    if (!unused_) unused_ = 0x0F;
    // Only the first choice of a new round can match the previous effect.
    const uint8_t choices = unused_ & ~(1U << current_);
    unsigned index = draw % __builtin_popcount(choices);
    for (uint8_t i = 0; i < 4; ++i) {
      if ((choices & (1U << i)) && index-- == 0) {
        current_ = i;
        unused_ &= ~(1U << i);
        break;
      }
    }
    return current_;
  }
  uint8_t current() const { return current_; }

 private:
  uint8_t unused_ = 0;
  uint8_t current_ = 4;  // No previous moving effect at startup.
};

struct WelcomeMessage {
  static constexpr size_t kMax = 24;
  char text[kMax + 1] = "WELCOME SHOOTERS";
  uint16_t intervalMs = 190;

  bool set(const char* input, unsigned ms) {
    if (ms < 100 || ms > 500 || ms % 10 != 0) return false;
    size_t n = 0;
    bool visible = false;
    for (; input[n]; ++n) {
      const char c = input[n];
      if (n >= kMax || !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
          c == ' ' || c == '-')) return false;
      if (c != ' ') visible = true;
    }
    if (!visible) return false;
    for (size_t i = 0; i <= n; ++i) text[i] = input[i];
    intervalMs = ms;
    return true;
  }

  // Four columns of padding make a short pause between passes. The inside
  // strokes of the two-cell W and M are half-height, unlike two U or n glyphs.
  uint8_t columns[kMax * 2 + 8] = {};
  size_t frames = 0;
  void layout() {
    constexpr uint8_t glyphs[] = {
      0x77,0x7C,0x39,0x5E,0x79,0x71,0x3D,0x76,0x06,0x1E,0x75,0x38,0,
      0x54,0x3F,0x73,0x67,0x50,0x6D,0x78,0x3E,0x1C,0,0x76,0x6E,0x5B};
    constexpr uint8_t digits[] = {0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F};
    size_t n = 3;
    for (const char* s = text; *s; ++s) {
      const char c = *s;
      if (c == 'W' || c == 'M') {
        columns[n++] = c == 'W' ? 0x3C : 0x33;
        columns[n++] = c == 'W' ? 0x1E : 0x27;
      } else if (c >= 'A' && c <= 'Z') columns[n++] = glyphs[c - 'A'];
      else if (c >= '0' && c <= '9') columns[n++] = digits[c - '0'];
      else columns[n++] = c == '-' ? 0x40 : 0;
    }
    for (size_t i = 0; i < 5; ++i) columns[n++] = 0;
    frames = n - 3;
  }
};

// Tracked independently of the game so the 8-second sleep transition doesn't
// lose the start of a button hold. Remote repeats must follow a real Next frame.
class FirmwareHold {
 public:
  FirmwareHold(uint64_t thresholdUs, uint64_t repeatGapUs)
      : thresholdUs_(thresholdUs), repeatGapUs_(repeatGapUs) {}

  bool button(bool down, uint64_t nowUs) {
    if (down && !buttonDown_) buttonStart_ = nowUs;
    buttonDown_ = down;
    return down && nowUs - buttonStart_ >= thresholdUs_;
  }

  bool irFrame(bool next, bool repeat, uint64_t nowUs) {
    if (!next || !repeat) {
      trackingNext_ = next;
      nextStart_ = lastNext_ = nowUs;
      return false;
    }
    if (!trackingNext_ || nowUs - lastNext_ > repeatGapUs_) {
      trackingNext_ = false;
      return false;
    }
    lastNext_ = nowUs;
    return nowUs - nextStart_ >= thresholdUs_;
  }

 private:
  const uint64_t thresholdUs_, repeatGapUs_;
  bool buttonDown_ = false, trackingNext_ = false;
  uint64_t buttonStart_ = 0, nextStart_ = 0, lastNext_ = 0;
};

struct ButtonEvents {
  bool pressed = false;
  bool longHold = false;
  bool sleepHold = false;
};

class DebouncedButton {
 public:
  DebouncedButton(uint64_t debounceUs, uint64_t holdUs, uint64_t sleepHoldUs)
      : debounceUs_(debounceUs), holdUs_(holdUs), sleepHoldUs_(sleepHoldUs) {}

  void begin(bool rawPressed, uint64_t nowUs) {
    initialized_ = true;
    rawPressed_ = rawPressed;
    stablePressed_ = rawPressed;
    changedAtUs_ = nowUs;
    armed_ = !rawPressed;
  }

  ButtonEvents update(bool rawPressed, uint64_t nowUs) {
    ButtonEvents events;
    if (!initialized_) {
      begin(rawPressed, nowUs);
      return events;
    }

    if (rawPressed != rawPressed_) {
      rawPressed_ = rawPressed;
      changedAtUs_ = nowUs;
    }

    if (rawPressed_ != stablePressed_ && nowUs - changedAtUs_ >= debounceUs_) {
      stablePressed_ = rawPressed_;
      if (!stablePressed_) {
        armed_ = true;
        pressActive_ = false;
        holdSent_ = false;
        sleepHoldSent_ = false;
      } else if (armed_) {
        events.pressed = true;
        pressedAtUs_ = nowUs;
        pressActive_ = true;
        holdSent_ = false;
        sleepHoldSent_ = false;
      }
    }

    if (stablePressed_ && rawPressed_ && pressActive_ && !holdSent_ &&
        nowUs - pressedAtUs_ >= holdUs_) {
      events.longHold = true;
      holdSent_ = true;
    }
    if (stablePressed_ && rawPressed_ && pressActive_ && !sleepHoldSent_ &&
        nowUs - pressedAtUs_ >= sleepHoldUs_) {
      events.sleepHold = true;
      sleepHoldSent_ = true;
    }
    return events;
  }

 private:
  uint64_t debounceUs_;
  uint64_t holdUs_;
  uint64_t sleepHoldUs_;
  uint64_t changedAtUs_ = 0;
  uint64_t pressedAtUs_ = 0;
  bool initialized_ = false;
  bool rawPressed_ = false;
  bool stablePressed_ = false;
  bool armed_ = false;
  bool pressActive_ = false;
  bool holdSent_ = false;
  bool sleepHoldSent_ = false;
};

}  // namespace shooters
