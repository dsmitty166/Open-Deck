# Looking for Prusa owners to test Open Deck (beta)

**Open Deck** is a free, open-source touch display (Waveshare ESP32-S3 7") that shows all your 3D printers at a glance: progress, time left, temperatures, preview image, pause/stop. It runs **completely local**: no cloud, no Raspberry Pi, no Home Assistant. It already works with Bambu Lab and Creality printers.

Prusa support (PrusaLink: MK4/MK4S, MK3.9/3.5, XL, MINI+, Core One) is written from the official PrusaLink API but **has not been tested on a real printer yet**.

**What you need:** the Waveshare ESP32-S3-Touch-LCD-7, Chrome or Edge, and a Prusa printer with PrusaLink enabled (Settings > Network > PrusaLink, user `maker` + password).

**How to help:**
1. Install it in the browser: https://mateomodar.github.io/Open-Deck/
2. Settings > Add Printer > Enter manually > Maker "Prusa (beta)", IP address, user and password.
3. Tell us what works: status, temperatures, progress, preview image, pause/resume/stop.
4. If something does not work: connect the display by USB, open a serial monitor (115200 baud) and post the lines starting with the printer name.

Feedback and logs: https://github.com/mateomodar/Open-Deck/issues
