#include <ESP8266WiFi.h>
#include <ArduinoOTA.h>
#include <PubSubClient.h>
#include "WavinController.h"
#include "PrivateConfig.h"

// OTA_PASSWORD and OTA_HOSTNAME are set in PrivateConfig.h. wavin_config.py stops the build if they are not filled in.
bool otaStarted = false;

// MQTT defines
// Esp8266 MAC will be added to the device name, to ensure unique topics
// Default is topics like 'heat/floorXXXXXXXXXXXX/3/target', where 3 is the output id and XXXXXXXXXXXX is the mac
const String   MQTT_PREFIX              = "heat/";       // include tailing '/' in prefix
const String   MQTT_DEVICE_NAME         = "floor";       // only alfanumeric and no '/'
const String   MQTT_ONLINE              = "/online";      
const String   MQTT_SUFFIX_CURRENT      = "/current";    // include heading '/' in all suffixes
const String   MQTT_SUFFIX_SETPOINT_GET = "/target";
const String   MQTT_SUFFIX_SETPOINT_SET = "/target_set";
const String   MQTT_SUFFIX_MODE_GET     = "/mode";
const String   MQTT_SUFFIX_MODE_SET     = "/mode_set";
const String   MQTT_SUFFIX_BATTERY      = "/battery";
const String   MQTT_SUFFIX_OUTPUT       = "/output";

const String   MQTT_VALUE_MODE_STANDBY  = "off";
const String   MQTT_VALUE_MODE_MANUAL   = "heat";

const String   MQTT_CLIENT = "Wavin-AHC-9000-mqtt";       // mqtt client_id prefix. Will be suffixed with Esp8266 mac to make it unique

String mqttDeviceNameWithMac;
String mqttClientWithMac;

// Operating mode is controlled by the MQTT_SUFFIX_MODE_ topic.
// When mode is set to MQTT_VALUE_MODE_MANUAL, temperature is set to the value of MQTT_SUFFIX_SETPOINT_
// When mode is set to MQTT_VALUE_MODE_STANDBY, the following temperature will be used
const float STANDBY_TEMPERATURE_DEG = 5.0;

const bool SWAP_SERIAL_PINS = true;
// Time to wait for a Modbus reply. The controller normally answers within 50-60 ms.
const uint16_t RECIEVE_TIMEOUT_MS = 250;
WavinController wavinController(SWAP_SERIAL_PINS, RECIEVE_TIMEOUT_MS);

WiFiClient wifiClient;
PubSubClient mqttClient(wifiClient);

unsigned long lastUpdateTime = 0;

const uint16_t POLL_TIME_MS = 5000;

// MQTT keepalive: the broker disconnects the module after 1.5 x this time without traffic.
// 60 s gives room for slow Modbus polls without dropping the connection. The drops were seen
// mostly on a module with all 11 Wavin channels in use, where a full poll takes longest.
const uint16_t MQTT_KEEPALIVE_S = 60;
// Longest time to wait for an answer from the broker (e.g. when connecting).
// Kept below the 10 s OTA timeout, so a stuck broker cannot block OTA updates.
const uint16_t MQTT_SOCKET_TIMEOUT_S = 5;

struct lastKnownValue_t {
  uint16_t temperature;
  uint16_t setpoint;
  uint16_t battery;
  uint16_t status;
  uint16_t mode;
} lastSentValues[WavinController::NUMBER_OF_CHANNELS];

const uint16_t LAST_VALUE_UNKNOWN = 0xFFFF;

bool configurationPublished[WavinController::NUMBER_OF_CHANNELS];

// Channels without a thermostat do not change during normal use, so they are not read on
// every poll. All channels are read at start, and unused channels again once an hour, so a
// thermostat learned into a new channel shows up within an hour without a restart.
enum ChannelState : uint8_t { CHANNEL_UNKNOWN, CHANNEL_USED, CHANNEL_UNUSED };
ChannelState channelState[WavinController::NUMBER_OF_CHANNELS];   // all CHANNEL_UNKNOWN at start
const unsigned long UNUSED_CHANNEL_CHECK_MS = 60UL * 60 * 1000;
unsigned long lastUnusedChannelCheck = 0;


