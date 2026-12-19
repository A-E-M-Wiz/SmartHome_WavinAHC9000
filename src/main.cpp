#include <ESP8266WiFi.h>
#include <ArduinoOTA.h>
#include <PubSubClient.h>
#include "WavinController.h"
#include "PrivateConfig.h"

// OTA_PASSWORD and OTA_HOSTNAME are set in PrivateConfig.h. wavin_config.py stops the build if they are not filled in.
bool otaStarted = false;

// MQTT defines
// Esp8266 MAC will be added to the device name, to ensure unique topics
// Default is topics like 'heat/floorXXXXXXXXXXXX/ch3/target', where ch3 is channel CH3 on the
// controller and XXXXXXXXXXXX is the mac
const String   MQTT_PREFIX              = "heat/";       // include tailing '/' in prefix
const String   MQTT_DEVICE_NAME         = "floor";       // only alfanumeric and no '/'
const String   MQTT_CHANNEL_PREFIX      = "ch";          // channel part of the topics, followed by the channel number
const String   MQTT_ONLINE              = "/online";      
const String   MQTT_SUFFIX_CURRENT      = "/current";    // include heading '/' in all suffixes
const String   MQTT_SUFFIX_SETPOINT_GET = "/target";
const String   MQTT_SUFFIX_SETPOINT_SET = "/target_set";
const String   MQTT_SUFFIX_MODE_GET     = "/mode";
const String   MQTT_SUFFIX_MODE_SET     = "/mode_set";
const String   MQTT_SUFFIX_BATTERY      = "/battery";
const String   MQTT_SUFFIX_OUTPUT       = "/output";
const String   MQTT_SUFFIX_STANDBY_GET  = "/standby";      // module topics, not per channel
const String   MQTT_SUFFIX_STANDBY_SET  = "/standby_set";

const String   MQTT_VALUE_MODE_STANDBY  = "off";
const String   MQTT_VALUE_MODE_MANUAL   = "heat";

const String   MQTT_CLIENT = "Wavin-AHC-9000-mqtt";       // mqtt client_id prefix. Will be suffixed with Esp8266 mac to make it unique

#ifndef WAVIN_FW_VERSION
#define WAVIN_FW_VERSION "unknown"   // set by wavin_config.py from git
#endif

String mqttDeviceNameWithMac;
String mqttClientWithMac;

// Operating mode is controlled by the MQTT_SUFFIX_MODE_ topic.
// When mode is set to MQTT_VALUE_MODE_MANUAL, temperature is set to the value of MQTT_SUFFIX_SETPOINT_
// When mode is set to MQTT_VALUE_MODE_STANDBY, the standby temperature stored in the controller is used

const bool SWAP_SERIAL_PINS = true;
// Set to true for battery thermostats, to show their battery level in HomeAssistant.
// False for wired thermostats, which have no battery.
const bool THERMOSTAT_BATTERY = false;
// Time to wait for a Modbus reply. The controller normally answers within 50-60 ms.
const uint16_t RECIEVE_TIMEOUT_MS = 250;
WavinController wavinController(SWAP_SERIAL_PINS, RECIEVE_TIMEOUT_MS);

WiFiClient wifiClient;
PubSubClient mqttClient(wifiClient);

unsigned long lastUpdateTime = 0;
bool pollNow = false;   // set by a command from HomeAssistant, so the result is read at once

const uint16_t POLL_TIME_MS = 5000;

// MQTT keepalive: the broker disconnects the module after 1.5 x this time without traffic.
// 60 s gives room for slow Modbus polls without dropping the connection. The drops were seen
// mostly on a module with all 11 Wavin channels in use, where a full poll takes longest.
const uint16_t MQTT_KEEPALIVE_S = 60;
// Longest time to wait for an answer from the broker (e.g. when connecting).
// Kept below the 10 s OTA timeout, so a stuck broker cannot block OTA updates.
const uint16_t MQTT_SOCKET_TIMEOUT_S = 5;
// Shortest time between two attempts to connect to the broker. Without it, a broker that refuses
// the connection at once (e.g. while it is stopped or starting) would be tried many times a second.
// The first attempt after a lost connection is made at once, unless the connection was made less
// than MQTT_RETRY_MS before.
const unsigned long MQTT_RETRY_MS = 5000;
unsigned long lastMqttAttempt = 0;
bool mqttAttempted = false;   // false until the first attempt, so the first one is not delayed

struct lastKnownValue_t {
  uint16_t temperature;
  uint16_t setpoint;
  uint16_t battery;
  uint16_t status;
  uint16_t mode;
} lastSentValues[WavinController::NUMBER_OF_CHANNELS];

const uint16_t LAST_VALUE_UNKNOWN = 0xFFFF;

