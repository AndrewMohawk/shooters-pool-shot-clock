/*
 * SHOOTERS pool shot/game clock for Seeed XIAO ESP32-C3 and ESP32-C6.
 *
 * Large display logic is 3.3 V; its LED segment rail is separately 12 V.
 * The NULLLAB VK16K33 display is 5 V and requires a bidirectional I2C level
 * shifter unless its pull-ups have been verified safe for 3.3 V. Never connect
 * 5 V or 12 V to a XIAO GPIO. Disconnect the internal converter before using
 * laptop USB unless the installation has a deliberate safe power path.
 */

#include <Arduino.h>
#include <IRremote.hpp>
#include <Preferences.h>
#include <Wire.h>
#include <esp_arduino_version.h>
#include <esp_timer.h>
#include <esp_random.h>

#include "BluetoothControl.h"
#include "ClockCore.h"
#include "Config.h"
#include "Hardware.h"
#include "FirmwareUpdate.h"

#if !defined(ARDUINO_XIAO_ESP32C3) && !defined(ARDUINO_XIAO_ESP32C6)
#error "Select the matching XIAO_ESP32C3 or XIAO_ESP32C6 board before compiling."
#endif

#if ESP_ARDUINO_VERSION_MAJOR < 3
#error "Install Espressif Arduino-ESP32 core 3.x or newer."
#endif

