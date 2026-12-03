# To-do

Known issues and planned changes for a later release.

## Bugs

- [x] **Snapmaker U1 always returns to "Finished" instead of staying "Idle".**
  Fixed: `src/moonraker.cpp` computed the job start time again on every poll
  (`now - total_duration`). After the print `total_duration` stops but the clock goes on,
  so the start time changed every 2 s, the job key of the dismissed "Finished" no longer
  matched and the message came back. The start time is now taken once per job (from the
  Moonraker job history, so it is also the same after a restart of the display).

- [ ] **Restart sometimes hangs until the watchdog resets the board.**
  Seen when leaving test mode (`demo 0`, about 1 in 3 to 1 in 8 restarts), also with an
  Elegoo printer connected. The board comes back by itself a few seconds later
  ("Last reset: other watchdog", backtrace corrupted). Not caused by the Elegoo code:
  happens without any network task (test mode starts no WiFi). Check what
  `ESP.restart()` waits for (RGB panel / PSRAM bounce buffers?).

## Ideas

