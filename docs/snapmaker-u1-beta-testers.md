# Looking for Klipper / Snapmaker U1 owners to test Open Deck (beta)

**Open Deck** is a free, open-source touch display (Waveshare ESP32-S3 7") that shows all your 3D printers at a glance: progress, time left, temperatures, preview image, pause/stop. It runs **completely local**: no cloud, no Raspberry Pi, no Home Assistant. It already works with Bambu Lab and Creality printers.

Klipper support is written from the **Moonraker API** and works with any Klipper printer that runs Moonraker: the **Snapmaker U1** (Klipper + Snapmaker's Moonraker fork), Voron, RatRig, Sovol, Elegoo, self-built printers and so on. It **has not been tested on a real printer yet**.

**What you need:** the Waveshare ESP32-S3-Touch-LCD-7, Chrome or Edge, a Klipper printer with Moonraker in the same network, and its **IP address** (the address you open Mainsail / Fluidd with, or on the U1: printer screen > network settings).

**How to help:**
1. Install it in the browser: https://mateomodar.github.io/Open-Deck/
2. Settings > Add Printer. The printer should show up in the list after a while (network search on port 7125). If not: **Enter manually** > Maker "Klipper / U1 (beta)", name and IP address. Leave the API key empty (only needed if Moonraker asks for a login).
3. Start a print and tell us what works:
   - status (preparing / printing / paused / finished), progress, time left, layer
   - nozzle and bed temperature (with several toolheads the active one is shown), chamber if you have a sensor with "chamber" in its name
   - preview image of the model (the slicer must embed thumbnails)
   - pause / resume / stop and the 4 speed steps on the detail page
   - live camera (detail page, needs a webcam with an MJPEG stream or JPEG snapshot URL in Moonraker)
4. If something does not work: connect the display's **UART** USB-C port, open a serial monitor (115200 baud) and post the lines starting with the printer name (e.g. `[Voron] Moonraker on port 7125`).
5. Very helpful as well: the output of these two addresses in a browser while a print runs (replace the IP):
   - `http://<printer-ip>:7125/printer/objects/list`
   - `http://<printer-ip>:7125/printer/objects/query?print_stats&display_status&toolhead&heater_bed`

**Not supported:** Snapmaker 2.0 (A150 / A250 / A350), J1 / J1s and Artisan. They use other, undocumented protocols. Creality printers with Creality OS have their own driver (choose "Creality").

Feedback and logs: https://github.com/mateomodar/Open-Deck/issues