namespace {

shooters::ShotClock shotClock(config::kDefaultShotSeconds);
shooters::GameClock gameClock;
shooters::GameHistory gameHistory;
shooters::FirmwareHold updateHold(config::kFirmwareHoldUs, config::kIrHoldReleaseTimeoutUs);
bool updateRequested = false;
shooters::DebouncedButton button(config::kButtonDebounceUs, config::kButtonHoldUs,
                                 config::kButtonSleepHoldUs);
shooters::ShotDigits shotDigits(
    config::kDigitDataPin, config::kDigitClockPin, config::kDigitLatchPin,
    config::kDigitPwmPin, config::kReverseDigitOrder);
shooters::GameDisplay gameDisplay(Wire, config::kGameI2cAddress,
                                  config::kGameBrightness);
Preferences preferences;

struct RuntimeSettings {
  bool expiryFlash = true;
  bool resetFlash = true;
  uint8_t shotBrightness = 100;
  uint8_t gameBrightness = config::kGameBrightness;
  uint16_t autoSleepMinutes = 0;
  uint8_t animation = shooters::kRandomAnimation;
};

RuntimeSettings settings;
shooters::WelcomeMessage welcome;
shooters::IdleRotation idleRotation;
uint64_t animationStartUs = 0;

enum class LearnTarget : uint8_t { None, Shot, Game, Reset };
LearnTarget learnTarget = LearnTarget::None;

struct LearnedKey {
  uint64_t value = 0;
  bool valid = false;
};

LearnedKey shotKey;
LearnedKey gameKey;
LearnedKey resetKey;

char serialLine[96] = {0};
size_t serialLength = 0;
int diagnosticValue = -1;
uint64_t diagnosticUntilUs = 0;
uint64_t lastGameRefreshUs = 0;
uint64_t lastGameRetryUs = 0;
uint8_t buttonTestDigit = 0;
bool resetFlashActive = false;
uint64_t resetFlashStartedUs = 0;
bool welcomeActive = false;
uint64_t welcomeStartUs = 0;
int lastWelcomeFrame = -1;
bool sleepMode = false;
bool sleepWakeButtonArmed = false;
bool sleepWakeIrArmed = true;
uint64_t sleepWakeIrLastFrameUs = 0;
bool irResetHoldActive = false;
bool irResetTriggered = false;
uint64_t irResetHoldStartedUs = 0;
uint64_t irResetLastFrameUs = 0;
bool buttonPressStartedGame = false;
uint64_t lastActivityUs = 0;
uint64_t lastBlePublishUs = 0;
char lastBleState[192] = {0};

uint64_t nowMicros() {
  return static_cast<uint64_t>(esp_timer_get_time());
}

const char* shotStateName() {
  switch (shotClock.state()) {
    case shooters::ShotState::Ready: return "ready";
    case shooters::ShotState::Running: return "running";
    case shooters::ShotState::Paused: return "paused";
    case shooters::ShotState::Expired: return "expired";
  }
  return "unknown";
}

const char* gameStateName() {
  switch (gameClock.state()) {
    case shooters::GameState::Idle: return "idle";
    case shooters::GameState::Running: return "running";
    case shooters::GameState::Paused: return "paused";
  }
  return "unknown";
}

bool parseWelcome(const char* value, shooters::WelcomeMessage& result) {
  if (strlen(value) < 5 || value[3] != ':' ||
      !isDigit(value[0]) || !isDigit(value[1]) || !isDigit(value[2])) return false;
  return result.set(value + 4, atoi(value));
}

void loadRuntimeSettings() {
  parseWelcome(preferences.getString("welcome", "").c_str(), welcome);
  welcome.layout();
  settings.expiryFlash = preferences.getBool("exp_flash", true);
  settings.resetFlash = preferences.getBool("reset_flash", true);
  settings.shotBrightness = preferences.getUChar("shot_bright", 100);
  settings.gameBrightness =
      preferences.getUChar("game_bright", config::kGameBrightness);
  settings.autoSleepMinutes = preferences.getUShort("auto_sleep", 0);
  settings.animation = preferences.getUChar("animation", shooters::kRandomAnimation);
  if (settings.animation > shooters::kRandomAnimation) settings.animation = shooters::kRandomAnimation;

  if (settings.shotBrightness > 100) settings.shotBrightness = 100;
  if (settings.gameBrightness > 15) settings.gameBrightness = 15;
  if (settings.autoSleepMinutes > 240) settings.autoSleepMinutes = 240;
}

void loadGameHistory() {
  shooters::GameHistorySnapshot snapshot;
  const size_t storedLength = preferences.getBytesLength("game_history");
  if (storedLength == sizeof(snapshot) &&
      preferences.getBytes("game_history", &snapshot, sizeof(snapshot)) ==
          sizeof(snapshot) &&
      gameHistory.restore(snapshot)) {
    return;
  }
  gameHistory.clear();
}

bool saveGameHistory() {
  const shooters::GameHistorySnapshot& snapshot = gameHistory.snapshot();
  return preferences.putBytes("game_history", &snapshot, sizeof(snapshot)) ==
         sizeof(snapshot);
}

void publishBleConfig(bool notify = true) {
  char value[192];
  snprintf(value, sizeof(value),
           "{\"duration\":%u,\"expiryFlash\":%s,\"resetFlash\":%s,"
           "\"shotBrightness\":%u,\"gameBrightness\":%u,"
           "\"autoSleepMinutes\":%u,\"welcome\":\"%s\",\"scrollMs\":%u,\"anim\":%u}",
           shotClock.durationSeconds(), settings.expiryFlash ? "true" : "false",
           settings.resetFlash ? "true" : "false", settings.shotBrightness,
           settings.gameBrightness, settings.autoSleepMinutes, welcome.text, welcome.intervalMs,
           settings.animation);
  bluetooth_control::publishConfig(value, notify);
}

void publishBleState(uint64_t nowUs, bool force = false) {
  char value[192];
  snprintf(value, sizeof(value),
           "{\"shot\":\"%s\",\"remaining\":%u,\"game\":\"%s\","
           "\"gameSeconds\":%u,\"sleep\":%s,\"gameDetected\":%s}",
           shotStateName(), shotClock.displayedSeconds(nowUs), gameStateName(),
           gameClock.elapsedSeconds(nowUs), sleepMode ? "true" : "false",
           gameDisplay.present() ? "true" : "false");
  if (!force && strcmp(value, lastBleState) == 0) return;
  strncpy(lastBleState, value, sizeof(lastBleState) - 1);
  lastBleState[sizeof(lastBleState) - 1] = '\0';
  bluetooth_control::publishState(value, true);
}

void publishBleHistory(bool notify = true) {
  char value[256];
  int written = snprintf(
      value, sizeof(value),
      "{\"completedGames\":%lu,\"totalSeconds\":%llu,"
      "\"averageSeconds\":%u,\"lastGameSeconds\":%u,\"recentSeconds\":[",
      static_cast<unsigned long>(gameHistory.completedGames()),
      static_cast<unsigned long long>(gameHistory.totalSeconds()),
      gameHistory.averageSeconds(), gameHistory.lastGameSeconds());
  if (written < 0 || static_cast<size_t>(written) >= sizeof(value)) return;

  size_t used = static_cast<size_t>(written);
  for (size_t index = 0; index < gameHistory.recentCount(); ++index) {
    written = snprintf(value + used, sizeof(value) - used, "%s%u",
                       index == 0 ? "" : ",",
                       gameHistory.recentSeconds(index));
    if (written < 0 || static_cast<size_t>(written) >= sizeof(value) - used) return;
    used += static_cast<size_t>(written);
  }
  if (used + 3 > sizeof(value)) return;
  value[used++] = ']';
  value[used++] = '}';
  value[used] = '\0';
  bluetooth_control::publishHistory(value, notify);
}

bool recordCurrentGame(uint64_t nowUs) {
  if (gameClock.state() == shooters::GameState::Idle) return false;
  const uint16_t elapsedSeconds = gameClock.elapsedSeconds(nowUs);
  if (!gameHistory.record(elapsedSeconds)) return false;

  if (!saveGameHistory()) {
    Serial.println("game history save failed");
  }
  Serial.printf("recorded game #%lu: %u seconds (average %u seconds)\n",
                static_cast<unsigned long>(gameHistory.completedGames()),
                elapsedSeconds, gameHistory.averageSeconds());
  publishBleHistory(true);
  return true;
}

void markActivity(uint64_t nowUs) { lastActivityUs = nowUs; }

void beginWelcome(uint64_t nowUs) {
  welcomeActive = !config::kButtonDigitTestMode;
  welcomeStartUs = nowUs;
  animationStartUs = nowUs;
  if (settings.animation == shooters::kRandomAnimation) idleRotation.next(esp_random());
  lastWelcomeFrame = -1;
}

bool renderWelcome(uint64_t nowUs) {
  if (!welcomeActive) return false;
  const uint64_t elapsed = nowUs - welcomeStartUs;
  const size_t frame = (elapsed / (welcome.intervalMs * 1000ULL)) % welcome.frames;
  if (shotClock.state() != shooters::ShotState::Ready ||
      gameClock.state() != shooters::GameState::Idle) {
    welcomeActive = false;
    gameDisplay.showTime(gameClock.elapsedSeconds(nowUs), true);
    return false;
  }
  uint8_t effect = settings.animation;
  if (effect == shooters::kRandomAnimation) {
    if (nowUs - animationStartUs >= shooters::kAnimationIntervalUs) {
      idleRotation.next(esp_random());
      animationStartUs = nowUs;
    }
    effect = idleRotation.current();
  }
  if (diagnosticValue < 0)
    shotDigits.showIdle(effect, nowUs - animationStartUs, shotClock.durationSeconds());
  if (lastWelcomeFrame != static_cast<int>(frame)) {
    lastWelcomeFrame = frame;
    gameDisplay.showLetters(welcome.columns + frame);
  }
  return true;
}

void resetAllToIdle(uint64_t nowUs, bool forceDisplay = true,
                    bool recordGame = true) {
  if (recordGame) recordCurrentGame(nowUs);
  shotClock.cancel();
  gameClock.reset();
  diagnosticValue = -1;
  resetFlashActive = false;
  beginWelcome(nowUs);
  if (forceDisplay && !sleepMode) {
    shotDigits.showNumber(shotClock.durationSeconds(), true);
    gameDisplay.showTime(0, true);
  }
  markActivity(nowUs);
}

void resetAllWithConfirmation(uint64_t nowUs, bool recordGame = true) {
  resetAllToIdle(nowUs, false, recordGame);
  if (settings.resetFlash) {
    resetFlashStartedUs = nowUs;
    resetFlashActive = true;
  } else {
    shotDigits.showNumber(shotClock.durationSeconds(), true);
    gameDisplay.showTime(0, true);
  }
}

void printHelp() {
  Serial.println("SHOOTERS commands:");
  Serial.println("  help                 show this list");
  Serial.println("  status               timer, display, and learned-key status");
  Serial.println("  welcome 190:MESSAGE  scroll interval (100-500 ms) and text");
  Serial.println("  history              completed-game average and recent times");
  Serial.println("  scan                 scan the I2C bus (GAME should be 0x70)");
  Serial.println("  digits NN            show NN on the large digits for 10 seconds");
  Serial.println("  digits off           end the large-digit diagnostic");
  Serial.println("  duration NN          save the next-shot duration (5..99 seconds)");
  Serial.println("  shot                 start/restart a shot and start GAME if idle");
  Serial.println("  cancel               cancel the shot timer");
  Serial.println("  game pause|resume|reset");
  Serial.println("  reset                reset both timers to ready/idle");
  Serial.println("  sleep | wake          control display sleep");
  Serial.println("  learn shot|game|reset  learn the next non-repeat IR frame");
  Serial.println("  learn cancel         leave learning mode");
}

void printStatus(uint64_t nowUs) {
  Serial.printf("shot=%s remaining=%u duration=%u; game=%s %02u:%02u; GAME@0x70=%s\n",
                shotStateName(), shotClock.displayedSeconds(nowUs),
                shotClock.durationSeconds(), gameStateName(),
                gameClock.elapsedSeconds(nowUs) / 60,
                gameClock.elapsedSeconds(nowUs) % 60,
                gameDisplay.present() ? "detected" : "missing");
  Serial.printf("IR learned: shot=%s game=%s reset=%s; digit_order=%s\n",
                shotKey.valid ? "yes" : "no", gameKey.valid ? "yes" : "no",
                resetKey.valid ? "yes" : "no",
                config::kReverseDigitOrder ? "reversed" : "normal");
  Serial.printf("button mode=%s\n",
                config::kButtonDigitTestMode ? "00..99 digit test" : "shot timer");
  Serial.printf("sleep=%s\n", sleepMode ? "yes" : "no");
  Serial.printf("welcome=%s frame=%d; firmware hold=15s (button or IR Next)\n",
                welcomeActive ? "yes" : "no", lastWelcomeFrame);
  Serial.printf("message=%s scrollMs=%u\n", welcome.text, welcome.intervalMs);
  Serial.printf("frame_dimming=%s blank_cycles=%lu BLE=%s\n",
                shotDigits.usesFrameDimming() ? "on" : "off",
                static_cast<unsigned long>(shotDigits.blankCycles()),
                bluetooth_control::connected ? "connected" : "disconnected");
  if (welcomeActive && !resetFlashActive && diagnosticValue < 0)
    Serial.printf("animation=%u effect=%u step=%lu\n", settings.animation,
                  settings.animation == shooters::kRandomAnimation ? idleRotation.current() : settings.animation,
                  static_cast<unsigned long>((nowUs - animationStartUs) / 95000ULL));
  Serial.printf("config: expiry_flash=%s reset_flash=%s shot_brightness=%u%% "
                "game_brightness=%u auto_sleep=%u min\n",
                settings.expiryFlash ? "on" : "off",
                settings.resetFlash ? "on" : "off", settings.shotBrightness,
                settings.gameBrightness, settings.autoSleepMinutes);
}

void printGameHistory() {
  Serial.printf("games=%lu total=%llu seconds average=%u seconds recent=",
                static_cast<unsigned long>(gameHistory.completedGames()),
                static_cast<unsigned long long>(gameHistory.totalSeconds()),
                gameHistory.averageSeconds());
  if (gameHistory.recentCount() == 0) {
    Serial.println("none");
    return;
  }
  for (size_t index = 0; index < gameHistory.recentCount(); ++index) {
    Serial.printf("%s%u", index == 0 ? "" : ",",
                  gameHistory.recentSeconds(index));
  }
  Serial.println();
}

void scanI2c() {
  unsigned count = 0;
  Serial.println("I2C scan:");
  for (uint8_t address = 1; address < 127; ++address) {
    Wire.beginTransmission(address);
    const uint8_t result = Wire.endTransmission();
    if (result == 0) {
      Serial.printf("  found 0x%02X%s\n", address,
                    address == config::kGameI2cAddress ? " (GAME)" : "");
      ++count;
    }
  }
  if (count == 0) Serial.println("  no I2C devices detected");
}

void startShot(uint64_t nowUs) {
  welcomeActive = false;
  lastGameRefreshUs = 0;
  resetFlashActive = false;
  diagnosticValue = -1;
  shotClock.start(nowUs);
  gameClock.startIfIdle(nowUs);
  markActivity(nowUs);
  Serial.println("shot started");
}

void toggleBothTimers(uint64_t nowUs) {
  const bool anythingRunning =
      shotClock.state() == shooters::ShotState::Running ||
      gameClock.state() == shooters::GameState::Running;
  const bool anythingPaused =
      shotClock.state() == shooters::ShotState::Paused ||
      gameClock.state() == shooters::GameState::Paused;

  if (anythingRunning) {
    shotClock.pause(nowUs);
    gameClock.pause(nowUs);
    markActivity(nowUs);
    Serial.println("shot and game paused");
  } else if (anythingPaused) {
    shotClock.resume(nowUs);
    gameClock.resume(nowUs);
    markActivity(nowUs);
    Serial.println("shot and game resumed");
  } else {
    Serial.println("Play/Pause ignored: start a shot with Next first");
  }
}

void enterSleepMode(bool waitForIrRelease = false, uint64_t nowUs = 0) {
  welcomeActive = false;
  shotClock.cancel();
  gameClock.reset();
  diagnosticValue = -1;
  resetFlashActive = false;
  sleepMode = true;
  sleepWakeButtonArmed = false;
  sleepWakeIrArmed = !waitForIrRelease;
  sleepWakeIrLastFrameUs = nowUs;
  shotDigits.blank(true);
  gameDisplay.sleep();
  Serial.println("display sleep entered");
}

void wakeFromSleep(bool startTimers, uint64_t nowUs) {
  sleepMode = false;
  gameDisplay.wake();
  shotClock.cancel();
  gameClock.reset();
  shotDigits.showNumber(shotClock.durationSeconds(), true);
  gameDisplay.showTime(0, true);
  markActivity(nowUs);
  if (startTimers) {
    startShot(nowUs);
    Serial.println("display sleep exited by button; timers started");
  } else {
    Serial.println("display sleep exited by IR; timers remain idle");
  }
}

void trackUpdateRemote(const IRData& data, uint64_t nowUs) {
  const bool next = (data.protocol == NEC || data.protocol == NEC2) &&
                    data.address == config::kIrRemoteAddress &&
                    data.command == config::kIrNextShotCommand &&
                    !(data.flags & (IRDATA_FLAGS_WAS_OVERFLOW | IRDATA_FLAGS_PARITY_FAILED));
  if (updateHold.irFrame(next, data.flags & IRDATA_FLAGS_IS_REPEAT, nowUs)) {
    updateRequested = true;
  }
}

bool validIrWakeFrame(uint64_t nowUs) {
  if (!IrReceiver.decode()) return false;
  const IRData data = IrReceiver.decodedIRData;
  trackUpdateRemote(data, nowUs);
  if (!sleepWakeIrArmed) {
    sleepWakeIrLastFrameUs = nowUs;
    IrReceiver.resume();
    return false;
  }
  const bool valid = data.protocol != UNKNOWN &&
                     (data.flags & (IRDATA_FLAGS_IS_REPEAT |
                                    IRDATA_FLAGS_WAS_OVERFLOW)) == 0 &&
                     (data.address != 0 || data.command != 0);
  IrReceiver.resume();
  return valid;
}

uint64_t irFingerprint(const IRData& data) {
  if (data.protocol == UNKNOWN) {
    return 0x8000000000000000ULL |
           (static_cast<uint64_t>(data.decodedRawData) & 0x7FFFFFFFFFFFFFFFULL);
  }
  return (static_cast<uint64_t>(static_cast<uint16_t>(data.protocol)) << 32) |
         (static_cast<uint64_t>(data.address) << 16) |
         static_cast<uint64_t>(data.command);
}

LearnedKey loadKey(const char* valueName, const char* validName) {
  LearnedKey key;
  key.value = preferences.getULong64(valueName, 0);
  key.valid = preferences.getBool(validName, false);
  return key;
}

void saveLearnedKey(LearnedKey& destination, const char* valueName,
                    const char* validName, uint64_t value) {
  destination.value = value;
  destination.valid = true;
  preferences.putULong64(valueName, value);
  preferences.putBool(validName, true);
}

void learnIrKey(uint64_t value) {
  switch (learnTarget) {
    case LearnTarget::Shot:
      saveLearnedKey(shotKey, "shot_key", "shot_valid", value);
      Serial.println("learned IR action: shot");
      break;
    case LearnTarget::Game:
      saveLearnedKey(gameKey, "game_key", "game_valid", value);
      Serial.println("learned IR action: game pause/resume");
      break;
    case LearnTarget::Reset:
      saveLearnedKey(resetKey, "reset_key", "reset_valid", value);
      Serial.println("learned IR action: game reset");
      break;
    case LearnTarget::None:
      return;
  }
  learnTarget = LearnTarget::None;
}

void handleIr(uint64_t nowUs) {
  if (irResetHoldActive &&
      nowUs - irResetLastFrameUs > config::kIrHoldReleaseTimeoutUs) {
    irResetHoldActive = false;
    irResetTriggered = false;
  }

  if (!IrReceiver.decode()) return;
  const IRData data = IrReceiver.decodedIRData;
  trackUpdateRemote(data, nowUs);
  const bool isRepeat = (data.flags & IRDATA_FLAGS_IS_REPEAT) != 0;
  const bool isConfiguredRemote =
      data.protocol == NEC && data.address == config::kIrRemoteAddress;

  if (isRepeat) {
    if (irResetHoldActive && isConfiguredRemote &&
        data.command == config::kIrFullResetCommand) {
      irResetLastFrameUs = nowUs;
      if (!irResetTriggered &&
          nowUs - irResetHoldStartedUs >= config::kIrResetHoldUs) {
        irResetTriggered = true;
        resetAllWithConfirmation(nowUs);
        Serial.println("shot and game reset by 3-second IR hold");
      }
    }
    IrReceiver.resume();
    return;
  }

  if ((data.flags & IRDATA_FLAGS_WAS_OVERFLOW) == 0) {
    const uint64_t value = irFingerprint(data);
    Serial.printf("IR protocol=%u address=0x%04X command=0x%04X key=0x%016llX\n",
                  static_cast<unsigned>(data.protocol), data.address, data.command,
                  static_cast<unsigned long long>(value));

    irResetHoldActive = false;
    irResetTriggered = false;

    if (isConfiguredRemote &&
        data.command == config::kIrFullResetCommand) {
      irResetHoldActive = true;
      irResetHoldStartedUs = nowUs;
      irResetLastFrameUs = nowUs;
      Serial.println("hold CH for 3 seconds to reset both timers");
    } else if (isConfiguredRemote &&
               data.command == config::kIrNextShotCommand) {
      startShot(nowUs);
      Serial.println("IR Next: next shot");
    } else if (isConfiguredRemote &&
               data.command == config::kIrGameToggleCommand) {
      toggleBothTimers(nowUs);
      Serial.println("IR Play/Pause");
    } else if (isConfiguredRemote &&
               data.command == config::kIrSleepCommand) {
      enterSleepMode(true, nowUs);
      Serial.println("IR Volume-: displays off");
    } else if (learnTarget != LearnTarget::None) {
      learnIrKey(value);
    } else if (shotKey.valid && value == shotKey.value) {
      startShot(nowUs);
    } else if (gameKey.valid && value == gameKey.value) {
      gameClock.toggle(nowUs);
      markActivity(nowUs);
      Serial.printf("game %s\n", gameStateName());
    } else if (resetKey.valid && value == resetKey.value) {
      resetAllToIdle(nowUs);
      Serial.println("shot and game reset");
    } else {
      Serial.println("IR action is not learned");
    }
  }
  IrReceiver.resume();
}

bool parseNumber(const char* text, unsigned& value) {
  if (text == nullptr || *text == '\0') return false;
  char* end = nullptr;
  const unsigned long parsed = strtoul(text, &end, 10);
  if (end == text || *end != '\0') return false;
  value = static_cast<unsigned>(parsed);
  return true;
}

bool saveWelcome(const char* payload, uint64_t nowUs) {
  shooters::WelcomeMessage next;
  if (!parseWelcome(payload, next)) {
    Serial.println("Invalid welcome message or speed");
    return false;
  }
  if (next.intervalMs != welcome.intervalMs || strcmp(next.text, welcome.text) != 0) {
    if (preferences.putString("welcome", payload) != strlen(payload)) {
      Serial.println("Welcome save failed");
      return false;
    }
    welcome = next;
    welcome.layout();
    if (welcomeActive) beginWelcome(nowUs);
  }
  markActivity(nowUs);
  return true;
}

void handleBleCommand(const char* command, uint64_t nowUs) {
  if (command == nullptr || *command == '\0') return;
  bool configChanged = false;

  if (strcmp(command, "s") == 0) {
    if (sleepMode) wakeFromSleep(true, nowUs);
    else startShot(nowUs);
  } else if (strcmp(command, "p") == 0) {
    if (sleepMode) wakeFromSleep(false, nowUs);
    toggleBothTimers(nowUs);
    Serial.println("BLE Play/Pause");
  } else if (strcmp(command, "r") == 0) {
    if (sleepMode) wakeFromSleep(false, nowUs);
    resetAllToIdle(nowUs);
    Serial.println("BLE full reset");
  } else if (strcmp(command, "z") == 0) {
    enterSleepMode();
  } else if (strcmp(command, "w") == 0) {
    if (sleepMode) wakeFromSleep(false, nowUs);
  } else if (strncmp(command, "m=", 2) == 0) {
    configChanged = saveWelcome(command + 2, nowUs);
  } else {
    const char* separator = strchr(command, '=');
    if (separator == nullptr) {
      Serial.printf("BLE unknown command: %s\n", command);
      return;
    }

    char key[4] = {0};
    const size_t keyLength = static_cast<size_t>(separator - command);
    if (keyLength == 0 || keyLength >= sizeof(key)) return;
    memcpy(key, command, keyLength);

    unsigned value = 0;
    if (!parseNumber(separator + 1, value)) return;

    if (strcmp(key, "d") == 0 && value >= config::kMinimumShotSeconds &&
        value <= config::kMaximumShotSeconds) {
      shotClock.setDuration(static_cast<uint8_t>(value));
      preferences.putUChar("duration", static_cast<uint8_t>(value));
      if (shotClock.state() == shooters::ShotState::Ready && !sleepMode) {
        shotDigits.showNumber(static_cast<uint8_t>(value), true);
      }
      configChanged = true;
    } else if (strcmp(key, "ef") == 0 && value <= 1) {
      settings.expiryFlash = value != 0;
      preferences.putBool("exp_flash", settings.expiryFlash);
      configChanged = true;
    } else if (strcmp(key, "rf") == 0 && value <= 1) {
      settings.resetFlash = value != 0;
      preferences.putBool("reset_flash", settings.resetFlash);
      configChanged = true;
    } else if (strcmp(key, "sb") == 0 && value <= 100) {
      settings.shotBrightness = static_cast<uint8_t>(value);
      preferences.putUChar("shot_bright", settings.shotBrightness);
      shotDigits.setBrightness(settings.shotBrightness);
      configChanged = true;
    } else if (strcmp(key, "gb") == 0 && value <= 15) {
      settings.gameBrightness = static_cast<uint8_t>(value);
      preferences.putUChar("game_bright", settings.gameBrightness);
      gameDisplay.setBrightness(settings.gameBrightness);
      configChanged = true;
    } else if (strcmp(key, "an") == 0 && value <= shooters::kRandomAnimation) {
      if (preferences.putUChar("animation", value) != 1) return;
      settings.animation = value;
      animationStartUs = nowUs;
      if (settings.animation == shooters::kRandomAnimation) idleRotation.next(esp_random());
      configChanged = true;
    } else if (strcmp(key, "as") == 0 && value <= 240) {
      settings.autoSleepMinutes = static_cast<uint16_t>(value);
      preferences.putUShort("auto_sleep", settings.autoSleepMinutes);
      configChanged = true;
    } else {
      Serial.printf("BLE rejected setting: %s\n", command);
      return;
    }

    markActivity(nowUs);
    Serial.printf("BLE saved setting: %s\n", command);
  }

  if (configChanged) publishBleConfig(true);
  publishBleState(nowUs, true);
}

void handleCommand(char* line, uint64_t nowUs) {
  if (strncmp(line, "an=", 3) == 0 || strncmp(line, "sb=", 3) == 0) {
    handleBleCommand(line, nowUs);
    return;
  }
  if (strncmp(line, "welcome ", 8) == 0) {
    if (saveWelcome(line + 8, nowUs)) publishBleConfig(true);
    return;
  }
  char* save = nullptr;
  char* command = strtok_r(line, " \t", &save);
  char* argument = strtok_r(nullptr, " \t", &save);
  if (command == nullptr) return;

  if (strcmp(command, "help") == 0) {
    printHelp();
  } else if (strcmp(command, "status") == 0) {
    printStatus(nowUs);
  } else if (strcmp(command, "history") == 0) {
    printGameHistory();
  } else if (strcmp(command, "scan") == 0) {
    scanI2c();
  } else if (strcmp(command, "shot") == 0) {
    startShot(nowUs);
  } else if (strcmp(command, "cancel") == 0) {
    shotClock.cancel();
    diagnosticValue = -1;
    markActivity(nowUs);
    Serial.println("shot cancelled");
  } else if (strcmp(command, "reset") == 0) {
    if (sleepMode) wakeFromSleep(false, nowUs);
    resetAllToIdle(nowUs);
    Serial.println("both timers reset");
  } else if (strcmp(command, "sleep") == 0) {
    enterSleepMode();
  } else if (strcmp(command, "wake") == 0) {
    if (sleepMode) wakeFromSleep(false, nowUs);
  } else if (strcmp(command, "duration") == 0) {
    unsigned value = 0;
    if (!parseNumber(argument, value) || value < config::kMinimumShotSeconds ||
        value > config::kMaximumShotSeconds) {
      Serial.printf("duration must be %u..%u\n", config::kMinimumShotSeconds,
                    config::kMaximumShotSeconds);
      return;
    }
    shotClock.setDuration(static_cast<uint8_t>(value));
    preferences.putUChar("duration", static_cast<uint8_t>(value));
    if (shotClock.state() == shooters::ShotState::Ready) diagnosticValue = -1;
    markActivity(nowUs);
    publishBleConfig(true);
    Serial.printf("saved duration=%u seconds\n", value);
  } else if (strcmp(command, "digits") == 0) {
    if (argument != nullptr && strcmp(argument, "off") == 0) {
      diagnosticValue = -1;
      Serial.println("digit diagnostic ended");
      return;
    }
    unsigned value = 0;
    if (!parseNumber(argument, value) || value > 99) {
      Serial.println("digits requires 0..99 or off");
      return;
    }
    diagnosticValue = static_cast<int>(value);
    diagnosticUntilUs = nowUs + config::kDigitDiagnosticUs;
    shotDigits.showNumber(static_cast<uint8_t>(value), true);
    Serial.printf("large digits=%02u for 10 seconds\n", value);
  } else if (strcmp(command, "game") == 0) {
    if (argument != nullptr && strcmp(argument, "pause") == 0) {
      gameClock.pause(nowUs);
    } else if (argument != nullptr && strcmp(argument, "resume") == 0) {
      gameClock.resume(nowUs);
    } else if (argument != nullptr && strcmp(argument, "reset") == 0) {
      recordCurrentGame(nowUs);
      gameClock.reset();
      if (shotClock.state() == shooters::ShotState::Ready) beginWelcome(nowUs);
    } else {
      Serial.println("game requires pause, resume, or reset");
      return;
    }
    markActivity(nowUs);
    Serial.printf("game %s\n", gameStateName());
  } else if (strcmp(command, "learn") == 0) {
    if (argument != nullptr && strcmp(argument, "shot") == 0) {
      learnTarget = LearnTarget::Shot;
    } else if (argument != nullptr && strcmp(argument, "game") == 0) {
      learnTarget = LearnTarget::Game;
    } else if (argument != nullptr && strcmp(argument, "reset") == 0) {
      learnTarget = LearnTarget::Reset;
    } else if (argument != nullptr && strcmp(argument, "cancel") == 0) {
      learnTarget = LearnTarget::None;
      Serial.println("IR learning cancelled");
      return;
    } else {
      Serial.println("learn requires shot, game, reset, or cancel");
      return;
    }
    Serial.println("press the desired remote button once");
  } else {
    Serial.println("unknown command; type help");
  }
}

void readSerial(uint64_t nowUs) {
  while (Serial.available() > 0) {
    const char character = static_cast<char>(Serial.read());
    if (character == '\r') continue;
    if (character == '\n') {
      serialLine[serialLength] = '\0';
      handleCommand(serialLine, nowUs);
      serialLength = 0;
    } else if (serialLength + 1 < sizeof(serialLine)) {
      serialLine[serialLength++] = character;
    } else {
      serialLength = 0;
      Serial.println("command too long");
    }
  }
}

void updateDisplays(uint64_t nowUs) {
  if (diagnosticValue >= 0 && nowUs >= diagnosticUntilUs) {
    diagnosticValue = -1;
    Serial.println("digit diagnostic ended");
  }

  if (resetFlashActive) {
    const uint64_t elapsedUs = nowUs - resetFlashStartedUs;
    if (elapsedUs < config::kResetFlashDurationUs) {
      const bool visible =
          ((elapsedUs / config::kResetFlashHalfPeriodUs) & 1ULL) == 0;
      if (visible) {
        shotDigits.showNumber(shotClock.durationSeconds());
        gameDisplay.showTime(0);
      } else {
        shotDigits.blank();
        gameDisplay.blank();
      }
      return;
    }
    resetFlashActive = false;
    beginWelcome(nowUs);
  }

  if (!gameDisplay.present() && nowUs - lastGameRetryUs >= config::kGameRetryUs) {
    const bool detected = gameDisplay.begin();
    Serial.printf("GAME at 0x70: %s\n", detected ? "detected" : "not detected");
    lastGameRetryUs = nowUs;
    lastWelcomeFrame = -1;
  }
  if (renderWelcome(nowUs)) return;

  if (diagnosticValue < 0) {
    const bool visible = shotClock.state() != shooters::ShotState::Expired ||
                         !settings.expiryFlash ||
                         shotClock.displayVisible(
                             nowUs, config::kShotBlinkHalfPeriodUs,
                             config::kShotExpiryFlashDurationUs);
    if (visible) {
      shotDigits.showNumber(shotClock.displayedSeconds(nowUs));
    } else {
      shotDigits.blank();
    }
  }

  if (nowUs - lastGameRefreshUs >= config::kGameRefreshUs) {
    gameDisplay.showTime(gameClock.elapsedSeconds(nowUs));
    lastGameRefreshUs = nowUs;
  }

}

}  // namespace

