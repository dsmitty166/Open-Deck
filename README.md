# Open Deck

![Open Deck in its 3D-printed case](docs/images/open-deck.jpg)

**3D-printable case on MakerWorld: [Open Deck – a 3D printer dashboard](https://makerworld.com/en/models/3732889-open-deck-a-3d-printer-dashboard)** (assembly: [Case](#case-3d-printed))

**All your 3D printers at a glance on a 7" touchscreen.** Progress, time left, preview image, temperatures, filament, pause and stop, for Bambu Lab, Creality, Prusa, Klipper (incl. Snapmaker U1), Elegoo and Anycubic printers (incl. resin, beta).

Open Deck runs **only in your own network**: no cloud, no account, no Raspberry Pi, no Home Assistant, no internet connection needed. One ESP32 display talks to the printers directly.

Hardware: **Waveshare ESP32-S3-Touch-LCD-7** (800×480 touch, ESP32-S3, 16 MB flash, 8 MB PSRAM). Install it from the browser in two minutes: **https://mateomodar.github.io/Open-Deck/**

![Printer overview](docs/screenshots/printers.png)

| | |
|---|---|
| ![Detail page](docs/screenshots/detail.png) | ![Screensaver clock](docs/screenshots/saver.png) |
| **Detail page:** temperatures, speed, fans, light, pause / stop | **Screensaver** with the status of every printer |
| ![All card states](docs/screenshots/printers-states.png) | ![Filament page](docs/screenshots/filament.png) |
| **Card states:** failed, idle, offline, wrong access code | **Filament:** all AMS slots of a printer |
| ![Look White](docs/screenshots/look-white.png) | ![Look Colorful](docs/screenshots/look-colorful.png) |
| **Look "White"** | **Look "Colorful"** |
| ![Look Prusa](docs/screenshots/look-prusa.png) | ![Own screensaver background](docs/screenshots/saver-photo.png) |
| **Look "Prusa"** | **Own screensaver background** from the SD card |
| ![Printer settings](docs/screenshots/printer-form.png) | |
| **Printer settings:** maker, connection, picture on the card | |

*Screenshots taken directly from the display (`tools/screenshot.py`).*

## Supported printers

| Maker | Models | Connection (local) | Status |
|---|---|---|---|
| **Bambu Lab** | X1 / X1C / X1E, P1P, P1S, P2S, A1, A1 mini, H2D, H2S, H3C | MQTT over TLS; serial number + LAN access code; found automatically | tested (P2S: same protocol as H2D / H2S, not tested on the printer yet) |
| **Creality** | K1 / K1C / K1 Max / K1 SE, K2 / K2 Pro / K2 Plus, Hi, Ender-3 V3 KE / Plus, SparkX i7 (Creality OS) | WebSocket on port 9999, preview over Moonraker (port 7125); only the IP address | tested on SparkX i7 |
| **Prusa** | MK4 / MK4S, MK3.9 / MK3.5, XL, MINI+, Core One (PrusaLink) | PrusaLink HTTP API, user `maker` + password from the printer menu (or an API key) | **beta, untested** |
| **Klipper** | any Klipper printer with Moonraker: Snapmaker U1, Voron, RatRig, Sovol, self-built … | Moonraker HTTP API on port 7125 (or 80); only the IP address, API key only if Moonraker asks for a login | **beta, untested** |
| **Elegoo** | Centauri Carbon (FDM); resin: Saturn 3 Ultra, Saturn 4 / 4 Ultra / 4 Ultra 16K, Mars 5 / 5 Ultra (WiFi models); Neptune 4 / 4 Pro / 4 Plus / 4 Max and OrangeStorm Giga (Klipper) | SDCP V3: WebSocket on port 3030, found automatically (UDP 3000); Neptune: Moonraker. Only the IP address | **beta, tested with a simulator only** |
| **Anycubic** | Kobra 3 / 3 Max / 3 V2, Kobra S1 / S1 Max, Kobra 2 Pro / Plus / Max (with LAN mode); resin: Photon Mono X / X 6K / SE (WiFi) | Kobra: LAN mode (MQTT over TLS, port 9883, login from port 18910); Photon: TCP port 6000. Only the IP address, found by the search | **beta, tested with a simulator only** |

**Prusa owners wanted:** the Prusa support is written from the official PrusaLink API but has not been tested on a printer yet. If you can help, see [docs/prusa-beta-testers.md](docs/prusa-beta-testers.md). The **MK3S / MK3S+** has no network of its own; with a Raspberry Pi and PrusaLink, older PrusaLink versions only offer the older API, which Open Deck does not support yet.

**Klipper and Snapmaker U1 owners wanted:** the Klipper support is written from the standard Moonraker API, which the U1 runs as well. If you can help, see [docs/snapmaker-u1-beta-testers.md](docs/snapmaker-u1-beta-testers.md). Choose **"Klipper"** as the brand. The Snapmaker 2.0 (A150 / A250 / A350), J1 and Artisan use other, undocumented protocols and are not supported.

**Elegoo owners wanted (beta):** the Elegoo support is written from Elegoo's published SDCP V3 protocol and tested against a simulator, not on a real printer yet. Choose **"Elegoo"** as the brand; the printer is found by the network search, or enter its IP address. Resin printers show UV LED and vat temperature and the layer count instead of nozzle, bed and filament; they have no light and no speed buttons. Not yet supported: **Centauri Carbon 2** (other protocol with access code), older resin printers that still use SDCP over MQTT (e.g. Mars 4 Ultra), preview images of SDCP printers, camera of the resin printers.

**Anycubic owners wanted (beta):** written from the published descriptions of Anycubic's local protocols and tested against a simulator, not on a real printer yet. Choose **"Anycubic"** as the brand. **Kobra:** switch on **LAN mode** on the printer first (printer screen → Settings → Network → LAN mode); without it the card shows "LAN MODE OFF". Note that the Anycubic app / cloud cannot be used while LAN mode is on. Shown: progress, layers, time left, temperatures, fans, speed mode (Silent / Standard / Sport), light and the ACE filament colors; pause, resume, stop. **Photon Mono X / X 6K / SE:** progress, layers, time left; pause, resume, stop (they report no temperatures). The **Kobra 2 / Kobra 2 Neo** with stock firmware have no local interface; with the community firmware **Rinkhals** they run Moonraker: add them as **"Klipper"**. Not yet: preview images, camera, newer Photon models (Mono M5s, M7) that only use the cloud.

## Features

**Overview**
- Up to **8 printers** as cards, 4 per row, scroll for more. Hold the 6 dots on a card and drag it to change the order.
- The **card edge color** shows the state: green printing / preparing, yellow paused, red failed, blue finished, white idle, orange wrong access code, no edge offline.
- **Progress ring** with the **preview image** of the model (in color), time left and finish time.
- The **print queue** of each printer, with [Bambuddy](#bambuddy-print-queue): number of waiting prints and the name of the next one.
- Buttons right on the card: **Resume**, **Dismiss** (finished / failed), **Edit printer** (wrong access code), **Plate cleared** (with [Bambuddy](#bambuddy-plate-clear-button)).
- A **drawing of the printer** when it is idle, one per model (Bambu Lab, Creality, Prusa, Snapmaker U1, generic Klipper, Elegoo Centauri / Neptune / Saturn / Mars, Anycubic Kobra / Kobra S1 / Photon) or a fun one (Open Deck logo, smiley). Chosen automatically from the model, or by hand.

**Details and control**
- Detail page: nozzle, bed and chamber temperature, fans, print speed (4 steps), light, pause / resume / stop.
- Loaded filament colors; **Filament page** with all AMS slots of a printer.
- **Live camera:** the camera button on the detail page shows the picture in the tile, a tap on it full screen. For cameras that send JPEG pictures: Bambu A1 / P1, Creality K1 series, Klipper webcams (MJPEG stream or JPEG snapshot), Elegoo Centauri Carbon (untested), Prusa with a camera on PrusaLink. Bambu X1 / H2 / P2S: with [Bambuddy](#camera-of-bambu-lab-x1-h2-and-p2s-bambuddy).
- **History** of finished and failed prints with **statistics**: number of prints, success rate, print time, per printer.

**Display**
- **4 looks:** Bambu Lab (dark, green), White, Prusa (dark, orange), Colorful.
- **Screensaver clock** when nothing is printing: glowing particles, date, one pill per printer. The moon button in the top bar starts it right away. Or choose **"Nothing – screen off"**: the screen turns off and wakes up with a tap.
- **Brightness** (100–40 %) and **night mode** (darker, or screen off and tap to wake) for a time window.
- Text fields with cursor, tap to place it; names start with a capital letter like on a phone.

**SD card (optional, FAT32)**
- **Own screensaver backgrounds:** put JPG files into `/backgrounds` on the card and pick one (or "Random") in Settings → SD card.
- **Preview images are kept on the card:** after a restart they do not have to be downloaded from the printer again.
- **Automatic backup** of printers and settings (`/opendeck/backup.json`), **Restore** in the settings. If a printer is missing on the display but in the backup, Open Deck asks at start whether to restore it.

**Setup and updates**
- Everything is set up on the touchscreen: WiFi with on-screen keyboard, printers via network search or manual entry.
- **Web installer** for the first install and updates, **firmware updates over WiFi** (OTA).
- **Test mode** in the settings: 8 sample printers that step through every state.

## What you need

- **Waveshare ESP32-S3-Touch-LCD-7** and a USB-C **data** cable (port labelled **UART**).
- **ESP32-S3-Touch-LCD-7B (beta, untested):** the same firmware recognizes the 7B (1024 × 600) at start and shows the 800 × 480 interface in the middle of the screen with a black border. Written from Waveshare's 7B documentation and demo code, not tested on the board yet. Flash it over the port **USB TO UART**; if the installer reports "Failed to initialize", try the other position of the UART switch, or hold **BOOT**, press **RESET**, release **BOOT** and connect again. The case is made for the 7.
- Chrome or Edge on a computer (for the web installer).
- Optional: a microSD card (FAT32) for backgrounds, preview cache and backups.
- Per printer:

  | Maker | You need |
  |---|---|
  | Bambu Lab | serial number and **LAN access code** (printer screen → Settings → Network / WLAN). LAN Only mode is not needed. |
  | Creality | the **IP address** (printer screen → Settings → Network) |
  | Prusa | IP address, PrusaLink user `maker` and the **password** (printer → Settings → Network → PrusaLink) |
  | Klipper / Snapmaker U1 | the **IP address** (the one you open Mainsail / Fluidd with; U1: printer screen → network settings) |
  | Elegoo (beta) | the **IP address** (printer screen → network settings); usually found by the search |
  | Anycubic (beta) | the **IP address**; Kobra: **LAN mode** switched on (printer screen → Settings → Network); usually found by the search |

  Printer and display must be in the same network.

## Case (3D printed)

The case is on MakerWorld: **[Open Deck – a 3D printer dashboard](https://makerworld.com/en/models/3732889-open-deck-a-3d-printer-dashboard)**.

**Printed parts:** Front Frame, Front Bezel, PCB Box, Foot Left, Foot Right, Button Boot, Button Reset, Switch Slider.

**Hardware:** 10 × Ruthex M3 × 5.7 heat inserts, 14 × M3 × 8 countersunk screws (ISO 10642 / DIN 7991). No heat inserts? A version without heat inserts will follow on MakerWorld.

**Assembly**

1. Print all parts.
2. **Heat inserts:** press the 10 inserts into the Front Bezel and the two feet with a soldering iron (approx. 220–250 °C). Keep them straight and flush.
3. **Legs:** screw the left and right foot to the Front Frame.
4. **Screen:** place the display into the Front Frame from the front.
5. **Buttons and slider:** put the BOOT and RESET buttons and the switch slider into the PCB Box.
6. **PCB Box:** slide it slowly onto the back of the display until it sits in the correct position. The buttons and slider must line up with the switches on the board.
7. **Test:** press both buttons and move the slider. You should feel each one click. Only then screw the PCB Box in place.
8. **Front:** put the Front Bezel on and screw it in from the back.

## Install

### From the browser (easiest)

1. Open **https://mateomodar.github.io/Open-Deck/** in Chrome or Edge.
2. Connect the display with the **UART** USB-C port, click **Connect & install** and choose the serial port.
3. First install: choose **erase**. Update: leave erase off, WiFi and printers stay.

If no port shows up, install the [CH343 USB driver](https://www.wch-ic.com/downloads/CH343SER_ZIP.html).

### Build it yourself (PlatformIO)

1. Clone this repository and open it in VS Code with PlatformIO (or use PlatformIO Core; Git must be installed).
2. Connect the display to the **UART** port and run `pio run -t upload`.

The first build rebuilds ESP-IDF with display-optimized settings and takes **10–20 minutes**; later builds take under a minute.

**Windows:** some ESP-IDF paths are very long. If the build fails with path errors, run `setx PLATFORMIO_CORE_DIR C:\pio\core`, open a new terminal and build again. Keep the project out of cloud-synced folders (OneDrive, Nextcloud): `.pio/` gets several GB big.

## First start

1. Choose your WiFi and enter the password.
2. **Settings → Add Printer.** Bambu Lab printers in your network are listed right away; Creality, Prusa, Klipper, Elegoo and Anycubic printers are searched too (this takes longer). Tap a printer, or use **Enter manually**: choose the brand, then fill in the fields.
3. Optional in the settings: dashboard name, time zone, screensaver, look, brightness, night mode.

All settings are stored on the display (and on the SD card, if one is inserted).

### Preview image

- **Bambu Lab:** the image is read from the print file on the printer, so the printer must keep the file: printers with SD card / USB stick usually do; for **H2D / H2S** insert a USB stick and enable **"Store sent files on external storage"**.
- **Creality:** read from the G-code over Moonraker (port 7125).
- **Prusa:** the thumbnail from PrusaLink.
- **Klipper / Snapmaker U1:** the slicer's thumbnail from Moonraker (or from the G-code, like Creality).
- **Elegoo:** Neptune 4 like Klipper; Centauri Carbon and resin printers: no preview yet (drawing of the printer instead).
- **Anycubic:** no preview yet (drawing of the printer instead).

Without a stored file the card shows ring and time, but no picture.

### Camera of Bambu Lab X1, H2 and P2S (Bambuddy)

These printers send their camera as H.264 video, which the display cannot decode. [Bambuddy](https://github.com/maziggy/bambuddy), a free program on an always-on computer in your network (Docker), converts it into pictures.

1. Set up Bambuddy with your printers, and check that it shows their cameras (on the printer: **LAN Mode Liveview** on).
2. On the display: **Settings → Bambuddy → Set up**, and enter the address of the computer (e.g. `192.168.1.20`) and, only if Bambuddy has a login, an API key. It is the same setting as for the [plate-clear button](#bambuddy-plate-clear-button); for the camera alone a key with **Read Status** is enough.

When an address is set, Bambuddy is used for all Bambu Lab printers it knows, also A1 and P1: most printers serve only one viewer at a time, and Bambuddy shares the picture. Whoever looks first sets the picture rate for all.

## SD card

Format the card as **FAT32** and insert it before switching the display on. Open Deck creates these folders:

| Folder / file | Content |
|---|---|
| `/backgrounds/` | your screensaver backgrounds: **JPG** (baseline, not progressive), any size; they are scaled to fill the screen and darkened a little so the clock stays readable |
| `/opendeck/cache/` | preview images of print jobs (the newest 60; "Clear previews" in the settings deletes them) |
| `/opendeck/backup.json` | backup of printers and settings, updated automatically a few seconds after a change |

**The backup file contains your WiFi password, the printers' access codes / passwords and the Bambuddy API key in plain text.** Keep the card at home, and don't share the file.

## Bambuddy: plate-clear button

Optional, for Bambu Lab printers that are managed by [Bambuddy](https://bambuddy.cool), a print farm server in your own network. After a print Bambuddy holds the queue until somebody confirms that the build plate is empty. Open Deck does what the [BamButton](https://wiki.bambuddy.cool/community/bambutton/) does, for all printers at once: while Bambuddy waits, the card shows a blinking **Plate cleared** button. Take the print off, tap it, and Bambuddy starts the next queued print.

1. In Bambuddy: switch on **Require plate-clear confirmation** in the settings.
2. In Bambuddy: **Settings → API Keys**, create a key with **Read Status** and **Control Printer** (this one is off by default). Not needed if your Bambuddy has no login.
3. On the display: **Settings → Bambuddy → Set up**, enter the address (e.g. `192.168.1.20:8000`) and the key. The key is long; it can also be pasted over USB, in a serial monitor at 115200 baud: `set bbkey bb_…`

The printers are matched by their serial number; there is nothing else to set up. Good to know:

- **The next print may start right away**, so the display asks before it confirms a plate. Switch that off in the settings for one-tap confirmation.
- The button is also on the detail page and in the card's menu, and works while the printer is switched off. In the screensaver, printers that wait are orange.
- If Bambuddy cannot be reached, the plate is *not* confirmed and the display says so. If it stays away, the button disappears until it is back.
- Plain `http` in the local network only, no `https`.

## Bambuddy: print queue

With the same setup (an API key with **Read Status** is enough, and no plate-clear confirmation is needed) Open Deck shows what Bambuddy prints next on each Bambu Lab printer:

- **Card:** the number of waiting prints next to the state; tap it for the queue. While nothing is printing, also the name of the next print.
- **Detail page:** the next print; tap it for the queue. Also in the card's menu.
- **Queue:** the running print and the waiting ones in the order in which Bambuddy starts them, with filament, print time and weight, up to 10 per printer. **Next** marks the one that starts by itself next; Bambuddy passes over prints with **Manual start** and those planned for later. Yellow: Bambuddy's reason why a print does not start. "Any P1S": a print for any printer of this model, so another one may take it.

The queue is updated every 20 seconds and when a print starts or ends. Prints are added, moved and removed in Bambuddy.

## Updates over WiFi

After the first install the display appears in the network as `open-deck`: `pio run -t upload --upload-port open-deck.local`. To protect updates, set `OTA_PASSWORD` in `src/config.h` before building.

## Troubleshooting

- **Serial log:** connect USB and open a serial monitor at 115200 baud (`pio device monitor`). Every start prints why the display started (power on, crash, watchdog …) and the stored printers.
- **Picture or screen freezes:** Settings → Firmware shows the free fast memory and the lowest value since the start; WiFi stops working when it runs out. If the interface itself hangs, the display restarts after 30 seconds ("Last start: task watchdog").
- **Printer offline:** check the IP address (it can change with DHCP; Bambu Lab printers are followed automatically), and that printer and display are in the same network.
- **"Wrong code":** Bambu access code or PrusaLink password is wrong (Klipper: Moonraker wants a login, enter an API key); tap **Edit printer** on the card.
- **"LAN mode off"** (Anycubic Kobra): switch on LAN mode on the printer (Settings → Network); the display connects again by itself within half a minute.
- **No "Plate cleared" button** (Bambuddy): Settings → Bambuddy shows whether the server answers, accepts the key and knows your printers (compare the serial numbers).
- **Camera:** printers that only stream H.264 video (Creality K2 / SparkX, Elegoo resin, Anycubic) are not supported; decoding video is too heavy for the display. Bambu X1 / H2 / P2S need [Bambuddy](#camera-of-bambu-lab-x1-h2-and-p2s-bambuddy). A few pictures per second are normal (expected: about 3 at 1920 × 1080, more for smaller pictures). The Bambu A1 / P1 cameras send only about one per second or less. The serial log shows picture size, rate and decoding time.

## Settings at build time (`src/config.h`)

| Setting | Meaning |
|---|---|
| `OTA_HOSTNAME` | network name for updates |
| `OTA_PASSWORD` | optional update password |
| `DEFAULT_TZ` | time zone at first start (changeable in the settings) |
| `MAX_PRINTERS` | 8 |
| `CAMERA_FAST_JPEG` | 1 = fast JPEG decoder for the camera (Espressif), 0 = only the slow one |
| `DEFAULT_APP_NAME` | name in the top bar (changeable in the settings) |
| `DEBUG_MQTT` | 1 = print every printer report to the serial monitor |

The file holds no personal data: WiFi and printers are entered on the touchscreen.

## For developers

### Project layout

| Path | Content |
|---|---|
| `src/board.cpp` | RGB panel driver (double frame buffer, bounce buffers), GT911 touch, CH422G IO expander |
| `src/net.cpp` | WiFi, Bambu Lab search (SSDP), MQTT over TLS, status parsing, commands |
| `src/creality.cpp` | Creality OS driver (WebSocket) |
| `src/prusa.cpp`, `src/http_util.cpp` | PrusaLink driver; small HTTP client with Digest login |
| `src/moonraker.cpp` | Klipper / Snapmaker U1 driver (Moonraker HTTP API) |
| `src/elegoo.cpp` | Elegoo driver (SDCP V3 over WebSocket; Neptune 4 goes to the Moonraker driver) |
| `src/anycubic.cpp` | Anycubic driver (Kobra LAN mode: HTTP login + MQTT over TLS; Photon: TCP 6000) |
| `src/bambuddy.cpp` | Bambuddy server (HTTP API): connection, plate-clear button, queue |
| `src/discover.cpp` | network search for Creality / Prusa / Klipper / Elegoo / Anycubic |
| `src/thumb.cpp` | preview images (Bambu FTPS + 3MF, Creality G-code, PrusaLink, Moonraker), SD cache |
| `src/camera.cpp`, `src/jpeg.cpp` | live camera view (JPEG / MJPEG cameras, Bambuddy); JPEG decoder |
| `src/storage.cpp`, `src/backup.cpp`, `src/sdcard.cpp` | settings in NVS flash, SD backup, SD card |
| `src/ui_*.cpp`, `src/saver.cpp`, `src/ui_theme.cpp` | user interface, screensaver, looks |
| `src/printer_art.cpp` | drawn printer pictures and icons |
| `src/serial_cmd.cpp`, `tools/screenshot.py` | USB commands and screenshots (testing, documentation) |
| `web/`, `.github/workflows/build.yml` | web installer; GitHub build and release |
| `include/lv_conf.h`, `platformio.ini` | LVGL and build settings (incl. ESP-IDF tuning) |

### Screenshots and USB commands

With the display on USB (close any serial monitor first):

```
pip install pyserial
python tools/screenshot.py COM8 overview.png
python tools/screenshot.py COM8 detail.png "detail 0"
```

Commands that can run before the picture is taken, or in any serial monitor:
- `tab 0`–`tab 3`, `detail N`, `filament N`, `queue N`, `edit N`, `add`, `name`, `saver`, `close`, `scroll Y`
- `tap X Y` (simulated touch), `mem` (memory and stack)
- test mode: `demo 1|0`, `docs 1` (plain top bar), `hold N` (fixed sample states)
- `theme N`, `set bright|nmode|nfrom|nto|sbg|bbaddr|bbkey|bbask …`, `backup`

The full list is at the top of `src/serial_cmd.cpp`. Pictures are stretched to 862×480 because the panel's pixels are not square.

### Releases

Every push to `main` builds the firmware on GitHub and updates the web installer. For a new version: raise `FW_VERSION` in `src/config.h`, commit, push, then create a tag like `v0.3.1` (push it, or create it with **Draft a new release** on GitHub). The tag creates a GitHub release with `firmware.factory.bin` (complete image) and `firmware.bin` (update only). One-time setup: repository **Settings → Pages → Source: GitHub Actions**.

## License

Open Deck is free for **noncommercial use** under the [PolyForm Noncommercial License 1.0.0](LICENSE.md): personal use, hobby projects, research, schools and nonprofit organizations. You may build it, change it and share it, as long as it is not for commercial purposes and the license notice is kept. Selling it, or using it in a commercial product or service, needs separate permission from the author.

Third-party parts keep their own licenses:

- Fonts: Inter, SIL Open Font License 1.1 (`licenses/Inter-OFL.txt`).
- Icons: Google Material Icons, Apache License 2.0 (`licenses/MaterialIcons-Apache-2.0.txt`).
- Libraries (downloaded at build time): LVGL (MIT), ArduinoJson (MIT), ESP_NEW_JPEG (Espressif MIT License, only for Espressif chips).
- Web installer: ESP Web Tools (Apache License 2.0), loaded from a CDN.

Open Deck is an independent project and is not affiliated with or endorsed by Bambu Lab, Creality, Prusa Research, Snapmaker, Elegoo, Anycubic, Bambuddy or BamButton. All product names are trademarks of their owners.
