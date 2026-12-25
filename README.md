# Shooters Pool Shot Clock

I built this pool shot clock around a Seeed Studio XIAO ESP32, two large 4-inch LED digits, a smaller game timer and a deliberately oversized arcade button. It runs the shot and game timers locally, responds to the button or an IR remote, and can be configured from the iPhone/Android app over Bluetooth Low Energy.

![The completed Shooters Pool Shot Clock](assets/photos/clock-installed.jpg)

## Downloads

- **Android:** [download the Shooters Pool Shot Clock 1.3 APK](downloads/Shooters-Pool-Shot-Clock-1.3-debug.apk). This is the installable, debug-signed sideload build. Android will ask you to allow installs from the browser or file manager you use to open it.
- **iPhone and iPad:** [install Shooters Pool Shot Clock from the App Store](https://apps.apple.com/us/app/shooters-pool-shot-clock/id6840780170).
- **3D print:** [download the complete Bambu Studio 3MF](hardware/Shooters-Complete-30mm-ThroughHole-X1C.3mf).
- **Firmware:** open [`firmware/ShootersC6/ShootersC6.ino`](firmware/ShootersC6/ShootersC6.ino) in Arduino IDE.

The Android APK is signed with an Android development certificate, not the Google Play production certificate. Verify its SHA-256 value against [`SHA256SUMS.txt`](SHA256SUMS.txt). A public IPA is not included: ordinary iPhones cannot install an arbitrary IPA unless it is distributed through the App Store, TestFlight, or an Apple provisioning profile that authorizes that device. The App Store link is therefore the correct iPhone download.

## What it does

- Shows a configurable shot countdown on the two large digits.
- Runs a separate game timer on the four-digit display.
- Starts the next shot from the arcade button, IR remote or phone.
- Pauses, resets, sleeps and wakes from the remote or app.
- Scrolls a configurable welcome message and runs selectable idle animations.
- Stores completed-game history and settings on the ESP32.
- Supports Bluetooth configuration from iOS and Android.
- Supports local Wi-Fi firmware updates after the first USB installation.

![The app controls](assets/screenshots/app-controls.png)

![The app settings](assets/screenshots/app-settings.png)

## Parts

These are the exact parts or the closest currently available equivalent to what I used. Product listings move, so check the voltage and pin labels against the wiring below before powering anything.

| Part | Quantity | Link |
|---|---:|---|
| Seeed Studio XIAO ESP32-C3 | 1 | [Seeed Studio](https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html) |
| Seeed Studio XIAO ESP32-C6, also supported | 1 | [Seeed Studio guide](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/) |
| Lonely Binary 4-inch 7-segment display with 74HC595 | 2 | [Lonely Binary two-pack](https://lonelybinary.com/en-us/products/4-7-segment-led-display-74hc595) |
| NULLLAB VK16K33 four-digit display | 1 | [NULLLAB displays](https://nulllab.org/display.html) |
| 60 mm illuminated arcade button with microswitch | 1 | [EG STARTS matching search](https://www.amazon.com/s?k=EG+STARTS+60mm+arcade+button) |
| 21-key NEC IR remote and VS1838B receiver | 1 | [matching receiver kit](https://www.phippselectronics.com/product/infrared-ir-remote-control-and-receiver-kit-hx1838/) |
| 12 V, 3 A power adapter | 1 | [ALITOVE adapter](https://www.amazon.com/dp/B07VQGHSWY) |
| 12 V to regulated 5 V USB-C converter | 1 | [Klnuoxj converter](https://www.amazon.com/dp/B0CRVVWL4Y) |
| Bidirectional I2C level shifter | 1 | [common 4-channel modules](https://www.amazon.com/s?k=bidirectional+i2c+level+shifter+3.3v+5v) |
| Wire, connectors, heat-shrink, M3 hardware and a USB-C data cable | as needed | local electronics supplier |

The printable enclosure is in the 3MF above. It was prepared for a Bambu Lab X1 Carbon with 0.30 mm through-holes; inspect the plate, supports and filament choices before printing on another machine.

## Wiring

The firmware uses the printed `D` labels on the XIAO. The C3 is the current build; the same sketch also supports the original C6 wiring.

| Connection | XIAO ESP32-C3 | XIAO ESP32-C6 |
|---|---|---|
| Arcade button switch | D1 / GPIO3 to GND | D1 / GPIO1 to GND |
| IR receiver OUT | D2 / GPIO4 | D2 / GPIO2 |
| Digit PWM | not connected; D3 unused | D3 / GPIO21 on PWM-capable digit boards |
| GAME SDA | D5 / GPIO7 | D4 / GPIO22 |
| GAME SCL | D4 / GPIO6 | D5 / GPIO23 |
| Large-digit CLOCK | D8 / GPIO8 | D8 / GPIO19 |
| Large-digit LATCH | D9 / GPIO9 | D9 / GPIO20 |
| Large-digit DATA | D10 / GPIO10 | D10 / GPIO18 |

![Inside the enclosure](assets/photos/clock-open.jpg)

### Power rules

- Feed the large digits' LED segments from 12 V and share ground with the ESP32.
- Feed the Lonely Binary shift-register logic from the 3.3 V logic domain when driving it directly from ESP32 GPIO. Do not send 5 V or 12 V into an ESP32 pin.
- Power the IR receiver from 3.3 V. Check its actual `OUT`, `GND` and `VCC` order; clones do not all use the same lead order.
- Power the NULLLAB GAME display as a 5 V module and put a bidirectional level shifter between its SDA/SCL lines and the ESP32 unless you have verified that its pull-ups are 3.3 V safe.
- Treat the button lamp as a separate 12 V load. The microswitch itself connects D1 to GND.
- Do not power the XIAO from its internal converter and a computer USB cable at the same time unless you have deliberately built a safe power-selection circuit.

## Build and flash the firmware

1. Install Arduino IDE 2.x and add Espressif's board index: `https://espressif.github.io/arduino-esp32/package_esp32_index.json`.
2. Install **esp32 by Espressif Systems** 3.x and **IRremote by Armin Joachimsmeyer** 4.x.
3. Disconnect the clock's internal power and connect the XIAO to the computer with a USB-C data cable.
4. Open `firmware/ShootersC6/ShootersC6.ino`, select the matching XIAO board and USB port, then compile and upload.
5. Open Serial Monitor at 115200 baud. The firmware reports whether it found the GAME display at I2C address `0x70`.

For the C6, the first update-capable USB build needs the larger dual-slot partition layout:

```sh
arduino-cli compile --fqbn esp32:esp32:XIAO_ESP32C6 \
  --build-property build.partitions=min_spiffs \
  --build-property upload.maximum_size=1966080 firmware/ShootersC6
```

Once an update-capable build is installed, hold the arcade button or the remote's **Next** button for 15 seconds. Join `Shooters-Update` with password `shooters`, open `http://192.168.4.1/`, and upload the matching `ShootersC6.ino.bin` file. Keep power connected until the clock restarts.

## Controls

| Control | Action |
|---|---|
| Arcade button tap | Start the first or next shot |
| Arcade button hold 3 seconds | Reset both timers and return to the welcome animation |
| Arcade button hold 8 seconds | Turn off both displays |
| Arcade button hold 15 seconds | Enter Wi-Fi update mode |
| Remote Play/Pause | Pause or resume both timers |
| Remote Next | Start the next shot; hold 15 seconds for update mode |
| Remote CH, held 3 seconds | Full reset |
| Remote Volume- | Turn off both displays |
| Any valid remote button while asleep | Wake to the idle screen |

## Mobile app source

The native iOS and Android app is in [`mobile-app`](mobile-app). It is a Capacitor app using the native Bluetooth LE APIs.

```sh
cd mobile-app
npm install
npm run sync
```

Open the generated native project with `npm run open:ios` or `npm run open:android`. Android SDK 36 is used by the current project. Building for a physical iPhone requires Xcode and your own Apple signing setup.

The firmware advertises as `Shooters Pool Shot Clock`. The app reconnects to the last clock automatically and, on a fresh installation, connects to the first nearby device advertising the Shooters BLE service. This convenience assumes there is only one Shooters clock in range during first setup.

## Browser controller

[`web-controller/index.html`](web-controller/index.html) is a self-contained Web Bluetooth controller. Serve it from localhost and open it in Chrome or Edge:

```sh
python3 -m http.server 8000 --directory web-controller
```

Safari does not expose Web Bluetooth, so use the App Store app on iPhone and iPad.

## Project layout

- `firmware/ShootersC6`: Arduino firmware for the XIAO ESP32-C3 and ESP32-C6.
- `mobile-app`: Capacitor iOS/Android controller source.
- `web-controller`: browser-based controller for Web Bluetooth-capable browsers.
- `hardware`: printable Bambu Studio 3MF.
- `downloads`: installable Android APK.
- `assets`: project photos, branding and app screenshots.
