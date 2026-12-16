# Wavin-AHC-9000-mqtt
This is a MQTT interface for Wavin AHC-9000 developed for the ESP8266, with the goal of being able to control this heating controller from a home automation system.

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
Install [USB driver CP210x USB to UART](https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers) from Silicon Labs. Once downloaded, right click on ````silabser.inf```` and select Install. Plug in the ESP8266 using USB, and dobbelcheck in Device Manager that the devices shows up under Ports (COM & LPT) and is listed as ````Silicon Labs CP210x USB to UART Bridge (COMX)````.

<br>

### Bootloader mode
The ESP8266 will enter the serial bootloader when GPIO0 is held low on reset. Otherwise it will run the program in flash. <br>
The Flash BTN on the NodeMCU board pulls GPIO0 low when pressed. However, the automatic bootloader will automatically set the device into Firmware Download Mode when flashing the board through the USB interface. As such, there should be no need to press the Flash BTN. For more info, refer to the [official docs](https://docs.espressif.com/projects/esptool/en/latest/esp8266/advanced-topics/boot-mode-selection.html). <br>
In fact, the Flash BTN can be used as an Input BTN. Set ````pinMode(0, INPUT_PULLUP)```` and you will read LOW if the button is pressed.

<br>

### Configuration
All private settings are entered in `src/PrivateConfig.h`.

The project supports more than one module, because each Wavin AHC 9000 controller needs its own ESP8266 module. An installation with two controllers (for example one per floor heating manifold) therefore needs two modules. They run the same firmware, but each needs its own MQTT login and network hostname. MQTT topics are kept apart automatically by the module's MAC address. To add a third module, copy a module block in `PrivateConfig.h` and the `module2`/`module2_ota` environments in `platformio.ini`, and change the number to 3.

- Shared by all modules: `WIFI_SSID`, `WIFI_PASS`, `MQTT_SERVER` and `OTA_PASSWORD` (letters and digits only).
- One block per module: `MQTT_USER`, `MQTT_PASS` and `OTA_HOSTNAME` (a network device name of your choice).

The build stops with an error while a value for the selected module is still a placeholder (checked by `wavin_config.py`).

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
You can have the MQTT broker running in your Home Assistance. Refer to the official documentation [Home Assistant Add-on: Mosquitto broker](https://github.com/home-assistant/addons/blob/master/mosquitto/DOCS.md).

<br>

### Test with MQTTX App
Download and install [MQTTX App](https://mqttx.app/), and subscripe to topic `heat/#`. Then plug in your device to the Wavin system. You should now see data comming in.

![Final](/doc/Mqtt_GetData.png)

You can now try to change a setpoint using your thermostat in the room. This will give you the exact topic for that specific thermostat. Use that topic, but change the `target` to `target_set`, and you can now change the setpoint from your PC.

![Final](/doc/Mqtt_SetTarget.png)

Yah! Test successful.

<br>



## Integration with HomeAssistant
If you have a working mqtt setup in [HomeAssistant](https://home-assistant.io/), all you need to do in order to control your heating from HomeAssistant is to enable auto discovery for mqtt in your `configuration.yaml` ([How to make changes in HA configuration file](https://www.home-assistant.io/getting-started/configuration/)).

```
mqtt:
  discovery: true
  discovery_prefix: homeassistant
```
You will then get a climate entity for each channel in use on the controller. For battery thermostats, set `THERMOSTAT_BATTERY` to `true` in `src/main.cpp` to also get a battery sensor for each channel.

If you don't like auto discovery, you can add the entries manually. Create an entry for each channel you want to control. Replace `ch1` in the topics with the channel as numbered on the controller (`ch1` to `ch16` for CH1 to CH16) and XXXXXXXXXXXX with the MAC of the Esp8266 (can be determined with the mosquitto_sub command shown above)
```
climate wavinAhc9000:
  - platform: mqtt
    name: floor_kitchen
    current_temperature_topic: "heat/floorXXXXXXXXXXXX/ch1/current"
    temperature_command_topic: "heat/floorXXXXXXXXXXXX/ch1/target_set"
    temperature_state_topic: "heat/floorXXXXXXXXXXXX/ch1/target"
    mode_command_topic: "heat/floorXXXXXXXXXXXX/ch1/mode_set"
    mode_state_topic: "heat/floorXXXXXXXXXXXX/ch1/mode"
    modes:
      - "heat"
      - "off"
    availability_topic: "heat/floorXXXXXXXXXXXX/online"
    payload_available: "True"
    payload_not_available: "False"
    qos: 0

sensor wavinBattery:
  - platform: mqtt
    state_topic: "heat/floorXXXXXXXXXXXX/ch1/battery"
    availability_topic: "heat/floorXXXXXXXXXXXX/online"
    payload_available: "True"
    payload_not_available: "False"
    name: floor_kitchen_battery
    unit_of_measurement: "%"
    device_class: battery
    qos: 0
```

<br>

### Dashboard
And finally; Ohoi sailor :-D

![Final](/doc/HA_data.png)