void setup() {
  Serial.begin(config::kSerialBaud);

  shotDigits.begin();
  pinMode(config::kButtonPin, INPUT_PULLUP);
  const uint64_t bootUs = nowMicros();
  button.begin(digitalRead(config::kButtonPin) == LOW, bootUs);

  preferences.begin("shooters", false);
  loadRuntimeSettings();
  loadGameHistory();
  uint8_t duration = preferences.getUChar("duration", config::kDefaultShotSeconds);
  if (duration < config::kMinimumShotSeconds || duration > config::kMaximumShotSeconds) {
    duration = config::kDefaultShotSeconds;
  }
  shotClock.setDuration(duration);
  shotKey = loadKey("shot_key", "shot_valid");
  gameKey = loadKey("game_key", "game_valid");
  resetKey = loadKey("reset_key", "reset_valid");
  shotDigits.setBrightness(settings.shotBrightness);

  Wire.begin(config::kI2cSdaPin, config::kI2cSclPin);
  Wire.setClock(100000);
  gameDisplay.setBrightness(settings.gameBrightness);
  const bool gameDetected = gameDisplay.begin();

  IrReceiver.begin(config::kIrReceivePin, DISABLE_LED_FEEDBACK);
  if (config::kButtonDigitTestMode) shotDigits.showNumber(0, true);

  bluetooth_control::begin();
  publishBleConfig(false);
  publishBleState(bootUs, true);
  publishBleHistory(false);

  Serial.println();
  Serial.printf("SHOOTERS XIAO %s ready\n", ESP.getChipModel());
  Serial.printf("GAME at 0x70: %s\n", gameDetected ? "detected" : "not detected");
  Serial.printf("shot duration=%u seconds; type help\n", shotClock.durationSeconds());
  if (config::kButtonDigitTestMode) {
    Serial.println("BUTTON TEST MODE: each press shows 11, 22, ... 99, 00");
  }
  printStatus(bootUs);
  lastGameRefreshUs = bootUs;
  lastGameRetryUs = bootUs;
  lastActivityUs = bootUs;
  lastBlePublishUs = bootUs;
  beginWelcome(nowMicros());
  firmware_update::confirmBoot();
}

