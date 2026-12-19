# Wavin-AHC-9000-mqtt
This is a MQTT interface for Wavin AHC-9000 developed for the ESP8266, with the goal of being able to control this heating controller from a home automation system such as [Home Assistant](https://www.home-assistant.io/).

The project started as a fork of [dkjonas/Wavin-AHC-9000-mqtt](https://github.com/dkjonas/Wavin-AHC-9000-mqtt), and has since been extended a lot.

<br>

## Features
- **Control every room.** Setpoint, mode and room temperature for each channel on the controller.
- **Optimized for Home Assistant.** Topics and discovery follow Home Assistant's data model, so each controller shows up as a ready-made device with all its channels, settings and diagnostics. The plain MQTT topics are ready for any other home automation system too.
- **Stable and responsive.** Commands reach the controller quickly, also when a script sets every room in the house in one go, and Home Assistant always shows what the controller actually holds.
- **Safe for the Wavin controller.** Writes to the controller only when you give a command, and ignores invalid setpoints.
- **Built-in diagnostics.** See in Home Assistant how the WiFi, MQTT connection and Modbus bus are doing.
- **Easy to maintain.** Updates over WiFi, support for more than one controller, and the firmware version shown in Home Assistant.

### Compared to the original project
The original project showed that the AHC-9000 can be read and controlled over MQTT, and its Modbus code is still the core of this firmware. Since then, the MQTT connection and the Modbus communication have been reworked and optimized for a stable and responsive module, the Home Assistant integration has been rebuilt, and OTA updates, diagnostics and support for more than one controller have been added. Each change, and why it was made, is listed in [doc/IMPROVEMENTS.md](/doc/IMPROVEMENTS.md).

<br>



## Hardware
The AHC-9000 uses modbus to communicate over a half duplex RS422 connection. It has two RJ45 connectors for this purpose, which can both be used. 
<BR>
The following schematic shows how to connect an ESP8266 to the AHC-9000:
<br>

![Schematic](/electronics/schematic.png)

Components with links to devices on eBay
* ESP8266.
  <br> [NodeMCU Lua Amica V2 ESP8266 ESP12F Module CP2102 WiFi IoT Unsoldered Arduino DIY](https://www.ebay.de/itm/143790404692 )
* 24V to 3v3 switchmode converter
  <br> [DC-DC 3V 5V 12V 24V 36V 48V Buck Adjustable Step Down Voltage Converter Module](https://www.ebay.de/itm/272806096268).
* RS422 to TTL converter
  <br> [MAX3485 TTL to RS485 UART Converter Serial Adapter Module 3.3V-5V for Node](https://www.ebay.de/itm/185483701909)

<br>

### ESP8266 pinout
Pinout diagram of the NodeMCU ESP8266.

![8266 Pin-out](/electronics/8266pinout.png)

<br>

### Supply voltage
Note that the 8266 has three different options for powering the board.
- USB power supply
- 5 to 12 VDC using Vin pin
- 3.3 VDC using 3v3 pin

Since we are using a voltage converter, we will be feeding the 3.3 VDC pin directly, thus not needing the onboard voltage regulator.

<br>

### UART
Although there are two UARTs(0 and 1) available to NodeMCU, UART 1 is not capable of receiving data and is therefore transmit only.
- UART0 is mapped to pins GPIO1 (TX) and GPIO3 (RX), with the option to remap to GPIO15 (TX) and GPIO13 (RX). 
- UART1 is mapped to GPIO2 (TX).

In this design, we will be using UART0 with mapped pins to avoid any conflict with the Serial monitor on the USB.

Refer to more documentation:
- [NodeMCU official docs on UART](https://nodemcu.readthedocs.io/en/release/modules/uart/)
- [Arduino serial library](https://github.com/esp8266/Arduino/blob/master/doc/reference.rst#serial)


<br>

### Final design
The final design can look something like this:

![Final](/electronics/20230629_213530-small.jpg)

<br>



## Software

### Setup
Install Visual Studio Code, and install Platform.IO plugin.
<br>
Install [USB driver CP210x USB to UART](https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers) from Silicon Labs. Once downloaded, right click on ````silabser.inf```` and select Install. Plug in the ESP8266 using USB, and double-check in Device Manager that the devices shows up under Ports (COM & LPT) and is listed as ````Silicon Labs CP210x USB to UART Bridge (COMX)````.

<br>

### Bootloader mode
The ESP8266 will enter the serial bootloader when GPIO0 is held low on reset. Otherwise it will run the program in flash. <br>
The Flash BTN on the NodeMCU board pulls GPIO0 low when pressed. However, the automatic bootloader will automatically set the device into Firmware Download Mode when flashing the board through the USB interface. As such, there should be no need to press the Flash BTN. For more info, refer to the [official docs](https://docs.espressif.com/projects/esptool/en/latest/esp8266/advanced-topics/boot-mode-selection.html). <br>
In fact, the Flash BTN can be used as an Input BTN. Set ````pinMode(0, INPUT_PULLUP)```` and you will read LOW if the button is pressed.

<br>

### Configuration
All private settings are entered in `src/PrivateConfig.h`.

The project supports more than one module, because each Wavin AHC 9000 controller needs its own ESP8266 module. An installation with two controllers (for example one for each floor) therefore needs two modules. They run the same firmware, but each needs its own MQTT login and network hostname. MQTT topics are kept apart automatically by the module's MAC address. To add a third module, copy a module block in `PrivateConfig.h` and the `module2`/`module2_ota` environments in `platformio.ini`, and change the number to 3.

- Shared by all modules: `WIFI_SSID`, `WIFI_PASS`, `MQTT_SERVER` and `OTA_PASSWORD` (letters and digits only).
- One block per module: `MQTT_USER`, `MQTT_PASS` and `OTA_HOSTNAME` (a network device name of your choice). The device in Home Assistant is named after `OTA_HOSTNAME`, e.g. `wavin-ground-floor` becomes "Wavin Ground Floor".
- `MIN_TEMP`, `MAX_TEMP` and `TEMP_STEP`: the setpoint range and step shown in Home Assistant. Setpoints outside the range are ignored.

The build stops with an error while a value for the selected module is still a placeholder (checked by `wavin_config.py`).

`PrivateConfig.h` holds placeholders in the repository. Do not commit your own values.

Settings in `src/main.cpp`:
- `THERMOSTAT_BATTERY`: set to `true` if you have battery thermostats, to get a battery sensor per channel. The default `false` is for wired thermostats, which have no battery.

<br>

### Firmware version
The build puts the short git commit hash into the firmware, and Home Assistant shows it as the device's firmware version. It ends in `-dirty` when the code differs from the commit (changes to `PrivateConfig.h` are not counted). This way you can always see which code a module runs.

<br>

### Compiling using Visual Studio Code
Using Visual Studio Code, open the directory containing `platformio.ini` from this project. There is a build environment per module: `module1` and `module2` (upload over USB), and `module1_ota` and `module2_ota` (upload over WiFi). If you only have one module, use `module1`. If you use a different board than nodemcu, remember to change the `board` variable in `platformio.ini`.

<br>

### Compiling using Claude Code
Instead of Visual Studio Code, you can let [Claude Code](https://claude.com/claude-code) build and flash the firmware. Open Claude Code in the project folder and ask it to build and flash. You don't need Visual Studio Code for this. Claude Code installs PlatformIO Core and the ESP8266 build tools when needed, but the USB driver (see Setup) must be installed by you.

<br>

### OTA updates (over WiFi)
The firmware supports OTA (over-the-air) updates, so a module can be updated without removing it from the Wavin controller.

1. The first time, flash the module over USB: `pio run -e module1 -t upload`. Unplug the RJ45 cable first, so the module is not powered from both USB and the Wavin controller.
2. After that, update it over WiFi while it is in service: `pio run -e module1_ota -t upload`. The module is found by its `OTA_HOSTNAME`. If the name cannot be resolved, add `--upload-port <ip address>`.

Good to know:
- The PC must allow incoming connections for Python on private networks (Windows Firewall asks the first time), because the module connects back to the PC during the upload.
- If an update is interrupted, the module keeps running the old firmware.
- The module disconnects from MQTT during the update and reconnects after the restart.

<br>



## Testing
Assuming you have a working MQTT broker setup, you should now be able to control your AHC-9000 using MQTT. 

<br>

### MQTT Broker Setup
You can have the MQTT broker running in your Home Assistant. Refer to the official documentation [Home Assistant Add-on: Mosquitto broker](https://github.com/home-assistant/addons/blob/master/mosquitto/DOCS.md).

<br>

### Test with MQTTX App
[MQTTX](https://mqttx.app/) is a free MQTT client for the PC, which shows all messages on the broker.

1. **Connect:** In MQTTX, add a connection to your broker with an MQTT user.
2. **Read:** Subscribe to `heat/#` and plug the module into the Wavin controller. Within a few seconds you see a message for every value. For example, topic `heat/floorXXXXXXXXXXXX/ch2/target` holds the setpoint of channel CH2 on the controller, such as `21.0`. `XXXXXXXXXXXX` is the MAC address of the module.
3. **Find a room:** Change the setpoint on a room thermostat. Within 5 seconds, a new value shows up on `.../chN/target`, and `chN` is the channel of that room.
4. **Write:** Publish a new setpoint to the same topic with `_set` added, e.g. topic `heat/floorXXXXXXXXXXXX/ch2/target_set` with payload `21.5`, QoS 0 and Retain off. A moment later `.../ch2/target` shows `21.5`, read back from the controller.

Do not set Retain on commands: the broker would then send the command again every time the module connects.

Yah! Test successful.

<br>

### MQTT topics
`XXXXXXXXXXXX` is the MAC address of the ESP8266, and `chN` is the channel as numbered on the controller (`ch1` to `ch16`). Only channels with a thermostat are published.

| Topic | Direction | Content |
|---|---|---|
| `heat/floorXXXXXXXXXXXX/online` | module → | `True` or `False` (retained, `False` is the last will) |
| `heat/floorXXXXXXXXXXXX/chN/current` | module → | Room temperature, e.g. `21.4` |
| `heat/floorXXXXXXXXXXXX/chN/target` | module → | Setpoint, e.g. `21.5` |
| `heat/floorXXXXXXXXXXXX/chN/mode` | module → | `heat` or `off` |
| `heat/floorXXXXXXXXXXXX/chN/output` | module → | `heating` or `off` (floor heating valve) |
| `heat/floorXXXXXXXXXXXX/chN/battery` | module → | Battery level in %, only with `THERMOSTAT_BATTERY` |
| `heat/floorXXXXXXXXXXXX/standby` | module → | `{"value": 5.0, "check": "ok"}`, `check` is `problem` when the channels have different standby temperatures |
| `heat/floorXXXXXXXXXXXX/diag` | module → | Diagnostics as JSON, once a minute |
| `heat/floorXXXXXXXXXXXX/chN/target_set` | → module | New setpoint |
| `heat/floorXXXXXXXXXXXX/chN/mode_set` | → module | `heat` or `off` |
| `heat/floorXXXXXXXXXXXX/standby_set` | → module | New standby temperature for all channels |

All values from the module are retained. The module reads the controller every 5 seconds and publishes a value only when it has changed. A command is written to the controller at once and the result is read back right after, so the topics always show what the controller actually holds.

<br>



## Integration with Home Assistant
If you have the [MQTT integration](https://www.home-assistant.io/integrations/mqtt/) set up in [Home Assistant](https://home-assistant.io/), nothing more is needed: MQTT discovery is on by default, and each module shows up by itself as a device under Settings → Devices & services → MQTT.

![Wavin modules as devices in the MQTT integration](/doc/HA_devices.png)

<br>

### The device
Each module is one device, named after its `OTA_HOSTNAME`, with the firmware version shown on the device page.

**Controls:** a climate entity "Channel N" for each channel with a thermostat, N as numbered on the controller.
- Room temperature, setpoint and mode: `heat` (the controller holds the setpoint) or `off` (the controller holds the standby temperature).
- The action shows if the floor heating valve of the channel is open (heating) or closed.
- With `THERMOSTAT_BATTERY`, also a battery sensor per channel.

**Configuration:** "Standby temperature", the temperature the controller holds a channel at in mode `off`. A change is written to all channels in use.

**Diagnostics:**

| Entity | Shows |
|---|---|
| Poll time, Poll time max | How long a read of all channels takes |
| Modbus reply max | Longest reply time from the controller |
| Modbus timeouts | Requests the controller did not answer. Its attributes hold details: timeouts per register type, retries and successful retries, the last request that timed out |
| Modbus errors | Error replies and CRC errors |
| MQTT reconnects | Lost connections to the broker since start |
| Uptime | Time since the module started |
| Reset reason | Why the module last started, e.g. power on, OTA update, watchdog or exception |
| WiFi signal | Signal strength in dBm |
| Free memory, Largest free block | A largest block that keeps falling over days shows memory fragmentation |
| Standby temperature check | Problem when the channels do not all have the same standby temperature, e.g. after one was changed on the controller |

Counters and maximum values are since the module started.

<br>

### Good to know
- A device or entity deleted in Home Assistant comes back only after the module is restarted, because the discovery messages are sent once after start.
- A command sent while the module is offline is lost. Home Assistant then keeps showing the old value, because it only shows what the module reads back from the controller.
- Only the modes `heat` (manual) and `off` (standby) are supported.

<br>

### Manual configuration
If you don't want discovery, you can add the entities in `configuration.yaml` instead. Create an entry for each channel. Replace `ch1` with the channel as numbered on the controller (`ch1` to `ch16`) and XXXXXXXXXXXX with the MAC of the ESP8266 (see the topics in MQTTX).
```yaml
mqtt:
  climate:
    - name: "Kitchen floor"
      current_temperature_topic: "heat/floorXXXXXXXXXXXX/ch1/current"
      temperature_command_topic: "heat/floorXXXXXXXXXXXX/ch1/target_set"
      temperature_state_topic: "heat/floorXXXXXXXXXXXX/ch1/target"
      mode_command_topic: "heat/floorXXXXXXXXXXXX/ch1/mode_set"
      mode_state_topic: "heat/floorXXXXXXXXXXXX/ch1/mode"
      action_topic: "heat/floorXXXXXXXXXXXX/ch1/output"
      modes:
        - "heat"
        - "off"
      min_temp: 10
      max_temp: 35
      temp_step: 0.5
      availability_topic: "heat/floorXXXXXXXXXXXX/online"
      payload_available: "True"
      payload_not_available: "False"
  sensor:
    - name: "Kitchen floor battery"    # only for battery thermostats
      state_topic: "heat/floorXXXXXXXXXXXX/ch1/battery"
      availability_topic: "heat/floorXXXXXXXXXXXX/online"
      payload_available: "True"
      payload_not_available: "False"
      unit_of_measurement: "%"
      device_class: battery
```

<br>

### Upgrading from the original project
If your module runs the firmware from the project this was forked from ([dkjonas/Wavin-AHC-9000-mqtt](https://github.com/dkjonas/Wavin-AHC-9000-mqtt)), the topics and entities change, and Home Assistant gets new entities:
- Topics use `ch1`–`ch16` instead of `0`–`15`, and all entities belong to one device per module. Update automations and dashboards to the new entities, and delete the old ones.
- The old discovery messages are retained on the broker and keep the old entities alive. Remove them by publishing an empty retained message to each old config topic, e.g. `mosquitto_pub -r -n -t "homeassistant/climate/floorXXXXXXXXXXXX/0/config"` (and `.../sensor/...` for the battery sensors).
- Mode `off` now uses the standby temperature stored in the controller, instead of always writing 5 °C. Set it with the "Standby temperature" setting.
- Battery thermostats need `THERMOSTAT_BATTERY = true`.

[Claude Code](https://claude.com/claude-code) can do most of this for you: with access to your broker and Home Assistant (for example through the Home Assistant MCP server), it can find and remove the old retained topics, and move automations and dashboards to the new entities.

<br>

### Dashboard
And finally; Ohoi sailor :-D

![Thermostats on a Home Assistant dashboard](/doc/HA_data.png)