// Read a float value from a non zero terminated array of bytes and
// return 10 times the value as an integer
uint16_t temperatureFromString(String payload)
{
  float targetf = payload.toFloat();
  return (unsigned short)(targetf * 10);
}


// Returns temperature in degrees with one decimal
String temperatureAsFloatString(uint16_t temperature)
{
  float temperatureAsFloat = ((float)temperature) / 10;
  return String(temperatureAsFloat, 1);
}


uint8_t getIdFromTopic(char* topic)
{
  unsigned int startIndex = String(MQTT_PREFIX + mqttDeviceNameWithMac + "/").length();
  int i = 0;
  uint8_t result = 0;

  while(topic[startIndex+i] != '/' && i<3)
  {
    result = result * 10 + (topic[startIndex+i]-'0');
    i++;
  }

  return result;
}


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

  uint8_t id = getIdFromTopic(topic);

  if(topicString.endsWith(MQTT_SUFFIX_SETPOINT_SET))
  {
    uint16_t target = temperatureFromString(payloadString);
    wavinController.writeRegister(WavinController::CATEGORY_PACKED_DATA, id, WavinController::PACKED_DATA_MANUAL_TEMPERATURE, target);
  }
  else if(topicString.endsWith(MQTT_SUFFIX_MODE_SET))
  {
    if(payloadString == MQTT_VALUE_MODE_MANUAL) 
    {
      wavinController.writeMaskedRegister(
        WavinController::CATEGORY_PACKED_DATA,
        id,
        WavinController::PACKED_DATA_CONFIGURATION,
        WavinController::PACKED_DATA_CONFIGURATION_MODE_MANUAL,
        ~WavinController::PACKED_DATA_CONFIGURATION_MODE_MASK);
    }
    else if (payloadString == MQTT_VALUE_MODE_STANDBY)
    {
      wavinController.writeMaskedRegister(
        WavinController::CATEGORY_PACKED_DATA, 
        id, 
        WavinController::PACKED_DATA_CONFIGURATION, 
        WavinController::PACKED_DATA_CONFIGURATION_MODE_STANDBY, 
        ~WavinController::PACKED_DATA_CONFIGURATION_MODE_MASK);
    }
  }

  // Force re-read of registers from controller now
  lastUpdateTime = 0;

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

    configurationPublished[i] = false;
  }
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


// Publish discovery messages for HomeAssistant
// See https://www.home-assistant.io/docs/mqtt/discovery/
void publishConfiguration(uint8_t channel)
{
  String climateTopic = String("homeassistant/climate/" + mqttDeviceNameWithMac + "/" + channel + "/config");
  String climateMessage = String(
    "{\"name\": \"" +mqttDeviceNameWithMac + "_" + channel +  "_climate\", "
    "\"unique_id\": \"" + mqttDeviceNameWithMac + "_" + channel +  "_climate_id\", "
    "\"action_topic\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_OUTPUT + "\", " 
    "\"current_temperature_topic\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_CURRENT + "\", " 
    "\"temperature_command_topic\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_SETPOINT_SET + "\", " 
    "\"temperature_state_topic\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_SETPOINT_GET + "\", " 
    "\"mode_command_topic\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_MODE_SET + "\", " 
    "\"mode_state_topic\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_MODE_GET + "\", " 
    "\"modes\": [\"" + MQTT_VALUE_MODE_MANUAL + "\", \"" + MQTT_VALUE_MODE_STANDBY + "\"], " 
    "\"availability_topic\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_ONLINE +"\", "
    "\"payload_available\": \"True\", "
    "\"payload_not_available\": \"False\", "
    "\"min_temp\": \"" + String(MIN_TEMP, 1) + "\", "
    "\"max_temp\": \"" + String(MAX_TEMP, 1) + "\", "
    "\"temp_step\": \"" + String(TEMP_STEP, 1) + "\", "
    "\"qos\": \"0\"}"
  );
  
  String batteryTopic = String("homeassistant/sensor/" + mqttDeviceNameWithMac + "/" + channel + "/config");
  String batteryMessage = String(
    "{\"name\": \"" +mqttDeviceNameWithMac + "_" + channel +  "_battery\", "
    "\"unique_id\": \"" + mqttDeviceNameWithMac + "_" + channel +  "_battery_id\", "
    "\"state_topic\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + "/battery\", " 
    "\"availability_topic\": \"" + MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_ONLINE +"\", "
    "\"payload_available\": \"True\", "
    "\"payload_not_available\": \"False\", "
    "\"device_class\": \"battery\", "
    "\"unit_of_measurement\": \"%\", "
    "\"qos\": \"0\"}"
  );

  mqttClient.publish(climateTopic.c_str(), climateMessage.c_str(), true);  
  mqttClient.publish(batteryTopic.c_str(), batteryMessage.c_str(), true);
  
  configurationPublished[channel] = true;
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
  const char *stateClass;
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
};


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