// HomeAssistant discovery messages are sent once after start of the module, not on every MQTT
// reconnect. They are retained, so the broker keeps them and gives them to HomeAssistant also
// after a restart of HomeAssistant. Sending them again on every reconnect would only add load
// when the network is already unstable. A discovery message that could not be sent is tried
// again on the next poll. A channel taken into use later is announced when it is first found.
bool configurationPublished[WavinController::NUMBER_OF_CHANNELS];   // all false at start

// Standby temperature of each channel as read from the controller, LAST_VALUE_UNKNOWN until read
uint16_t standbyTemperature[WavinController::NUMBER_OF_CHANNELS];
String lastSentStandbyPayload;

// Channels without a thermostat do not change during normal use, so they are not read on
// every poll. All channels are read at start, and unused channels again once an hour, so a
// thermostat learned into a new channel shows up within an hour without a restart.
enum ChannelState : uint8_t { CHANNEL_UNKNOWN, CHANNEL_USED, CHANNEL_UNUSED };
ChannelState channelState[WavinController::NUMBER_OF_CHANNELS];   // all CHANNEL_UNKNOWN at start
const unsigned long UNUSED_CHANNEL_CHECK_MS = 60UL * 60 * 1000;
unsigned long lastUnusedChannelCheck = 0;


// Temperature in degrees as text, e.g. "20.5", to 10 times the value as an integer, rounded
uint16_t temperatureFromString(String payload)
{
  float targetf = payload.toFloat();
  return (uint16_t)lroundf(targetf * 10);
}


// Returns temperature in degrees with one decimal
String temperatureAsFloatString(uint16_t temperature)
{
  float temperatureAsFloat = ((float)temperature) / 10;
  return String(temperatureAsFloat, 1);
}


// ---------------------------------------------------------------------------
// Channel numbering
// MQTT and HomeAssistant use the channel numbers printed on the controller, CH1 to CH16.
// The controller's Modbus registers use index 0 to 15. The rest of the code works with the
// index, and converts to and from the number only through the functions below.
// ---------------------------------------------------------------------------

// Channel number 1-16 for a channel index 0-15
uint8_t channelNumber(uint8_t channelIndex)
{
  return channelIndex + 1;
}


// "ch3" for channel index 2. Used in topics and unique ids.
String channelId(uint8_t channelIndex)
{
  return MQTT_CHANNEL_PREFIX + String(channelNumber(channelIndex));
}


// Topic for a value of a channel, e.g. "heat/floorXXXXXXXXXXXX/ch3/target"
String channelTopic(uint8_t channelIndex, const String &suffix)
{
  return MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channelId(channelIndex) + suffix;
}


// Find the channel index in a topic like "heat/floorXXXXXXXXXXXX/ch3/target_set".
// Returns false when the topic does not hold a valid channel number 1-16.
bool channelIndexFromTopic(const String &topic, uint8_t &channelIndex)
{
  String start = MQTT_PREFIX + mqttDeviceNameWithMac + "/" + MQTT_CHANNEL_PREFIX;
  if (!topic.startsWith(start)) return false;

  int end = topic.indexOf('/', start.length());
  int digits = end - (int)start.length();
  if (digits < 1 || digits > 2) return false;
  if (topic[start.length()] == '0') return false;   // no leading zero, e.g. "ch03"

  uint8_t number = 0;
  for (int i = start.length(); i < end; i++)
  {
    char c = topic[i];
    if (c < '0' || c > '9') return false;
    number = number * 10 + (c - '0');
  }
  if (number < 1 || number > WavinController::NUMBER_OF_CHANNELS) return false;

  channelIndex = number - 1;
  return true;
}


void writeStandbyTemperature(const String &payload);   // see "Standby temperature" below


void mqttCallback(char* topic, byte* payload, unsigned int length)
{
  String topicString = String(topic);
  
  char terminatedPayload[length+1];
  for(unsigned int i=0; i<length; i++)
  {
    terminatedPayload[i] = payload[i];
  }
  terminatedPayload[length] = 0;
  String payloadString = String(terminatedPayload);

  if (topicString == MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_SUFFIX_STANDBY_SET)
  {
    writeStandbyTemperature(payloadString);
    pollNow = true;
    return;
  }

  uint8_t channelIndex;
  if (!channelIndexFromTopic(topicString, channelIndex)) return;   // not a valid channel, ignore

  if(topicString.endsWith(MQTT_SUFFIX_SETPOINT_SET))
  {
    // Setpoints outside MIN_TEMP to MAX_TEMP, also empty or not a number, are ignored
    float value = payloadString.toFloat();
    if (value < MIN_TEMP || value > MAX_TEMP) return;

    uint16_t target = temperatureFromString(payloadString);
    wavinController.writeRegister(WavinController::CATEGORY_PACKED_DATA, channelIndex, WavinController::PACKED_DATA_MANUAL_TEMPERATURE, target);
  }
  else if(topicString.endsWith(MQTT_SUFFIX_MODE_SET))
  {
    if(payloadString == MQTT_VALUE_MODE_MANUAL)
    {
      wavinController.writeMaskedRegister(
        WavinController::CATEGORY_PACKED_DATA,
        channelIndex,
        WavinController::PACKED_DATA_CONFIGURATION,
        WavinController::PACKED_DATA_CONFIGURATION_MODE_MANUAL,
        ~WavinController::PACKED_DATA_CONFIGURATION_MODE_MASK);
    }
    else if (payloadString == MQTT_VALUE_MODE_STANDBY)
    {
      wavinController.writeMaskedRegister(
        WavinController::CATEGORY_PACKED_DATA,
        channelIndex,
        WavinController::PACKED_DATA_CONFIGURATION, 
        WavinController::PACKED_DATA_CONFIGURATION_MODE_STANDBY, 
        ~WavinController::PACKED_DATA_CONFIGURATION_MODE_MASK);
    }
  }

  // Force re-read of registers from controller now
  pollNow = true;

}