void loop() {
  uint64_t nowUs = nowMicros();
  // Keep sampling even while the displays are asleep or the button was down at boot.
  if (updateRequested || updateHold.button(digitalRead(config::kButtonPin) == LOW, nowUs)) {
    Serial.println("Entering Shooters Wi-Fi update mode");
    IrReceiver.stop();
    gameDisplay.sleep();
    shotDigits.setBrightness(100);
    shotDigits.showUpdate();
    BLEDevice::deinit();
    firmware_update::run(shotDigits, gameDisplay, config::kButtonPin);
    return;
  }
  bluetooth_control::loop();

  if (sleepMode) {
    while (Serial.available() > 0) Serial.read();

    char bleCommand[32];
    if (bluetooth_control::takeCommand(bleCommand, sizeof(bleCommand))) {
      handleBleCommand(bleCommand, nowUs);
      if (!sleepMode) {
        delay(1);
        return;
      }
    }

    const bool rawPressed = digitalRead(config::kButtonPin) == LOW;
    if (!rawPressed) {
      sleepWakeButtonArmed = true;
    } else if (sleepWakeButtonArmed) {
      wakeFromSleep(true, nowUs);
      delay(1);
      return;
    }

    if (!sleepWakeIrArmed &&
        nowUs - sleepWakeIrLastFrameUs > config::kIrHoldReleaseTimeoutUs) {
      sleepWakeIrArmed = true;
    }
    if (validIrWakeFrame(nowUs)) {
      wakeFromSleep(false, nowUs);
    }
    if (nowUs - lastBlePublishUs >= 500000ULL) {
      publishBleState(nowUs);
      lastBlePublishUs = nowUs;
    }
    delay(1);
    return;
  }

  readSerial(nowUs);
  handleIr(nowUs);
  if (sleepMode) {
    publishBleState(nowUs, true);
    delay(1);
    return;
  }

  char bleCommand[32];
  if (bluetooth_control::takeCommand(bleCommand, sizeof(bleCommand))) {
    handleBleCommand(bleCommand, nowUs);
    if (sleepMode) {
      publishBleState(nowUs, true);
      delay(1);
      return;
    }
  }

  nowUs = nowMicros();
  const shooters::ButtonEvents events =
      button.update(digitalRead(config::kButtonPin) == LOW, nowUs);
  if (events.pressed && config::kButtonDigitTestMode) {
    buttonTestDigit = static_cast<uint8_t>((buttonTestDigit + 1U) % 10U);
    diagnosticValue = static_cast<int>(buttonTestDigit * 11U);
    diagnosticUntilUs = ~0ULL;
    shotDigits.showNumber(static_cast<uint8_t>(diagnosticValue), true);
    Serial.printf("button digit test=%u%u\n", buttonTestDigit, buttonTestDigit);
  } else if (events.pressed) {
    buttonPressStartedGame = gameClock.state() == shooters::GameState::Idle;
    startShot(nowUs);
  }
  if (events.longHold && !config::kButtonDigitTestMode) {
    resetAllWithConfirmation(nowUs, !buttonPressStartedGame);
    buttonPressStartedGame = false;
    Serial.println("shot and game reset by 3-second hold");
  }
  if (events.sleepHold && !config::kButtonDigitTestMode) {
    buttonPressStartedGame = false;
    enterSleepMode();
    delay(1);
    return;
  }

  shotClock.tick(nowUs);
  updateDisplays(nowUs);

  if (settings.autoSleepMinutes > 0 &&
      shotClock.state() == shooters::ShotState::Ready &&
      gameClock.state() == shooters::GameState::Idle) {
    const uint64_t timeoutUs =
        static_cast<uint64_t>(settings.autoSleepMinutes) * 60ULL * 1000000ULL;
    if (nowUs - lastActivityUs >= timeoutUs) enterSleepMode();
  }

  if (nowUs - lastBlePublishUs >= 250000ULL) {
    publishBleState(nowUs);
    lastBlePublishUs = nowUs;
  }
  delay(1);
}
