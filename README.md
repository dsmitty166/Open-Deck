# Open Deck

A local overview of all your Bambu Lab printers on a 7" touchscreen. It works on your own network only: no cloud, no account, no internet connection needed.

Hardware: **Waveshare ESP32-S3-Touch-LCD-7** (800×480, ESP32-S3 with 16 MB flash and 8 MB PSRAM).

## Features

- **Up to 8 printers** as cards, 4 per row. Hold the 6 dots on a card and drag it to change the order.
- **Status at a glance.** The card edge color shows the state:

  | State | Edge color |
  |---|---|
  | Printing / preparing | green |
  | Paused | yellow |
  | Failed | red |
  | Finished | blue |
  | Idle | white |
  | Wrong access code | orange |
  | Offline | no edge |

- **Progress ring** with a preview image of the model, the time left and the finish time.
- **Card buttons:** Resume, Dismiss, and Edit printer for a wrong access code.
- **Detail page:**
  - temperatures (nozzle, bed, chamber), print speed, light
  - pause / resume / stop
  - loaded filament colors
- **Filament page** with all AMS slots of one printer.
- **History page.**
- **Setup on the touchscreen:**
  - WiFi with an on-screen keyboard
  - automatic printer search (SSDP), or manual entry
- **Screensaver clock** when no print is running.
- **Firmware updates over WiFi** (OTA).
- **Test mode** in Settings: 8 sample printers that step through all states.

## What you need

- Waveshare ESP32-S3-Touch-LCD-7.
- A USB-C cable. Use the port labelled **UART**.
- A PC with [VS Code](https://code.visualstudio.com/) and the **PlatformIO** extension, or PlatformIO Core (`pip install platformio`). Git must be installed.
- For each printer:
  - its IP address (found automatically in most networks)
  - the serial number
  - the **access code** (printer screen → Settings → Network / LAN)

  The printer and the display must be on the same network. Depending on the printer firmware, LAN access for third-party tools may need **LAN Only Mode** and/or **Developer Mode** to be switched on in the printer settings.

## Install from the browser (easiest)

Open the **web installer** with Chrome or Edge on a desktop computer:
**https://mateomodar.github.io/Open-Deck/**

Connect the display with the **UART** USB-C port, click **Connect & install** and choose the serial port. For a first install, choose to erase the device. For an update, leave erase off to keep WiFi and printers.

If no port shows up, install the [CH343 USB driver](https://www.wch-ic.com/downloads/CH343SER_ZIP.html).

## Build it yourself (PlatformIO)

1. Clone or download this repository.
2. Open the folder in VS Code with PlatformIO, or open a terminal in it.
3. Connect the display to the **UART** USB-C port.
4. Build and upload:

   ```
   pio run -t upload
   ```

   In VS Code, click the PlatformIO "Upload" arrow instead.

The first build rebuilds ESP-IDF with display-optimized settings and takes **10–20 minutes**. Later builds take under a minute.

### Windows notes

Some ESP-IDF files have very long paths. If the build fails with "file not found" or path errors, move the PlatformIO folder to a short path before the first build:

```powershell
setx PLATFORMIO_CORE_DIR C:\pio\core
```

Then open a new terminal. Also keep the project itself out of cloud-synced folders such as OneDrive or Nextcloud: the build creates several GB of files in `.pio/`.

## First start

1. Choose your WiFi and enter the password.
2. Go to **Settings → Add Printer**. Printers found on the network are listed. Tap one and enter the access code (and the serial number if it is not filled in). If your printer is not found, enter its details manually.
3. Optional:
   - rename the dashboard
   - set the time zone
   - set the screensaver delay

Everything is stored on the display itself.

### Model preview image

The preview is read from the print file on the printer. The printer must keep the sent file on its storage:

- **Printers with an SD card or USB stick:** the file is usually there.
- **H2D / H2S and similar:** insert a USB stick and enable **"Store sent files on external storage"** in the printer settings.

Without stored files the card shows the ring and the time but no picture.

## Updates over WiFi

After the first USB upload the display appears on the network as `open-deck`:

```
pio run -t upload --upload-port open-deck.local
```

To protect updates, set `OTA_PASSWORD` in `src/config.h` before building.

## Settings at build time (`src/config.h`)

| Setting | Meaning |
|---|---|
| `OTA_HOSTNAME` | network name for updates |
| `OTA_PASSWORD` | optional update password |
| `DEFAULT_TZ` | time zone at first start (changeable in Settings) |
| `MAX_PRINTERS` | 8 |
| `DEFAULT_APP_NAME` | name in the top bar (changeable in Settings) |
| `DEBUG_MQTT` | 1 = print every printer report to the serial monitor |

The file holds no personal data. WiFi and printers are entered on the touchscreen.

## Project layout

| Path | Content |
|---|---|
| `src/board.cpp` | RGB panel driver (double frame buffer, bounce buffers), GT911 touch, CH422G IO expander |
| `src/net.cpp` | WiFi, printer search (SSDP), MQTT over TLS, status parsing, commands |
| `src/thumb.cpp` | Preview image from the print file over FTPS |
| `src/camera.cpp` | Camera snapshot (A1 / P1 series) |
| `src/storage.cpp` | Settings and printers in NVS flash |
| `src/ui_*.cpp`, `src/saver.cpp` | User interface and screensaver |
| `src/printer_art.cpp` | Drawn printer and icon graphics |
| `src/font_*.c` | Embedded fonts |
| `include/lv_conf.h` | LVGL settings |
| `platformio.ini` | Build settings, including the ESP-IDF tuning |
| `web/` | Web installer page (ESP Web Tools) and its manifest script |
| `.github/workflows/build.yml` | Builds the firmware on GitHub and publishes the web installer |

## Releases (for maintainers)

Every push to `main` builds the firmware on GitHub and updates the web installer.

To publish a new version:

1. Raise `FW_VERSION` in `src/config.h`.
2. Commit and push.
3. Create a tag such as `v0.2.0`, for example in GitHub Desktop under History → right-click → Create Tag, then push it.

The tag creates a GitHub release with `firmware.factory.bin` (complete image) and `firmware.bin` (update only) attached.

One-time setup: **Settings → Pages → Source: GitHub Actions**.

Serial log: `pio device monitor` (115200 baud).

## Limitations

- The camera snapshot works only on printers with the snapshot camera port (A1 / P1 series). H2 / X1 series use a video stream that is not supported.
- The preview image needs the print file on the printer's storage (see above).

## License

Open Deck is free for **noncommercial use** under the [PolyForm Noncommercial License 1.0.0](LICENSE.md). This covers personal use, hobby projects, research, schools and nonprofit organizations. You may build it, change it and share it, as long as it is not for commercial purposes and the license notice is kept. Selling it, or using it in a commercial product or service, needs separate permission from the author.

Third-party parts keep their own licenses:

- Fonts: Inter, SIL Open Font License 1.1 (`licenses/Inter-OFL.txt`).
- Icons: Google Material Icons, Apache License 2.0 (`licenses/MaterialIcons-Apache-2.0.txt`).
- Libraries (downloaded at build time): LVGL (MIT), ArduinoJson (MIT).
- Web installer: ESP Web Tools (Apache License 2.0), loaded from a CDN.

Open Deck is an independent project and is not affiliated with or endorsed by Bambu Lab. "Bambu Lab" and the printer names are trademarks of their owner.