void resetLastSentValues()
{
  for(int8_t i=0; i<WavinController::NUMBER_OF_CHANNELS; i++)
  {
    lastSentValues[i].temperature = LAST_VALUE_UNKNOWN;
    lastSentValues[i].setpoint = LAST_VALUE_UNKNOWN;
    lastSentValues[i].battery = LAST_VALUE_UNKNOWN;
    lastSentValues[i].status = LAST_VALUE_UNKNOWN;
    lastSentValues[i].mode = LAST_VALUE_UNKNOWN;

    standbyTemperature[i] = LAST_VALUE_UNKNOWN;
  }
  lastSentStandbyPayload = "";
}


void publishIfNewValue(String topic, String payload, uint16_t newValue, uint16_t *lastSentValue)
{
  if (newValue != *lastSentValue)
  {
    if (mqttClient.publish(topic.c_str(), payload.c_str(), true))
    {
        *lastSentValue = newValue;
    }
    else
    {
      *lastSentValue = LAST_VALUE_UNKNOWN;
    }
  }
}


// ---------------------------------------------------------------------------
// HomeAssistant device
// All entities of the module (thermostat channels and diagnostics) belong to one device,
// named after OTA_HOSTNAME.
// ---------------------------------------------------------------------------

// Device name for HomeAssistant from the network hostname
String deviceDisplayName()
{
  String name = String(OTA_HOSTNAME);
  bool newWord = true;
  for (unsigned int i = 0; i < name.length(); i++)
  {
    if (name[i] == '-')
    {
      name[i] = ' ';
      newWord = true;
    }
    else
    {
      if (newWord) name[i] = toupper(name[i]);
      newWord = false;
    }
  }
  return name;
}


// The "device" part of a discovery message.
String deviceJson()
{
  return String(
    "\"device\": {"
      "\"identifiers\": [\"" + mqttDeviceNameWithMac + "\"], "
      "\"name\": \"" + deviceDisplayName() + "\", "
      "\"manufacturer\": \"A-E-M-Wiz\", "
      "\"model\": \"Wavin AHC 9000\", "
      "\"sw_version\": \"" WAVIN_FW_VERSION "\", "
      "\"configuration_url\": \"https://github.com/A-E-M-Wiz/SmartHome_WavinAHC9000\"}"
  );
}


