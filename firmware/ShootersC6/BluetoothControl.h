#pragma once

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>

// Small BLE transport for the SHOOTERS control app. Bluetooth callbacks only
// copy data and set flags; all timer, display, Preferences and I2C work remains
// on Arduino's main loop.
namespace bluetooth_control {

constexpr char kDeviceName[] = "Shooters Pool Shot Clock";
constexpr char kServiceUuid[] = "8f26a6e0-1f2d-4f99-a6d3-73b4c2e10000";
constexpr char kCommandUuid[] = "8f26a6e0-1f2d-4f99-a6d3-73b4c2e10001";
constexpr char kStateUuid[] = "8f26a6e0-1f2d-4f99-a6d3-73b4c2e10002";
constexpr char kConfigUuid[] = "8f26a6e0-1f2d-4f99-a6d3-73b4c2e10003";
constexpr char kHistoryUuid[] = "8f26a6e0-1f2d-4f99-a6d3-73b4c2e10004";

BLEServer* server = nullptr;
BLECharacteristic* stateCharacteristic = nullptr;
BLECharacteristic* configCharacteristic = nullptr;
BLECharacteristic* historyCharacteristic = nullptr;
volatile bool connected = false;
bool previouslyConnected = false;
bool initialized = false;

portMUX_TYPE commandMux = portMUX_INITIALIZER_UNLOCKED;
char pendingCommand[32] = {0};
volatile bool commandPending = false;

class ServerCallbacks final : public BLEServerCallbacks {
 public:
  void onConnect(BLEServer*) override { connected = true; }
  void onDisconnect(BLEServer*) override { connected = false; }
};

class CommandCallbacks final : public BLECharacteristicCallbacks {
 public:
  void onWrite(BLECharacteristic* characteristic) override {
    const String value = characteristic->getValue();
    if (value.length() == 0) return;

    portENTER_CRITICAL(&commandMux);
    const size_t count =
        value.length() < sizeof(pendingCommand) - 1
            ? value.length()
            : sizeof(pendingCommand) - 1;
    memcpy(pendingCommand, value.c_str(), count);
    pendingCommand[count] = '\0';
    commandPending = true;
    portEXIT_CRITICAL(&commandMux);
  }
};

ServerCallbacks serverCallbacks;
CommandCallbacks commandCallbacks;

inline void begin() {
  BLEDevice::init(kDeviceName);
  BLEDevice::setMTU(256);

  server = BLEDevice::createServer();
  server->setCallbacks(&serverCallbacks);
  BLEService* service = server->createService(kServiceUuid);

  BLECharacteristic* commandCharacteristic = service->createCharacteristic(
      kCommandUuid,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  commandCharacteristic->setCallbacks(&commandCallbacks);

  stateCharacteristic = service->createCharacteristic(
      kStateUuid,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);

  configCharacteristic = service->createCharacteristic(
      kConfigUuid,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);

  historyCharacteristic = service->createCharacteristic(
      kHistoryUuid,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);

  service->start();
  BLEAdvertising* advertising = BLEDevice::getAdvertising();
  advertising->addServiceUUID(kServiceUuid);
  advertising->setScanResponse(true);
  BLEDevice::startAdvertising();
  initialized = true;
}

inline void loop() {
  const bool isConnected = connected;
  if (isConnected && !previouslyConnected) {
    Serial.println("BLE client connected");
  }
  if (!isConnected && previouslyConnected && server != nullptr) {
    Serial.println("BLE client disconnected; advertising restarted");
    server->startAdvertising();
  }
  previouslyConnected = isConnected;
}

inline bool takeCommand(char* destination, size_t destinationSize) {
  if (!commandPending || destination == nullptr || destinationSize == 0) return false;

  portENTER_CRITICAL(&commandMux);
  strncpy(destination, pendingCommand, destinationSize - 1);
  destination[destinationSize - 1] = '\0';
  commandPending = false;
  portEXIT_CRITICAL(&commandMux);
  return true;
}

inline void publishState(const char* value, bool notify = true) {
  if (!initialized || stateCharacteristic == nullptr || value == nullptr) return;
  stateCharacteristic->setValue(String(value));
  if (notify && connected) stateCharacteristic->notify();
}

inline void publishConfig(const char* value, bool notify = true) {
  if (!initialized || configCharacteristic == nullptr || value == nullptr) return;
  configCharacteristic->setValue(String(value));
  if (notify && connected) configCharacteristic->notify();
}

inline void publishHistory(const char* value, bool notify = true) {
  if (!initialized || historyCharacteristic == nullptr || value == nullptr) return;
  historyCharacteristic->setValue(String(value));
  if (notify && connected) historyCharacteristic->notify();
}

}  // namespace bluetooth_control
