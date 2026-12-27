# Sylkron

A smartwatch firmware with a sci-fi, head-up-display look, for the **Waveshare ESP32-S3-Touch-AMOLED-2.06** development board.

It works by itself, gets the weather over WiFi, and shows messages and calls from an Android phone through the free app [Gadgetbridge](https://gadgetbridge.org). There is no account to make and no cloud service of its own.

| | | |
|---|---|---|
| ![Watch face](docs/img/face-neon.png) | ![Apps menu](docs/img/apps.png) | ![Weather](docs/img/weather.png) |

**[Try the watch face in your browser](https://reynsys.github.io/Sylkron/)**

## What it does
- **Watch face** with battery, steps, weather, messages, Bluetooth, WiFi and alarm. Five colour themes
- **Phone** (Android, through Gadgetbridge): messages, incoming calls, music control, find my phone, time
- **Weather** for today and the next three days over WiFi. You choose the network and the town on the watch
- **Steps** with a daily goal
- **Alarms, timer and stopwatch**
- **Saving power**: the screen dims to a small clock or turns off, and wakes with a tap, a button or a raised wrist

| | | | |
|---|---|---|---|
| ![Arc](docs/img/face-arc.png) | ![Ember](docs/img/face-ember.png) | ![Vector](docs/img/face-vector.png) | ![Ghost](docs/img/face-ghost.png) |

## State of the project
This is a hobby project, made for one watch and still being improved. Please know before you start:
- **Step counting** is still being tuned.
- **Battery life** is still being measured.
- **The motion sensor** sometimes stops on this board. The firmware notices and restarts it; the cause is not known yet.
- **Calls and music** have had little testing with a real phone.
- **iPhone** is not supported.

## What you need
- The Waveshare **ESP32-S3-Touch-AMOLED-2.06** (other boards will not work without changes) and a USB-C cable
- A computer with [ESP-IDF 5.5.5](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/get-started/index.html), Espressif's free tools

## Put it on the watch
**First save what is on your watch now**, so that you can always go back. Installing Sylkron replaces it.

With the ESP-IDF tools active in a terminal, and the watch connected:

```bash
# 1. Save the original firmware (32 MB, takes some minutes). Keep this file safe
python -m esptool --port /dev/ttyACM0 read_flash 0 0x2000000 original-firmware.bin

# 2. Build and install Sylkron
cd firmware
idf.py build
idf.py -p /dev/ttyACM0 flash
```

`/dev/ttyACM0` is the usual name on Linux. On Windows it looks like `COM5`, on a Mac like `/dev/cu.usbmodem101`.

To go back to the original firmware:

```bash
python -m esptool --port /dev/ttyACM0 write_flash 0 original-firmware.bin
```

## Using the watch
| Do this | To get |
|---|---|
| Swipe left on the face | Apps |
| Swipe right | Weather |
| Swipe up | Messages |
| Swipe down, or press and hold the face | Settings |
| Swipe right on any page, or tap `<` | Back |
| Press a side button | The watch face |
| Hold a side button | Restart or turn off |

**Weather:** tap the WiFi icon on the face, then **NETWORK AND TOWN**.

**Phone:** install Gadgetbridge from [F-Droid](https://f-droid.org/packages/nodomain.freeyourgadget.gadgetbridge/), tap **+** and choose **Bangle.js DAMN**. The watch uses the Bluetooth language of the Bangle.js watches, and Gadgetbridge only recognises names that begin like that.

## Privacy
- The watch talks to your phone over Bluetooth and, if you turn it on, to [Open-Meteo](https://open-meteo.com) for the weather. Open-Meteo receives the town you type, its position and your internet address.
- The WiFi password is stored on the watch **without encryption**. Someone who has your watch in hand could read it out. Use "FORGET THIS NETWORK" before giving the watch away.

## For developers
- [`docs/HARDWARE.md`](docs/HARDWARE.md): the board, its chips, and the problems already solved
- [`docs/CHANGELOG.md`](docs/CHANGELOG.md): what changed
- `firmware/main/`: the source code. `ui.c` is the face and settings, `ui_apps.c` the apps, `ble.c` the phone link, `wifi_wx.c` the weather, `steps.c` the step counter
- `tools/watch_snap.py` takes a screenshot over USB; `tools/gb_sim.py` pretends to be the phone

## Licence and thanks
Sylkron is by **Rey Osman**, under the [Apache License 2.0](LICENSE). You may use, change and share it, also in products, if you keep the notices. It comes without any warranty.

It uses work by others, listed in [THIRD-PARTY.md](THIRD-PARTY.md). The idea of the ring gauges came from the watch faces of [S3NTRY](https://github.com/MarcoRR/S3NTRY) by MarcoRR; no code or pictures were taken from it. Weather data by [Open-Meteo.com](https://open-meteo.com) (CC BY 4.0).

Sylkron is an independent project. It is not connected to Waveshare, Espressif, Gadgetbridge, Espruino or Bangle.js.