// Publish discovery messages for HomeAssistant. Returns true when all were sent.
// See https://www.home-assistant.io/integrations/mqtt/#mqtt-discovery
bool publishConfiguration(uint8_t channelIndex)
{
  String id = mqttDeviceNameWithMac + "_" + channelId(channelIndex);   // e.g. floorXXXXXXXXXXXX_ch3
  String name = "Channel " + String(channelNumber(channelIndex));      // HomeAssistant adds the device name in front
  String availability = String(
    "\"availability_topic\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_ONLINE + "\", "
    "\"payload_available\": \"True\", "
    "\"payload_not_available\": \"False\", "
  );

  String climateTopic = String("homeassistant/climate/" + mqttDeviceNameWithMac + "/" + channelId(channelIndex) + "/config");
  // "~" is the base topic of the channel. HomeAssistant replaces "~" in the other topics with it,
  // which keeps the message well below the MQTT buffer size.
  String climateMessage = String(
    "{\"name\": \"" + name + "\", "
    "\"unique_id\": \"" + id + "_climate\", "
    "\"~\": \"" + channelTopic(channelIndex, "") + "\", "
    "\"action_topic\": \"~" + MQTT_SUFFIX_OUTPUT + "\", "
    "\"current_temperature_topic\": \"~" + MQTT_SUFFIX_CURRENT + "\", "
    "\"temperature_command_topic\": \"~" + MQTT_SUFFIX_SETPOINT_SET + "\", "
    "\"temperature_state_topic\": \"~" + MQTT_SUFFIX_SETPOINT_GET + "\", "
    "\"mode_command_topic\": \"~" + MQTT_SUFFIX_MODE_SET + "\", "
    "\"mode_state_topic\": \"~" + MQTT_SUFFIX_MODE_GET + "\", "
    "\"modes\": [\"" + MQTT_VALUE_MODE_MANUAL + "\", \"" + MQTT_VALUE_MODE_STANDBY + "\"], " +
    availability +
    "\"min_temp\": \"" + String(MIN_TEMP, 1) + "\", "
    "\"max_temp\": \"" + String(MAX_TEMP, 1) + "\", "
    "\"temp_step\": \"" + String(TEMP_STEP, 1) + "\", "
    "\"qos\": \"0\", " +
    deviceJson() + "}"
  );

  bool allSent = mqttClient.publish(climateTopic.c_str(), climateMessage.c_str(), true);

  if (THERMOSTAT_BATTERY)
  {
    String batteryTopic = String("homeassistant/sensor/" + mqttDeviceNameWithMac + "/" + channelId(channelIndex) + "/config");
    String batteryMessage = String(
      "{\"name\": \"" + name + " battery\", "
      "\"unique_id\": \"" + id + "_battery\", "
      "\"state_topic\": \"" + channelTopic(channelIndex, MQTT_SUFFIX_BATTERY) + "\", " +
      availability +
      "\"device_class\": \"battery\", "
      "\"unit_of_measurement\": \"%\", "
      "\"qos\": \"0\", " +
      deviceJson() + "}"
    );
    if (!mqttClient.publish(batteryTopic.c_str(), batteryMessage.c_str(), true)) allSent = false;
  }

  return allSent;
}


// ---------------------------------------------------------------------------
// Standby temperature
// The temperature the controller holds a channel at in mode "off". The controller stores it
// per channel, but HomeAssistant shows it as one setting for all channels of the module.
// It is read on every poll together with the setpoint and mode, and only written when it is
// changed in HomeAssistant.
// The controller allows a different standby temperature per channel, but this firmware writes
// the same value to all used channels and shows only the value of the first one. Different
// values (e.g. one channel changed on the controller) are therefore shown as a problem by the
// diagnostic sensor "Standby temperature check", as HomeAssistant would not show the true value
// of the other channels.
// ---------------------------------------------------------------------------
const float STANDBY_MIN_TEMP = 5.0;   // lowest standby temperature that can be set in HomeAssistant
bool standbyDiscoveryPublished = false;


// Write a new standby temperature from HomeAssistant to all used channels.
// Values outside STANDBY_MIN_TEMP to MAX_TEMP are ignored.
void writeStandbyTemperature(const String &payload)
{
  float value = payload.toFloat();
  if (value < STANDBY_MIN_TEMP || value > MAX_TEMP) return;

  uint16_t temperature = temperatureFromString(payload);
  for (uint8_t channelIndex = 0; channelIndex < WavinController::NUMBER_OF_CHANNELS; channelIndex++)
  {
    if (channelState[channelIndex] != CHANNEL_USED) continue;

    wavinController.writeRegister(WavinController::CATEGORY_PACKED_DATA, channelIndex, WavinController::PACKED_DATA_STANDBY_TEMPERATURE, temperature);
  }
}


// Discovery messages for the standby temperature setting and the "Standby temperature check"
// sensor. Returns true when both were sent.
bool publishStandbyConfiguration()
{
  String topic = String("homeassistant/number/" + mqttDeviceNameWithMac + "/standby_temperature/config");
  String message = String(
    "{\"name\": \"Standby temperature\", "
    "\"unique_id\": \"" + mqttDeviceNameWithMac + "_standby_temperature\", "
    "\"~\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + "\", "
    "\"command_topic\": \"~" + MQTT_SUFFIX_STANDBY_SET + "\", "
    "\"state_topic\": \"~" + MQTT_SUFFIX_STANDBY_GET + "\", "
    "\"value_template\": \"{{ value_json.value }}\", "
    "\"min\": " + String(STANDBY_MIN_TEMP, 1) + ", "
    "\"max\": " + String(MAX_TEMP, 1) + ", "
    "\"step\": " + String(TEMP_STEP, 1) + ", "
    "\"mode\": \"box\", "
    "\"unit_of_measurement\": \"°C\", "
    "\"device_class\": \"temperature\", "
    "\"entity_category\": \"config\", "
    "\"availability_topic\": \"~" + MQTT_ONLINE + "\", "
    "\"payload_available\": \"True\", "
    "\"payload_not_available\": \"False\", " +
    deviceJson() + "}"
  );
  bool allSent = mqttClient.publish(topic.c_str(), message.c_str(), true);

  // "Problem" when the used channels do not all have the same standby temperature (see above).
  // Uses the field "check" of the standby temperature message.
  String checkTopic = String("homeassistant/binary_sensor/" + mqttDeviceNameWithMac + "/standby_temperature_check/config");
  String checkMessage = String(
    "{\"name\": \"Standby temperature check\", "
    "\"unique_id\": \"" + mqttDeviceNameWithMac + "_standby_temperature_check\", "
    "\"~\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + "\", "
    "\"state_topic\": \"~" + MQTT_SUFFIX_STANDBY_GET + "\", "
    "\"value_template\": \"{{ value_json.check }}\", "
    "\"payload_on\": \"problem\", "
    "\"payload_off\": \"ok\", "
    "\"device_class\": \"problem\", "
    "\"entity_category\": \"diagnostic\", "
    "\"availability_topic\": \"~" + MQTT_ONLINE + "\", "
    "\"payload_available\": \"True\", "
    "\"payload_not_available\": \"False\", " +
    deviceJson() + "}"
  );
  if (!mqttClient.publish(checkTopic.c_str(), checkMessage.c_str(), true)) allSent = false;

  return allSent;
}