// Discovery messages for the diagnostic sensors. Returns true when all were sent.
bool publishDiagnosticsConfiguration()
{
  String stateTopic = String(MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_SUFFIX_DIAG);
  String availabilityTopic = String(MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_ONLINE);
  String device = String(
    "\"device\": {"
      "\"identifiers\": [\"" + mqttDeviceNameWithMac + "\"], "
      "\"name\": \"" + deviceDisplayName() + "\", "
      "\"manufacturer\": \"Wavin\", "
      "\"model\": \"AHC 9000\"}"
  );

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
      "\"state_class\": \"" + sensor.stateClass + "\", "
      "\"availability_topic\": \"" + availabilityTopic + "\", "
      "\"payload_available\": \"True\", "
      "\"payload_not_available\": \"False\", "
    );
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
    // request as "category/page/index function bytes_received"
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
    ", \"wifi_rssi\": " + String(WiFi.RSSI()) + "}"
  );
  mqttClient.publish(topic.c_str(), payload.c_str(), true);
}


void setup()
{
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
      String will = String(MQTT_PREFIX + mqttDeviceNameWithMac + MQTT_ONLINE);
      if (mqttClient.connect(mqttClientWithMac.c_str(), MQTT_USER.c_str(), MQTT_PASS.c_str(), will.c_str(), 1, true, "False") )
      {
          String setpointSetTopic = String(MQTT_PREFIX + mqttDeviceNameWithMac + "/+" + MQTT_SUFFIX_SETPOINT_SET);
          mqttClient.subscribe(setpointSetTopic.c_str(), 1);
          
          String modeSetTopic = String(MQTT_PREFIX + mqttDeviceNameWithMac + "/+" + MQTT_SUFFIX_MODE_SET);
          mqttClient.subscribe(modeSetTopic.c_str(), 1);
          
          mqttClient.publish(will.c_str(), (const uint8_t *)"True", 4, true);

          // Forces resending of all parameters to server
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

    if (lastUpdateTime + POLL_TIME_MS < millis())
    {
      lastUpdateTime = millis();

      unsigned long pollStart = millis();
      uint16_t registers[11];

      bool checkUnusedChannels = (millis() - lastUnusedChannelCheck >= UNUSED_CHANNEL_CHECK_MS);
      if (checkUnusedChannels) lastUnusedChannelCheck = millis();

      for(uint8_t channel = 0; channel < WavinController::NUMBER_OF_CHANNELS; channel++)
      {
        // Answer OTA requests, and process incoming MQTT messages and keep the connection alive,
        // also during the long poll over all channels. Done first, so it runs for every channel.
        ArduinoOTA.handle();
        if(!mqttClient.loop())
        {
            return;
        }

        if (channelState[channel] == CHANNEL_UNUSED && !checkUnusedChannels)
        {
          continue;
        }

        if (wavinController.readRegisters(WavinController::CATEGORY_CHANNELS, channel, WavinController::CHANNELS_PRIMARY_ELEMENT, 1, registers))
        {
          uint16_t primaryElement = registers[0] & WavinController::CHANNELS_PRIMARY_ELEMENT_ELEMENT_MASK;
          bool allThermostatsLost = registers[0] & WavinController::CHANNELS_PRIMARY_ELEMENT_ALL_TP_LOST_MASK;

          if(primaryElement==0)
          {
              // Channel not used
              channelState[channel] = CHANNEL_UNUSED;
              continue;
          }
          channelState[channel] = CHANNEL_USED;

          if(!configurationPublished[channel])
          {
            uint16_t standbyTemperature = STANDBY_TEMPERATURE_DEG * 10;
            wavinController.writeRegister(WavinController::CATEGORY_PACKED_DATA, channel, WavinController::PACKED_DATA_STANDBY_TEMPERATURE, standbyTemperature);
            publishConfiguration(channel);
          }

          // Read the current setpoint programmed for channel
          if (wavinController.readRegisters(WavinController::CATEGORY_PACKED_DATA, channel, WavinController::PACKED_DATA_MANUAL_TEMPERATURE, 1, registers))
          {
            uint16_t setpoint = registers[0];

            String topic = String(MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_SETPOINT_GET);
            String payload = temperatureAsFloatString(setpoint);

            publishIfNewValue(topic, payload, setpoint, &(lastSentValues[channel].setpoint));
          }

          // Read the current mode for the channel
          if (wavinController.readRegisters(WavinController::CATEGORY_PACKED_DATA, channel, WavinController::PACKED_DATA_CONFIGURATION, 1, registers))
          {
            uint16_t mode = registers[0] & WavinController::PACKED_DATA_CONFIGURATION_MODE_MASK; 

            String topic = String(MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_MODE_GET);
            if(mode == WavinController::PACKED_DATA_CONFIGURATION_MODE_STANDBY)
            {
              publishIfNewValue(topic, MQTT_VALUE_MODE_STANDBY, mode, &(lastSentValues[channel].mode));
            }
            else if(mode == WavinController::PACKED_DATA_CONFIGURATION_MODE_MANUAL)
            {
              publishIfNewValue(topic, MQTT_VALUE_MODE_MANUAL, mode, &(lastSentValues[channel].mode));
            }            
          }

          // Read the current status of the output for channel
          if (wavinController.readRegisters(WavinController::CATEGORY_CHANNELS, channel, WavinController::CHANNELS_TIMER_EVENT, 1, registers))
          {
            uint16_t status = registers[0] & WavinController::CHANNELS_TIMER_EVENT_OUTP_ON_MASK;

            String topic = String(MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_OUTPUT);
            String payload;
            if (status & WavinController::CHANNELS_TIMER_EVENT_OUTP_ON_MASK)
              payload = "heating";
            else
              payload = "off";

            publishIfNewValue(topic, payload, status, &(lastSentValues[channel].status));
          }

          // If a thermostat for the channel is connected to the controller
          if(!allThermostatsLost)
          {
            // Read values from the primary thermostat connected to this channel 
            // Primary element from controller is returned as index+1, so 1 i subtracted here to read the correct element
            if (wavinController.readRegisters(WavinController::CATEGORY_ELEMENTS, primaryElement-1, 0, 11, registers))
            {
              uint16_t temperature = registers[WavinController::ELEMENTS_AIR_TEMPERATURE];
              uint16_t battery = registers[WavinController::ELEMENTS_BATTERY_STATUS]; // In 10% steps

              String topic = String(MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_CURRENT);
              String payload = temperatureAsFloatString(temperature);

              publishIfNewValue(topic, payload, temperature, &(lastSentValues[channel].temperature));

              topic = String(MQTT_PREFIX + mqttDeviceNameWithMac + "/" + channel + MQTT_SUFFIX_BATTERY);
              payload = String(battery*10);

              publishIfNewValue(topic, payload, battery, &(lastSentValues[channel].battery));
            }
          }
        }
      }

      lastPollTime_ms = millis() - pollStart;
      if (lastPollTime_ms > maxPollTime_ms) maxPollTime_ms = lastPollTime_ms;
    }

    publishDiagnostics();
  }
}
