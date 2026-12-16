#include <ESP8266WiFi.h>

// Private and installation-specific settings. Fill in your own values, but do not commit them.
// wavin_config.py stops the build while a value used by the selected module still says "Enter ... here".

const String   WIFI_SSID = "Enter wireless SSID here";         // wifi ssid
const String   WIFI_PASS = "Enter wireless password here";     // wifi password

const String   MQTT_SERVER = "Enter mqtt server address here"; // mqtt server address without port number
const uint16_t MQTT_PORT   = 1883;                             // mqtt port

// Password for OTA updates over WiFi, shared by all modules. Letters and digits only.
const char     OTA_PASSWORD[] = "Enter OTA password here";

// Per-module settings. The build environment selects the module (see platformio.ini):
//   pio run -e module1 ...  ->  WAVIN_MODULE == 1
//   pio run -e module2 ...  ->  WAVIN_MODULE == 2
#if WAVIN_MODULE == 1
const String   MQTT_USER      = "Enter mqtt username for module 1 here";
const String   MQTT_PASS      = "Enter mqtt password for module 1 here";
const char     OTA_HOSTNAME[] = "Enter a new hostname of your choice for module 1 here";
#elif WAVIN_MODULE == 2
const String   MQTT_USER      = "Enter mqtt username for module 2 here";
const String   MQTT_PASS      = "Enter mqtt password for module 2 here";
const char     OTA_HOSTNAME[] = "Enter a new hostname of your choice for module 2 here";
#else
#error "No module selected: build with -e module1 or -e module2 (see platformio.ini)"
#endif

const float    MIN_TEMP    = 10.0;                             // minimum temperature to set
const float    MAX_TEMP    = 35.0;                             // maximum temperature to set
const float    TEMP_STEP   = 0.5;                              // the temperature step size, either 0.5 or 1.0