// Publish the standby temperature when all used channels have been read and it has changed.
// The value is the one of the first used channel. The field "check" is "problem" when another
// used channel has a different value, else "ok"; the "Standby temperature check" sensor uses it.
void publishStandbyTemperature()
{
  if (!standbyDiscoveryPublished) standbyDiscoveryPublished = publishStandbyConfiguration();

  uint16_t value = LAST_VALUE_UNKNOWN;
  bool allEqual = true;
  for (uint8_t channelIndex = 0; channelIndex < WavinController::NUMBER_OF_CHANNELS; channelIndex++)
  {
    if (channelState[channelIndex] != CHANNEL_USED) continue;
    if (standbyTemperature[channelIndex] == LAST_VALUE_UNKNOWN) return;   // not all read yet

    if (value == LAST_VALUE_UNKNOWN) value = standbyTemperature[channelIndex];
    else if (standbyTemperature[channelIndex] != value) allEqual = false;
  }
  if (value == LAST_VALUE_UNKNOWN) return;   // no used channels

  String payload = String(
    "{\"value\": " + temperatureAsFloatString(value) +
    ", \"check\": \"" + (allEqual ? "ok" : "problem") + "\"}"
  );
  if (payload == lastSentStandbyPayload) return;

  String topic = String(MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_SUFFIX_STANDBY_GET);
  if (mqttClient.publish(topic.c_str(), payload.c_str(), true)) lastSentStandbyPayload = payload;
}


// ---------------------------------------------------------------------------
// Diagnostics
// Published once a minute as one retained JSON message to heat/floorXXXXXXXXXXXX/diag.
// Maximum values and counters are since start of the module. HomeAssistant shows them as
// diagnostic sensors on the device named after OTA_HOSTNAME.
// ---------------------------------------------------------------------------
const String   MQTT_SUFFIX_DIAG = "/diag";
const unsigned long DIAG_PUBLISH_INTERVAL_MS = 60UL * 1000;

unsigned long lastPollTime_ms = 0;
unsigned long maxPollTime_ms = 0;
uint32_t mqttConnectCount = 0;
uint64_t uptime_ms = 0;
unsigned long lastUptimeUpdate = 0;
unsigned long lastDiagPublish = 0;
bool diagPublishNow = false;
bool diagDiscoveryPublished = false;

struct DiagSensor {
  const char *key;          // field in the diagnostics JSON
  const char *name;         // name shown in HomeAssistant
  const char *unit;         // "" for none
  const char *deviceClass;  // "" for none
  const char *stateClass;   // "" for none (text values)
};

const DiagSensor DIAG_SENSORS[] = {
  {"poll_ms",         "Poll time",         "ms",  "duration",        "measurement"},
  {"poll_max_ms",     "Poll time max",     "ms",  "duration",        "measurement"},
  {"reply_max_ms",    "Modbus reply max",  "ms",  "duration",        "measurement"},
  {"timeouts",        "Modbus timeouts",   "",    "",                "total_increasing"},
  {"errors",          "Modbus errors",     "",    "",                "total_increasing"},
  {"mqtt_reconnects", "MQTT reconnects",   "",    "",                "total_increasing"},
  {"uptime_s",        "Uptime",            "s",   "duration",        "total_increasing"},
  {"wifi_rssi",       "WiFi signal",       "dBm", "signal_strength", "measurement"},
  // Free memory, and the largest block of it. A largest block that keeps getting smaller while
  // the free memory stays the same means the memory is getting fragmented.
  {"free_heap",       "Free memory",       "B",   "data_size",       "measurement"},
  {"max_free_block",  "Largest free block", "B",  "data_size",       "measurement"},
  // Why the module started last time, e.g. "Power On", "Software Watchdog" or "Exception"
  {"reset_reason",    "Reset reason",      "",    "",                ""},
};

