# Improvements over the original project

This firmware started as a fork of [dkjonas/Wavin-AHC-9000-mqtt](https://github.com/dkjonas/Wavin-AHC-9000-mqtt) (last upstream change 2022). This document lists everything that has been changed since, what it does and why. It is the detailed reference; the README gives the short version.

Commit hashes refer to this repository.

## Overview

| Area | Before | Now |
|---|---|---|
| Updating the firmware | USB only, module removed from the controller | Over WiFi (OTA), password protected |
| Installations with more than one controller | One configuration, edited by hand per module | One build environment per module |
| Configuration errors | Found when the module does not work | Build stops with a clear error |
| Firmware version | Not shown | Git commit shown on the device in Home Assistant |
| MQTT library | PubSubClient 2.6 (2018) | PubSubClient3 (maintained), with fix for broken writes |
| MQTT connection | Frequent drops on a module with many channels | Stable; reconnects only on network events |
| Discovery messages | Sent again on every reconnect | Sent once after start of the module |
| Connect attempts to a broker that refuses | Many a second | At most one every 5 s |
| Modbus requests per channel | 5 | 3 |
| Unused channels | Read on every poll | Read once an hour |
| Modbus timeout | 1 s, no retry | 250 ms, one retry |
| Modbus error replies | Not recognised (waited the full timeout) | Recognised at once |
| Modbus replies | Not checked for length | Too long replies cut to size, too short ones rejected |
| Home Assistant | Loose entities named after the MAC and Modbus index 0–15 | One device per module, channels CH1–CH16 as on the controller |
| Writes to the controller | Standby 5 °C written to every channel on every reconnect | Only when Home Assistant sends a command |
| Invalid setpoints | Written to the controller | Ignored |
| Standby temperature | Fixed 5 °C in the code | Setting in Home Assistant, with a check |
| Battery sensors | Always, also for wired thermostats | Only when `THERMOSTAT_BATTERY` is true |
| Diagnostics | None | 12 diagnostic entities on the device |

## 1. Build and deployment

### OTA updates over WiFi (ffb0f55)
- **What:** After one flash over USB, the module is updated over WiFi with `pio run -e module1_ota -t upload`. The upload needs the OTA password. If an update is interrupted, the module keeps the old firmware.
- **Why:** The module sits in the controller cabinet and is powered by the controller. Before, every update meant removing it, connecting a PC by USB and putting it back. Now an update usually takes under a minute from the desk, and it is safe to try out a change and roll back.

### More than one module (ffb0f55)
- **What:** One build environment per module (`module1`, `module2`, and `_ota` variants). Shared settings (WiFi, MQTT server, OTA password) are entered once; MQTT login and hostname are per module.
- **Why:** Larger houses often have more than one controller, for example one for each floor, and each controller needs its own module. Before, the configuration had to be edited by hand before each build, which is easy to get wrong.

### Configuration check (ffb0f55)
- **What:** `wavin_config.py` stops the build while a setting for the selected module is still a placeholder or invalid, and passes the hostname and password to the OTA upload.
- **Why:** A module built with a placeholder connects to nothing and gives no hint why. Now the error shows at build time.

### Private settings only in `PrivateConfig.h` (ffb0f55)
- **What:** All private and installation-specific values are in one file, which holds placeholders in the repository.
- **Why:** Keeps passwords out of the code and out of commits.

### Firmware version on the device (e397882)
- **What:** The build passes the short git commit hash to the firmware, with `-dirty` for uncommitted changes. Home Assistant shows it as the device's firmware version.
- **Why:** You can see in Home Assistant exactly which code each module runs, and whether it was a test build.

### Pinned toolchain (ffb0f55, 4d29403)
- **What:** The ESP8266 platform (4.2.1, Arduino core 3.1.2) and the MQTT library are pinned to exact versions.
- **Why:** The same source always gives the same firmware, also years later.

## 2. MQTT connection stability

### PubSubClient3 instead of PubSubClient 2.6 (4d29403)
- **What:** The maintained fork, pinned to a commit that closes the connection when a write only partly succeeds.
- **Why:** With the old library, a write that was cut off on a weak WiFi link left half a packet on the connection. The broker then read the next packet as the rest of the broken one ("malformed packet") and dropped the module.

### Keepalive 60 s, socket timeout 5 s (6d5831f)
- **What:** Keepalive 60 s (was 15 s) and socket timeout 5 s (was 15 s).
- **Why:** On a module with many channels, a slow poll could block the main loop longer than the broker's 1.5 × keepalive, and the broker dropped the module. The shorter socket timeout keeps a broker that does not answer from blocking the module longer than the OTA timeout.

### WiFi power saving off (6d5831f)
- **What:** The WiFi radio stays on (`WIFI_NONE_SLEEP`).
- **Why:** With power saving, the module only listens at the access point's beacons, which adds delay to every message. Costs about 50 mA at 3.3 V, which the controller supplies easily.

### WiFi settings not stored in flash (6d5831f)
- **What:** `WiFi.persistent(false)`.
- **Why:** The settings come from the firmware on every start, so there is no stale copy in flash and no flash wear.

### MQTT and OTA serviced during the poll (d9c87bc)
- **What:** The original already serviced MQTT after each channel. Now MQTT and OTA are serviced at the start of every channel, also for channels that are skipped.
- **Why:** Commands from Home Assistant are handled within one channel's read time, and an OTA upload is answered also while a long poll is running.

### Discovery only after start of the module (711727a)
- **What:** The Home Assistant discovery messages are sent once after the module starts, not again on every reconnect. They are retained by the broker. A message that fails is sent again on the next poll, and a channel taken into use later is announced when it is first found.
- **Why:** Discovery is the largest traffic the module sends. Sending it for every channel on every reconnect added load exactly when the network was already unstable.

### Pause between connect attempts (3741ba3)
- **What:** At most one attempt to connect to the broker every 5 s. The first attempt after a lost connection is made at once.
- **Why:** A broker that refuses at once (stopped, restarting, wrong login) was tried many times a second, flooding the network and the broker's log.

## 3. Modbus communication

### Error replies recognised (49757b6)
- **What:** An error reply from the controller (function code with the high bit set, e.g. 0xC3) is recognised.
- **Why:** Before, the module did not see it as a reply and waited the full timeout for every such request.

### Timeout 250 ms and one retry (b9eceb3)
- **What:** The receive timeout is 250 ms (was 1 s). A request without a valid reply (timeout or CRC error) is sent once more; error replies are not retried.
- **Why:** The controller answers within about 60 ms (longest measured reply 56 ms), and a request it misses is not answered later. Waiting 1 s only made the poll slow. In practice about 98 % of retries succeed, so values that were simply lost before now get through.

### Fewer requests per channel (006564e, cd0f5ba)
- **What:** Each channel is read with 3 requests instead of 5: the channel registers (output and thermostat) in one, the packed data (setpoint, standby temperature and mode) in one, and the thermostat. The thermostat read is 1 register for wired thermostats (was 11).
- **Why:** A shorter poll and less load on the bus. Measured on a controller with 11 channels: the poll went from about 1160 ms to 760 ms, and the number of timeouts fell about 40 %.

### Unused channels skipped (d9c87bc)
- **What:** Channels without a thermostat are read at start and then once an hour.
- **Why:** They do not change in normal use. A thermostat learned into a new channel still shows up within an hour, or at once if the module is power cycled.

### Replies checked more strictly (b47e219, 006564e)
- **What:** A reply is copied only up to the size of the reply buffer, and a read fails when the reply has fewer registers than asked for.
- **Why:** A longer reply could overwrite memory, and a shorter one left old values in place that were then published as new.

## 4. Home Assistant integration

### One device per module (e397882)
- **What:** All entities of a module (thermostat channels, settings, diagnostics) belong to one device, named after the module's hostname.
- **Why:** Before, the entities were loose, named like `floorXXXXXXXXXXXX_3_climate`. Now there is one device page per controller, and the entities get readable names such as "Wavin … Channel 4".

### Channel numbers as on the controller (e397882)
- **What:** Topics and entities use `ch1`–`ch16`, the numbers printed on the controller, instead of the Modbus index 0–15. Commands for invalid channels are ignored.
- **Why:** Channel 4 in Home Assistant is CH4 on the controller, which removes a classic off-by-one mistake when naming rooms.

### Standby temperature as a setting (aefff8b, 006564e, 9bd6a18)
- **What:** A "Standby temperature" setting on the device shows the temperature the controller holds a channel at in mode "off", and changes it for all used channels. A diagnostic sensor "Standby temperature check" shows Problem when the channels do not all have the same value, e.g. after one was changed on the controller.
- **Why:** Before, it was fixed at 5 °C in the code and written without being asked (see 5).

### Battery sensors only for battery thermostats (cd0f5ba)
- **What:** Setting `THERMOSTAT_BATTERY` in `main.cpp`, false by default.
- **Why:** Wired thermostats have no battery, but every channel got a battery sensor with a meaningless value.

## 5. Safe use of the controller

### Write only on a command (e397882)
- **What:** The firmware writes to the controller only when Home Assistant sends a command (setpoint, mode or standby temperature).
- **Why:** The original wrote 5 °C as standby temperature to every used channel on every MQTT reconnect. With an unstable connection that meant many unrequested writes.

### Setpoints validated, temperatures rounded (b47e219)
- **What:** A setpoint outside the allowed range, empty or not a number, is ignored. A setpoint is rounded to the nearest 0.1 °C before it is written.
- **Why:** A wrong or empty message could set a channel to 0 °C. The conversion used to cut off the decimals, and as a value like 20.3 is stored inside the module as 20.2999…, it was written to the controller as 20.2. Home Assistant's own 0.5 °C steps were not affected, but setpoints from automations or scripts could be.

## 6. Diagnostics (d9c87bc, c8e594d, b9eceb3, 9bd6a18)

Published once a minute as one retained JSON message to `heat/floor<MAC>/diag`, and shown as diagnostic entities on the device:

| Entity | Shows |
|---|---|
| Poll time, Poll time max | How long a read of all channels takes |
| Modbus reply max | Longest reply time from the controller |
| Modbus timeouts, Modbus errors | Requests not answered, error replies and CRC errors |
| MQTT reconnects | Lost connections since start |
| Uptime | Time since start |
| WiFi signal | RSSI in dBm |
| Free memory, Largest free block | A largest block that keeps falling shows memory fragmentation |
| Reset reason | Why the module last started (power on, watchdog, exception, …) |
| Standby temperature check | OK/Problem, see 4 |

The "Modbus timeouts" sensor also holds all fields as attributes: timeouts per register type, retries and successful retries, last exception code and the last request that timed out.

**Why:** Before, there was no way to tell from Home Assistant whether a problem was the WiFi, the MQTT connection or the Modbus bus. These sensors found the causes of the problems above, and they give history in Home Assistant.

## 7. Code quality

- Timers measure elapsed time by subtraction, so they stay correct when `millis()` wraps around after 49 days; uptime is counted in 64 bits (006564e, d9c87bc).
- A command asks for an immediate poll with a flag instead of resetting the poll timer (006564e).
- All conversion between channel number and Modbus index is in four small functions (e397882).

## Breaking changes from the original

- Topics, discovery topics and unique ids changed (channel numbers, device). Existing Home Assistant entities are replaced by new ones; old retained discovery messages on the broker should be removed.
- Mode "off" uses the standby temperature stored in the controller, no longer a forced 5 °C.
- Battery thermostats need `THERMOSTAT_BATTERY = true`.

## Known limitations and design choices

- **Discovery after deleting a device:** A device or entity deleted in Home Assistant comes back only when the module restarts, as discovery is not resent on reconnect.
- **Commands while offline:** Commands are sent with QoS 0 and a clean session. A command sent while a module is offline is lost. Home Assistant then keeps showing the old value, because it shows only what the module reads back from the controller.
- **Standby temperature:** Shown as one value per module. Different values per channel are possible on the controller, but shown as Problem.
- **Other controller modes:** Only "heat" (manual) and "off" (standby) are supported.
