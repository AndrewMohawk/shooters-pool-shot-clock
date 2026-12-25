# Shooters Pool Shot Clock mobile app

Native iOS and Android controller for the SHOOTERS ESP32-C3 and ESP32-C6 pool clocks. The app uses the same BLE GATT service as the browser controller and can:

- start the next shot;
- pause or resume both active timers;
- reset both timers;
- sleep or wake the displays;
- show live shot and game time;
- show the all-time average, completed-game count, last game, and recent times stored on the clock;
- save shot duration, flash behavior, brightness, and automatic sleep settings on the clock;
- preview and save the idle animation, scrolling message and scroll speed.

In Settings, enter up to 24 letters, digits, spaces or hyphens. Random is the
default. It shuffles Mirror chase, Orbit, Bounce and Fill & drain, playing each
once for four seconds per round. You can also select any one effect, Show shot
time or Blank. Blank turns off
the large digits while the smaller display continues scrolling. The preview uses the
same segment patterns as the clock, including double-width W and M. Save
settings writes the changes over Bluetooth and checks the values read back.
Older firmware hides controls it does not support.

The app automatically reconnects to the last clock it used. On a first run it
connects to the first nearby device advertising the SHOOTERS service, without a
device-picker or Bluetooth bonding dialog. This is convenient for a dedicated
clock but means a fresh installation could select another Shooters pool shot clock in
range.

Completed games are recorded by the ESP32 when the game is explicitly reset.
History belongs to the clock rather than one phone, so iOS and Android show the
same statistics. The clock keeps lifetime count and total values for the
all-time average plus its 20 most recent completed game durations.

## Development

Requirements: Node.js 22+, Xcode 26+ for iOS, and Android Studio with SDK 36 for Android.

```bash
npm install
npm run sync
```

Open the native projects with:

```bash
npm run open:ios
npm run open:android
```

The iOS bundle identifier and Android application ID are `com.shooters.clock`. iOS Bluetooth permission text is in `ios/App/App/Info.plist`; Android BLE permissions are merged from the Bluetooth LE plugin, with `neverForLocation` declared in the app manifest.

## Local builds

```bash
# Signed iOS device build
xcodebuild -project ios/App/App.xcodeproj -scheme App -configuration Debug -destination 'generic/platform=iOS' -allowProvisioningUpdates build

# Android debug APK
cd android
./gradlew --no-daemon assembleDebug
```

The Android debug APK is written to `android/app/build/outputs/apk/debug/app-debug.apk`. BLE requires a physical iPhone or Android device; simulators cannot provide an end-to-end clock connection test.