String resetReason;   // read once at start, see setup()


// Discovery messages for the diagnostic sensors. Returns true when all were sent.
bool publishDiagnosticsConfiguration()
{
  String stateTopic = String(MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_SUFFIX_DIAG);
  String availabilityTopic = String(MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_ONLINE);
  String device = deviceJson();

  bool allSent = true;
  for (const DiagSensor &sensor : DIAG_SENSORS)
  {
    String topic = String("homeassistant/sensor/" + mqttDeviceNameWithMac + "/diag_" + sensor.key + "/config");
    String message = String(
      "{\"name\": \"" + String(sensor.name) + "\", "
      "\"unique_id\": \"" + mqttDeviceNameWithMac + "_diag_" + sensor.key + "\", "
      "\"state_topic\": \"" + stateTopic + "\", "
      "\"value_template\": \"{{ value_json." + sensor.key + " }}\", "
      "\"entity_category\": \"diagnostic\", "
      "\"availability_topic\": \"" + availabilityTopic + "\", "
      "\"payload_available\": \"True\", "
      "\"payload_not_available\": \"False\", "
    );
    if (strlen(sensor.stateClass) > 0)  message += "\"state_class\": \"" + String(sensor.stateClass) + "\", ";
    if (strlen(sensor.unit) > 0)        message += "\"unit_of_measurement\": \"" + String(sensor.unit) + "\", ";
    if (strlen(sensor.deviceClass) > 0) message += "\"device_class\": \"" + String(sensor.deviceClass) + "\", ";
    // All diagnostics fields, also those without their own sensor, as attributes of the timeouts sensor
    if (strcmp(sensor.key, "timeouts") == 0) message += "\"json_attributes_topic\": \"" + stateTopic + "\", ";
    message += device + "}";

    if (!mqttClient.publish(topic.c_str(), message.c_str(), true)) allSent = false;
  }
  return allSent;
}


// Publish the diagnostics JSON once a minute, and right after (re)connecting to MQTT
void publishDiagnostics()
{
  // Uptime counted in 64 bit, so it is correct also after millis() wraps around (49 days)
  unsigned long now = millis();
  uptime_ms += now - lastUptimeUpdate;
  lastUptimeUpdate = now;

  if (!mqttClient.connected()) return;

  if (!diagDiscoveryPublished)
  {
    diagDiscoveryPublished = publishDiagnosticsConfiguration();
  }

  if (!diagPublishNow && (now - lastDiagPublish < DIAG_PUBLISH_INTERVAL_MS)) return;
  diagPublishNow = false;
  lastDiagPublish = now;

  String topic = String(MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_SUFFIX_DIAG);
  String payload = String(
    "{\"uptime_s\": " + String((uint32_t)(uptime_ms / 1000)) +
    ", \"poll_ms\": " + String(lastPollTime_ms) +
    ", \"poll_max_ms\": " + String(maxPollTime_ms) +
    ", \"reply_max_ms\": " + String(wavinController.maxReplyTime_ms) +
    ", \"timeouts\": " + String(wavinController.timeoutCount) +
    ", \"errors\": " + String(wavinController.errorCount) +
    ", \"last_exception\": " + String(wavinController.lastExceptionCode) +
    // Timeouts per register category, timeouts with a partial reply, and the last timed out
    // request as "category/page/index function bytes_received". These are Modbus values, so the
    // page of a channel register is the channel index 0-15, not the channel number.
    ", \"timeouts_elements\": " + String(wavinController.timeoutByCategory[WavinController::CATEGORY_ELEMENTS]) +
    ", \"timeouts_packed_data\": " + String(wavinController.timeoutByCategory[WavinController::CATEGORY_PACKED_DATA]) +
    ", \"timeouts_channels\": " + String(wavinController.timeoutByCategory[WavinController::CATEGORY_CHANNELS]) +
    ", \"timeouts_partial\": " + String(wavinController.partialTimeoutCount) +
    ", \"retries\": " + String(wavinController.retryCount) +
    ", \"retries_ok\": " + String(wavinController.retrySuccessCount) +
    ", \"last_timeout\": \"" + String(wavinController.lastTimeoutCategory) + "/" + String(wavinController.lastTimeoutPage) +
      "/" + String(wavinController.lastTimeoutIndex) + " 0x" + String(wavinController.lastTimeoutFunction, HEX) +
      " rx" + String(wavinController.lastTimeoutBytes) + "\"" +
    ", \"mqtt_reconnects\": " + String(mqttConnectCount > 0 ? mqttConnectCount - 1 : 0) +
    ", \"wifi_rssi\": " + String(WiFi.RSSI()) +
    ", \"free_heap\": " + String(ESP.getFreeHeap()) +
    ", \"max_free_block\": " + String(ESP.getMaxFreeBlockSize()) +
    ", \"reset_reason\": \"" + resetReason + "\"}"
  );
  mqttClient.publish(topic.c_str(), payload.c_str(), true);
}


void setup()
{
  resetReason = ESP.getResetReason();

  uint8_t mac[6];
  WiFi.macAddress(mac);

  char macStr[13] = {0};
  sprintf(macStr, "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

  mqttDeviceNameWithMac = String(MQTT_DEVICE_NAME + macStr);
  mqttClientWithMac = String(MQTT_CLIENT + macStr);

  mqttClient.setServer(MQTT_SERVER.c_str(), MQTT_PORT);
  mqttClient.setCallback(mqttCallback);
  mqttClient.setKeepAlive(MQTT_KEEPALIVE_S);
  mqttClient.setSocketTimeout(MQTT_SOCKET_TIMEOUT_S);

  // WiFi settings come from PrivateConfig.h on every start, so they are not saved to flash
  WiFi.persistent(false);

  // Network hostname, must be set before WiFi.begin()
  WiFi.hostname(OTA_HOSTNAME);

  // OTA updates over WiFi. Started in loop() once WiFi is connected.
  ArduinoOTA.setHostname(OTA_HOSTNAME);
  ArduinoOTA.setPassword(OTA_PASSWORD);
}


void loop()
{
  if (WiFi.status() != WL_CONNECTED)
  {
    WiFi.mode(WIFI_STA);
    // Keep the WiFi radio always on (no modem sleep), so the module answers without delay.
    // Costs about 50 mA more at 3.3 V.
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
    WiFi.begin(WIFI_SSID.c_str(), WIFI_PASS.c_str());

    if (WiFi.waitForConnectResult() != WL_CONNECTED) return;
  }

  if (WiFi.status() == WL_CONNECTED)
  {
    // OTA must work even when MQTT is not connected, so it is handled before MQTT
    if (!otaStarted)
    {
      ArduinoOTA.begin();
      otaStarted = true;
    }
    ArduinoOTA.handle();

    if (!mqttClient.connected())
    {
      // Elapsed time by subtraction, so it stays correct when millis() wraps around (49 days)
      if (mqttAttempted && millis() - lastMqttAttempt < MQTT_RETRY_MS) return;
      mqttAttempted = true;
      lastMqttAttempt = millis();

      String will = String(MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_ONLINE);
      if (mqttClient.connect(mqttClientWithMac.c_str(), MQTT_USER.c_str(), MQTT_PASS.c_str(), will.c_str(), 1, true, "False") )
      {
          String setpointSetTopic = String(MQTT_PREFIX + mqttDeviceNameWithMac + "/+" + MQTT_SUFFIX_SETPOINT_SET);
          mqttClient.subscribe(setpointSetTopic.c_str(), 1);
          
          String modeSetTopic = String(MQTT_PREFIX + mqttDeviceNameWithMac + "/+" + MQTT_SUFFIX_MODE_SET);
          mqttClient.subscribe(modeSetTopic.c_str(), 1);

          String standbySetTopic = String(MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_SUFFIX_STANDBY_SET);
          mqttClient.subscribe(standbySetTopic.c_str(), 1);
          
          mqttClient.publish(will.c_str(), (const uint8_t *)"True", 4, true);

          // Forces resending of all values to the server. Discovery messages are not sent again,
          // see configurationPublished.
          resetLastSentValues();

          mqttConnectCount++;
          diagPublishNow = true;
      }
      else
      {
          return;
      }
    }
  
    // Process incomming messages and maintain connection to the server
    if(!mqttClient.loop())
    {
        return;
    }

    // Elapsed time by subtraction, so the poll keeps running when millis() wraps around (49 days)
    if (pollNow || millis() - lastUpdateTime >= POLL_TIME_MS)
    {
      pollNow = false;
      lastUpdateTime = millis();

      unsigned long pollStart = millis();
      uint16_t registers[11];

      bool checkUnusedChannels = (millis() - lastUnusedChannelCheck >= UNUSED_CHANNEL_CHECK_MS);
      if (checkUnusedChannels) lastUnusedChannelCheck = millis();

      for(uint8_t channelIndex = 0; channelIndex < WavinController::NUMBER_OF_CHANNELS; channelIndex++)
      {
        // Answer OTA requests, and process incoming MQTT messages and keep the connection alive,
        // also during the long poll over all channels. Done first, so it runs for every channel.
        ArduinoOTA.handle();
        if(!mqttClient.loop())
        {
            return;
        }

        if (channelState[channelIndex] == CHANNEL_UNUSED && !checkUnusedChannels)
        {
          continue;
        }

        // Each channel is read with 3 Modbus requests: the channel registers (output and
        // thermostat), the packed data (setpoint, standby temperature and mode) and the thermostat.
        // Registers in between that are not used are read along, as one request is faster than two.
        if (wavinController.readRegisters(WavinController::CATEGORY_CHANNELS, channelIndex, WavinController::CHANNELS_TIMER_EVENT, WavinController::CHANNELS_PRIMARY_ELEMENT + 1, registers))
        {
          uint16_t primaryElement = registers[WavinController::CHANNELS_PRIMARY_ELEMENT] & WavinController::CHANNELS_PRIMARY_ELEMENT_ELEMENT_MASK;
          bool allThermostatsLost = registers[WavinController::CHANNELS_PRIMARY_ELEMENT] & WavinController::CHANNELS_PRIMARY_ELEMENT_ALL_TP_LOST_MASK;

          if(primaryElement==0)
          {
              // Channel not used
              channelState[channelIndex] = CHANNEL_UNUSED;
              continue;
          }
          channelState[channelIndex] = CHANNEL_USED;

          if(!configurationPublished[channelIndex])
          {
            configurationPublished[channelIndex] = publishConfiguration(channelIndex);
          }

          // The status of the output for the channel
          {
            uint16_t status = registers[WavinController::CHANNELS_TIMER_EVENT] & WavinController::CHANNELS_TIMER_EVENT_OUTP_ON_MASK;

            String topic = channelTopic(channelIndex, MQTT_SUFFIX_OUTPUT);
            String payload;
            if (status & WavinController::CHANNELS_TIMER_EVENT_OUTP_ON_MASK)
              payload = "heating";
            else
              payload = "off";

            publishIfNewValue(topic, payload, status, &(lastSentValues[channelIndex].status));
          }

          // Read the setpoint, standby temperature and mode of the channel
          if (wavinController.readRegisters(WavinController::CATEGORY_PACKED_DATA, channelIndex, WavinController::PACKED_DATA_MANUAL_TEMPERATURE, WavinController::PACKED_DATA_CONFIGURATION + 1, registers))
          {
            uint16_t setpoint = registers[WavinController::PACKED_DATA_MANUAL_TEMPERATURE];

            String topic = channelTopic(channelIndex, MQTT_SUFFIX_SETPOINT_GET);
            String payload = temperatureAsFloatString(setpoint);

            publishIfNewValue(topic, payload, setpoint, &(lastSentValues[channelIndex].setpoint));

            standbyTemperature[channelIndex] = registers[WavinController::PACKED_DATA_STANDBY_TEMPERATURE];

            uint16_t mode = registers[WavinController::PACKED_DATA_CONFIGURATION] & WavinController::PACKED_DATA_CONFIGURATION_MODE_MASK;

            topic = channelTopic(channelIndex, MQTT_SUFFIX_MODE_GET);
            if(mode == WavinController::PACKED_DATA_CONFIGURATION_MODE_STANDBY)
            {
              publishIfNewValue(topic, MQTT_VALUE_MODE_STANDBY, mode, &(lastSentValues[channelIndex].mode));
            }
            else if(mode == WavinController::PACKED_DATA_CONFIGURATION_MODE_MANUAL)
            {
              publishIfNewValue(topic, MQTT_VALUE_MODE_MANUAL, mode, &(lastSentValues[channelIndex].mode));
            }
          }

          // If a thermostat for the channel is connected to the controller
          if(!allThermostatsLost)
          {
            // Read values from the primary thermostat connected to this channel
            // Primary element from controller is returned as index+1, so 1 is subtracted here to read the correct element
            // Reads the air temperature, and on to the battery status for battery thermostats.
            const uint8_t first = WavinController::ELEMENTS_AIR_TEMPERATURE;
            const uint8_t count = THERMOSTAT_BATTERY ? WavinController::ELEMENTS_BATTERY_STATUS - first + 1 : 1;
            if (wavinController.readRegisters(WavinController::CATEGORY_ELEMENTS, primaryElement-1, first, count, registers))
            {
              uint16_t temperature = registers[0];

              String topic = channelTopic(channelIndex, MQTT_SUFFIX_CURRENT);
              String payload = temperatureAsFloatString(temperature);

              publishIfNewValue(topic, payload, temperature, &(lastSentValues[channelIndex].temperature));

              if (THERMOSTAT_BATTERY)
              {
                uint16_t battery = registers[WavinController::ELEMENTS_BATTERY_STATUS - first]; // In 10% steps

                topic = channelTopic(channelIndex, MQTT_SUFFIX_BATTERY);
                payload = String(battery*10);

                publishIfNewValue(topic, payload, battery, &(lastSentValues[channelIndex].battery));
              }
            }
          }
        }
      }

      lastPollTime_ms = millis() - pollStart;
      if (lastPollTime_ms > maxPollTime_ms) maxPollTime_ms = lastPollTime_ms;

      publishStandbyTemperature();
    }

    publishDiagnostics();
  }
}
