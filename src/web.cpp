#include <ESPAsyncWebServer.h>
#include <SPIFFS.h>
#include <Update.h>
#include <WiFi.h>
#include <ArduinoJson.h>
#include <Arduino.h>
#include <time.h>
#include <stdlib.h>
#include <math.h>
#include <cstring>
#include <memory>
#include <esp_system.h>
#include "esp_ota_ops.h"

#include "settings.h"
#include "units.h"
#include "display.h"
#include "datetimesettings.h"
#include "tempest.h"
#include "system.h"
#include "datalogger.h"
#include "weather_countries.h"
#include "sensors.h"
#include "ir_codes.h"
#include "wifisettings.h"
#include "default_values.h"
#include "notifications.h"
#include "alarm.h"
#include "audio_announcer.h"
#include "menu.h"
#include "mp3_player.h"
#include "noaa.h"
#include "sd_card.h"
#include "worldtime.h"
#include "app_state.h"
#include "weather_provider.h"
#include "screen_manager.h"
#include "mqtt_client.h"
#include "psram_utils.h"
#include "generated_web_assets.h"
#include "web.h"
#include "cloud_manager.h"
#include "device_identity.h"
#include "chime_catalog.h"
#include <new>

static AppState &app = appState();
bool otaInProgress = false;

#define dayFormat app.dayFormat
#define dataSource app.dataSource
#define autoRotate app.autoRotate
#define manualScreen app.manualScreen
#define autoRotateInterval app.autoRotateInterval
#define units app.units
#define theme app.theme
#define brightness app.brightness
#define scrollSpeed app.scrollSpeed
#define scrollLevel app.scrollLevel
#define splashDurationSec app.splashDurationSec
#define autoBrightness app.autoBrightness
#define customMsg app.customMsg
#define wifiSSID app.wifiSSID
#define wifiPass app.wifiPass
#define owmCity app.owmCity
#define owmApiKey app.owmApiKey
#define wfToken app.wfToken
#define wfStationId app.wfStationId
#define owmCountryIndex app.owmCountryIndex
#define owmCountryCustom app.owmCountryCustom
#define tempOffset app.tempOffset
#define humOffset app.humOffset
#define lightGain app.lightGain
#define speakerVolume app.speakerVolume
#define notificationVolume app.notificationVolume
#define mp3Volume app.mp3Volume
#define alarmVolume app.alarmVolume
#define alarmSoundMode app.alarmSoundMode
#define alarmEnabled app.alarmEnabled
#define alarmHour app.alarmHour
#define alarmMinute app.alarmMinute
#define alarmRepeatMode app.alarmRepeatMode
#define alarmWeeklyDay app.alarmWeeklyDay
#define noaaAlertsEnabled app.noaaAlertsEnabled
#define noaaLatitude app.noaaLatitude
#define noaaLongitude app.noaaLongitude
#define noaaFetchSource app.noaaFetchSource
#define debugMemoryLogs app.debugMemoryLogs
#define forecastLinesPerDay app.forecastLinesPerDay
#define forecastPauseMs app.forecastPauseMs
#define forecastIconSize app.forecastIconSize
#define rtc app.rtc
#define tzOffset app.tzOffset
#define dateFmt app.dateFmt
#define fmt24 app.fmt24
#define ntpServerHost app.ntpServerHost
#define scrollDelays app.scrollDelays
#define reset_Time_and_Date_Display app.reset_Time_and_Date_Display

#define str_Weather_Conditions app.str_Weather_Conditions
#define str_Temp app.str_Temp
#define str_Humd app.str_Humd
#define chr_t_hour app.chr_t_hour
#define chr_t_minute app.chr_t_minute
#define chr_t_second app.chr_t_second
#define deviceHostname app.deviceHostname

AsyncWebServer server(80);
static AsyncWebSocket g_appWs("/ws/app");
static bool webServerRunning = false;
static uint16_t g_activeAppWsClients = 0;
static constexpr size_t kMaxSettingsBodyBytes = 8192;
static constexpr size_t kMaxTimeBodyBytes = 2048;
static constexpr size_t kMaxWorldTimeBodyBytes = 8192;
static constexpr size_t kMaxAppBodyBytes = 1024;
static constexpr size_t kMaxSdEntriesPerResponse = 256;
static constexpr uint32_t kAppWeatherBroadcastMinMs = 5000u;
static constexpr uint32_t kAppIndoorBroadcastMinMs = 5000u;
static constexpr uint32_t kAppDeviceBroadcastMinMs = 10000u;
static constexpr uint32_t kAppAlertBroadcastMinMs = 1000u;
static constexpr uint32_t kAppLightningBroadcastMinMs = 5000u;
static constexpr uint16_t kMaxAppWsClients = 2;
static String g_otaLastError;
static bool g_otaUploadStarted = false;
static bool g_otaUploadFinished = false;

#define WEB_UI_DISABLED 0
#define WEB_UI_MINIMAL 1
#define WEB_UI_FULL 2

#ifndef WEB_UI_MODE
#define WEB_UI_MODE WEB_UI_MINIMAL
#endif

#if WEB_UI_MODE != WEB_UI_DISABLED && WEB_UI_MODE != WEB_UI_MINIMAL && WEB_UI_MODE != WEB_UI_FULL
#error "WEB_UI_MODE must be WEB_UI_DISABLED (0), WEB_UI_MINIMAL (1), or WEB_UI_FULL (2)."
#endif

#if WEB_UI_MODE == WEB_UI_DISABLED

void setupWebServer() {}

void webTick() {}

void broadcastAppSettingsUpdate(const char *section)
{
    (void)section;
}

bool webServerIsRunning()
{
    return false;
}

#else

namespace
{
static void refreshAppRuntimeState(bool force);

volatile bool g_webPendingQuickRestore = false;
volatile bool g_webPendingFactoryReset = false;
volatile bool g_webPendingReboot = false;
volatile uint32_t g_webRebootAtMs = 0;
volatile bool g_rebootTaskScheduled = false;
bool g_deferLocationResolveInWebRequest = false;
volatile bool g_webLocationResolveRunning = false;

volatile bool g_ntpSyncRunning = false;
volatile bool g_ntpSyncLastOk = false;

bool g_wifiScanPrimed = false;
bool g_wifiScanIncludeHidden = false;

struct RequestBodyBuffer
{
  char *data = nullptr;
  size_t length = 0;
  size_t capacity = 0;

  ~RequestBodyBuffer()
  {
    wxv::memory::freeCaps(data);
  }

  bool reserve(size_t bytes)
  {
    capacity = bytes + 1;
    data = static_cast<char *>(wxv::memory::allocatePreferPsram(capacity));
    if (!data)
    {
      capacity = 0;
      return false;
    }
    data[0] = '\0';
    return true;
  }

  bool append(const uint8_t *chunk, size_t chunkLen)
  {
    if (!data || length + chunkLen > capacity - 1)
    {
      return false;
    }

    memcpy(data + length, chunk, chunkLen);
    length += chunkLen;
    data[length] = '\0';
    return true;
  }
};

RequestBodyBuffer *createRequestBodyBuffer(AsyncWebServerRequest *req, size_t total, size_t maxBytes)
{
  if (total > maxBytes)
  {
    req->send(413, "text/plain", "Payload too large");
    return nullptr;
  }

  RequestBodyBuffer *body = new (std::nothrow) RequestBodyBuffer();
  if (!body)
  {
    req->send(500, "text/plain", "Body alloc failed");
    return nullptr;
  }

  if (!body->reserve(total))
  {
    delete body;
    req->send(500, "text/plain", "Body alloc failed");
    return nullptr;
  }

  req->_tempObject = body;
  return body;
}

RequestBodyBuffer *requestBodyBuffer(AsyncWebServerRequest *req)
{
  return static_cast<RequestBodyBuffer *>(req->_tempObject);
}

void destroyRequestBodyBuffer(AsyncWebServerRequest *req)
{
  delete requestBodyBuffer(req);
  req->_tempObject = nullptr;
}

bool appendRequestBodyChunk(AsyncWebServerRequest *req, uint8_t *data, size_t len, size_t index, size_t total, size_t maxBytes)
{
  RequestBodyBuffer *body = (index == 0) ? createRequestBodyBuffer(req, total, maxBytes)
                                         : requestBodyBuffer(req);
  if (!body)
  {
    return false;
  }

  if (!body->append(data, len))
  {
    destroyRequestBodyBuffer(req);
    req->send(413, "text/plain", "Payload too large");
    return false;
  }

  return true;
}

void rebootTask(void *param)
{
  const uint32_t delayMs = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(param));
  if (delayMs > 0)
    vTaskDelay(pdMS_TO_TICKS(delayMs));
  esp_restart();
}

void scheduleDeferredReboot(uint32_t delayMs)
{
  g_webPendingReboot = true;
  g_webRebootAtMs = millis() + delayMs;

  if (g_rebootTaskScheduled)
    return;

  g_rebootTaskScheduled = true;
  BaseType_t created = xTaskCreatePinnedToCore(
      rebootTask,
      "wxv-reboot",
      4096,
      reinterpret_cast<void *>(static_cast<uintptr_t>(delayMs)),
      1,
      nullptr,
      1);
  if (created != pdPASS)
    g_rebootTaskScheduled = false;
}

const web_assets::EmbeddedAsset *findEmbeddedAsset(const char *path)
{
  for (size_t i = 0; i < web_assets::kAssetCount; ++i)
  {
    if (strcmp(web_assets::kAssets[i].path, path) == 0)
      return &web_assets::kAssets[i];
  }
  return nullptr;
}

void sendEmbeddedAsset(AsyncWebServerRequest *req, const web_assets::EmbeddedAsset &asset)
{
  AsyncWebServerResponse *res = req->beginResponse(200, asset.contentType, asset.data, asset.size);
  res->addHeader("Cache-Control", asset.cacheControl);
  req->send(res);
}

void sendEmbeddedAssetByPath(AsyncWebServerRequest *req, const char *path)
{
  const web_assets::EmbeddedAsset *asset = findEmbeddedAsset(path);
  if (!asset)
  {
    req->send(404, "text/plain", "Not found");
    return;
  }
  sendEmbeddedAsset(req, *asset);
}

bool ensureStorageMounted()
{
  return wxv::storage::isMounted() || wxv::storage::begin();
}

void sendJsonMessage(AsyncWebServerRequest *req, int status, bool ok, const String &message)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["ok"] = ok;
  if (ok)
    doc["message"] = message;
  else
    doc["error"] = message;

  String payload;
  serializeJson(doc, payload);
  req->send(status, "application/json", payload);
}

bool normalizeStoragePath(const String &rawPath, String &outPath)
{
  String working = rawPath;
  working.trim();
  working.replace('\\', '/');
  while (working.indexOf("//") >= 0)
    working.replace("//", "/");

  if (working.isEmpty())
  {
    outPath = "/";
    return true;
  }

  if (!working.startsWith("/"))
    working = "/" + working;

  String normalized = "/";
  int start = 1;
  while (start <= working.length())
  {
    int slash = working.indexOf('/', start);
    String segment = (slash >= 0) ? working.substring(start, slash) : working.substring(start);
    if (!segment.isEmpty())
    {
      if (segment == "." || segment == "..")
        return false;
      if (normalized.length() > 1)
        normalized += "/";
      normalized += segment;
    }
    if (slash < 0)
      break;
    start = slash + 1;
  }

  outPath = normalized;
  return true;
}

bool normalizeStorageName(const String &rawName, String &outName)
{
  String name = rawName;
  name.trim();
  if (name.isEmpty() || name == "." || name == "..")
    return false;

  for (size_t i = 0; i < name.length(); ++i)
  {
    const char ch = name.charAt(i);
    if (ch == '/' || ch == '\\' || static_cast<unsigned char>(ch) < 32)
      return false;
  }

  outName = name;
  return true;
}

String storageParentPath(const String &path)
{
  if (path.length() <= 1)
    return "/";
  const int slash = path.lastIndexOf('/');
  if (slash <= 0)
    return "/";
  return path.substring(0, slash);
}

bool joinStoragePath(const String &dir, const String &name, String &outPath)
{
  String normalizedDir;
  String normalizedName;
  if (!normalizeStoragePath(dir, normalizedDir) || !normalizeStorageName(name, normalizedName))
    return false;

  outPath = (normalizedDir == "/") ? ("/" + normalizedName) : (normalizedDir + "/" + normalizedName);
  return true;
}

bool storagePathIsDirectory(const String &path)
{
  File node = SD.open(path.c_str(), FILE_READ);
  if (!node)
    return false;
  const bool isDir = node.isDirectory();
  node.close();
  return isDir;
}

bool deleteStorageRecursive(const String &path)
{
  if (path.isEmpty() || path == "/")
    return false;

  File node = SD.open(path.c_str(), FILE_READ);
  if (!node)
    return false;

  const bool isDir = node.isDirectory();
  node.close();

  if (!isDir)
    return wxv::storage::remove(path.c_str());

  File dir = SD.open(path.c_str(), FILE_READ);
  if (!dir || !dir.isDirectory())
  {
    if (dir)
      dir.close();
    return false;
  }

  File child = dir.openNextFile();
  while (child)
  {
    const String childPath = child.path();
    child.close();
    if (!deleteStorageRecursive(childPath))
    {
      dir.close();
      return false;
    }
    child = dir.openNextFile();
  }
  dir.close();

  return wxv::storage::rmdir(path.c_str());
}

const char *storageContentType(const String &path)
{
  String lower = path;
  lower.toLowerCase();
  if (lower.endsWith(".txt") || lower.endsWith(".log") || lower.endsWith(".csv"))
    return "text/plain";
  if (lower.endsWith(".json"))
    return "application/json";
  if (lower.endsWith(".html"))
    return "text/html";
  if (lower.endsWith(".css"))
    return "text/css";
  if (lower.endsWith(".js"))
    return "application/javascript";
  if (lower.endsWith(".wav"))
    return "audio/wav";
  if (lower.endsWith(".mp3"))
    return "audio/mpeg";
  if (lower.endsWith(".png"))
    return "image/png";
  if (lower.endsWith(".jpg") || lower.endsWith(".jpeg"))
    return "image/jpeg";
  if (lower.endsWith(".gif"))
    return "image/gif";
  if (lower.endsWith(".svg"))
    return "image/svg+xml";
  if (lower.endsWith(".bin"))
    return "application/octet-stream";
  return "application/octet-stream";
}

struct SdUploadState
{
  File file;
  String path;
  String error;
  size_t written = 0;

  ~SdUploadState()
  {
    if (file)
      file.close();
  }
};

void webLocationResolveTask(void *param)
{
  (void)param;
  const bool ok = resolveDeviceLocationCoordinates(true);
  if (!ok)
  {
    if (deviceLocationResolverSource.isEmpty())
      deviceLocationResolverSource = "web-task";
    if (deviceLocationResolverStage.isEmpty())
      deviceLocationResolverStage = "task-fail";
    saveNoaaSettings();
  }
  notifyNoaaSettingsChanged();
  refreshAppRuntimeState(true);
  broadcastAppSettingsUpdate("location");
  g_webLocationResolveRunning = false;
  vTaskDelete(nullptr);
}

bool scheduleWebLocationResolve()
{
  if (g_webLocationResolveRunning)
    return true;

  g_webLocationResolveRunning = true;
  BaseType_t created = xTaskCreatePinnedToCore(
      webLocationResolveTask,
      "wxv-loc-resolve",
      8192,
      nullptr,
      1,
      nullptr,
      0);
  if (created != pdPASS)
  {
    g_webLocationResolveRunning = false;
    return false;
  }
  return true;
}
} // namespace

static bool queueNtpSyncTask();
static long currentEpoch();
static const char *dataSourceLabel(int value);
static const char *screenModeLabel(ScreenMode mode);
static IRCodes::WxKey irKeyForButton(String btn);
namespace
{
struct AppRuntimeState
{
  struct DeviceInfo
  {
    char name[33] = "";
    char ip[16] = "";
    char mac[18] = "";
    bool online = false;
    uint32_t uptimeSec = 0;
    char currentScreen[20] = "";
    char dataSourceName[20] = "";
  } device;

  struct WifiInfo
  {
    char ssid[33] = "";
    int rssi = 0;
  } wifi;

  struct TimeInfo
  {
    char localIso[32] = "";
    char timezone[24] = "";
    char display[16] = "";
  } time;

  struct LocationInfo
  {
    float lat = NAN;
    float lon = NAN;
  } location;

  struct WeatherInfo
  {
    char source[20] = "";
    float tempF = NAN;
    float pressureInHg = NAN;
    int humidity = -1;
    char condition[32] = "";
    char updatedIso[32] = "";
    uint32_t updatedEpoch = 0;
  } weather;

  struct IndoorInfo
  {
    float tempF = NAN;
    int humidity = -1;
    float ahtTempF = NAN;
    int ahtHumidity = -1;
    int co2ppm = 0;
    float pressureInHg = NAN;
    float lightLux = NAN;
    int eqi = -1;
    char band[16] = "";
    char freshness[16] = "";
    char summary[48] = "";
    char action[48] = "";
    char trend[16] = "";
    char sensorStatus[16] = "";
    char sensorDetail[48] = "";
    uint32_t sensorAgeSec = 0;
  } indoor;

  struct AlertItem
  {
    char id[28] = "";
    char source[8] = "";
    char severity[12] = "";
    char headline[64] = "";
    char expires[28] = "";
  };

  struct AlertsInfo
  {
    size_t activeCount = 0;
    char highestSeverity[16] = "none";
    char primaryFullMessage[384] = "";
    AlertItem items[3];
    size_t itemCount = 0;
  } alerts;

  struct LightningInfo
  {
    bool enabled = false;
    float lastDistanceMi = NAN;
    char lastTimestamp[32] = "";
    int strikeCount = 0;
    char level[16] = "none";
  } lightning;

  struct SettingsInfo
  {
    bool autoRotateEnabled = false;
    int rotateIntervalSec = 15;
    char manualScreenName[24] = "Main";
    int returnToDefaultSec = 0;
    bool noaaEnabled = false;
    bool lightningEnabled = false;
    bool soundEnabled = false;
  } settings;

  uint32_t weatherWsSig = 0;
  uint32_t indoorWsSig = 0;
  uint32_t deviceWsSig = 0;
  uint32_t alertWsSig = 0;
  uint32_t lightningWsSig = 0;
  uint32_t lastRefreshMs = 0;
  uint32_t lastWeatherBroadcastMs = 0;
  uint32_t lastIndoorBroadcastMs = 0;
  uint32_t lastDeviceBroadcastMs = 0;
  uint32_t lastAlertBroadcastMs = 0;
  uint32_t lastLightningBroadcastMs = 0;
};

AppRuntimeState g_appRuntime;
uint32_t g_lastWeatherWsSig = 0;
uint32_t g_lastIndoorWsSig = 0;
uint32_t g_lastDeviceWsSig = 0;
uint32_t g_lastAlertWsSig = 0;
uint32_t g_lastLightningWsSig = 0;
bool g_appLightningEnabled = true;

static const char *manualScreenLabel(int value)
{
  switch (value)
  {
  case 0:
    return "Main";
  case 1:
    return "Weather";
  case 2:
    return "Forecast";
  case 3:
    return "Clock";
  case 4:
    return "Lightning";
  case 5:
    return "Current";
  case 6:
    return "Hourly";
  case 7:
    return "MP3 Player";
  default:
    return "Main";
  }
}

static int manualScreenValueFromName(const String &name)
{
  String value = name;
  value.trim();
  value.toLowerCase();
  if (value == "main")
    return 0;
  if (value == "weather")
    return 1;
  if (value == "forecast")
    return 2;
  if (value == "clock")
    return 3;
  if (value == "lightning")
    return 4;
  if (value == "current")
    return 5;
  if (value == "hourly")
    return 6;
  if (value == "mp3 player" || value == "mp3")
    return 7;
  return manualScreen;
}

static float celsiusToFahrenheitValue(float tempC)
{
  if (!isfinite(tempC))
    return NAN;
  return tempC * 9.0f / 5.0f + 32.0f;
}

static float hpaToInHgValue(float pressureHpa)
{
  if (!isfinite(pressureHpa))
    return NAN;
  return pressureHpa * 0.0295299831f;
}

static float kmToMilesValue(float km)
{
  if (!isfinite(km))
    return NAN;
  return km * 0.621371f;
}

static void copyToBuffer(char *dest, size_t destSize, const String &value)
{
  if (destSize == 0)
    return;
  strlcpy(dest, value.c_str(), destSize);
}

static void copyToBuffer(char *dest, size_t destSize, const char *value)
{
  if (destSize == 0)
    return;
  strlcpy(dest, value ? value : "", destSize);
}

static void appendToBuffer(char *dest, size_t destSize, const String &value)
{
  if (destSize == 0 || value.isEmpty())
    return;

  size_t used = strnlen(dest, destSize);
  if (used >= destSize - 1)
    return;
  strlcpy(dest + used, value.c_str(), destSize - used);
}

static void appendToBuffer(char *dest, size_t destSize, const char *value)
{
  if (destSize == 0 || !value || !value[0])
    return;

  size_t used = strnlen(dest, destSize);
  if (used >= destSize - 1)
    return;
  strlcpy(dest + used, value, destSize - used);
}

static void buildAlertPrimaryMessage(char *dest,
                                     size_t destSize,
                                     const String &headline,
                                     const String &description,
                                     const String &instruction)
{
  if (destSize == 0)
    return;

  dest[0] = '\0';
  const String &base = description.length() ? description : headline;
  appendToBuffer(dest, destSize, base);
  if (instruction.length() == 0 || instruction == base)
    return;

  appendToBuffer(dest, destSize, "\n\n");
  appendToBuffer(dest, destSize, instruction);
}

static constexpr uint32_t kSigSeed = 2166136261u;
static constexpr uint32_t kSigPrime = 16777619u;

static uint32_t hashAppend(uint32_t hash, const char *text)
{
  if (!text)
    return hash;
  while (*text)
  {
    hash ^= static_cast<uint8_t>(*text++);
    hash *= kSigPrime;
  }
  return hash;
}

static uint32_t hashAppend(uint32_t hash, const String &text)
{
  return hashAppend(hash, text.c_str());
}

static uint32_t hashAppend(uint32_t hash, int value)
{
  hash ^= static_cast<uint32_t>(value);
  hash *= kSigPrime;
  return hash;
}

static uint32_t hashAppend(uint32_t hash, uint32_t value)
{
  hash ^= value;
  hash *= kSigPrime;
  return hash;
}

static uint32_t hashAppend(uint32_t hash, float value, uint8_t decimals = 2)
{
  if (!isfinite(value))
    return hashAppend(hash, "nan");
  char buf[24];
  dtostrf(value, 0, decimals, buf);
  return hashAppend(hash, buf);
}

enum class IndoorBand : int8_t
{
  Unknown = -1,
  Critical = 0,
  Poor = 1,
  Moderate = 2,
  Good = 3,
};

static IndoorBand indoorBandFromCo2(float co2)
{
  if (!isfinite(co2) || co2 <= 0.0f)
    return IndoorBand::Unknown;
  if (co2 <= 800.0f)
    return IndoorBand::Good;
  if (co2 <= 1200.0f)
    return IndoorBand::Moderate;
  if (co2 <= 2000.0f)
    return IndoorBand::Poor;
  return IndoorBand::Critical;
}

static IndoorBand indoorBandFromTemp(float tempC)
{
  if (!isfinite(tempC))
    return IndoorBand::Unknown;
  if (tempC >= 20.0f && tempC <= 24.0f)
    return IndoorBand::Good;
  if ((tempC >= 18.0f && tempC < 20.0f) || (tempC > 24.0f && tempC <= 26.0f))
    return IndoorBand::Moderate;
  if ((tempC >= 16.0f && tempC < 18.0f) || (tempC > 26.0f && tempC <= 28.0f))
    return IndoorBand::Poor;
  return IndoorBand::Critical;
}

static IndoorBand indoorBandFromHumidity(float humidity)
{
  if (!isfinite(humidity))
    return IndoorBand::Unknown;
  if (humidity >= 35.0f && humidity <= 55.0f)
    return IndoorBand::Good;
  if ((humidity >= 30.0f && humidity < 35.0f) || (humidity > 55.0f && humidity <= 60.0f))
    return IndoorBand::Moderate;
  if ((humidity >= 25.0f && humidity < 30.0f) || (humidity > 60.0f && humidity <= 70.0f))
    return IndoorBand::Poor;
  return IndoorBand::Critical;
}

static IndoorBand indoorBandFromPressure(float pressureHpa)
{
  if (!isfinite(pressureHpa) || pressureHpa < 200.0f)
    return IndoorBand::Unknown;
  if (pressureHpa >= 995.0f && pressureHpa <= 1025.0f)
    return IndoorBand::Good;
  if ((pressureHpa >= 985.0f && pressureHpa < 995.0f) || (pressureHpa > 1025.0f && pressureHpa <= 1035.0f))
    return IndoorBand::Moderate;
  if ((pressureHpa >= 970.0f && pressureHpa < 985.0f) || (pressureHpa > 1035.0f && pressureHpa <= 1045.0f))
    return IndoorBand::Poor;
  return IndoorBand::Critical;
}

static int indoorBandScore(IndoorBand band)
{
  switch (band)
  {
  case IndoorBand::Good:
    return 3;
  case IndoorBand::Moderate:
    return 2;
  case IndoorBand::Poor:
    return 1;
  case IndoorBand::Critical:
    return 0;
  default:
    return -1;
  }
}

static const char *indoorBandLabel(IndoorBand band)
{
  switch (band)
  {
  case IndoorBand::Good:
    return "good";
  case IndoorBand::Moderate:
    return "moderate";
  case IndoorBand::Poor:
    return "poor";
  case IndoorBand::Critical:
    return "critical";
  default:
    return "unknown";
  }
}

struct IndoorDerivedState
{
  float tempC = NAN;
  float humidity = NAN;
  float pressureHpa = NAN;
  float co2ppm = NAN;
  int eqi = -1;
  IndoorBand overallBand = IndoorBand::Unknown;
  IndoorBand co2Band = IndoorBand::Unknown;
  IndoorBand tempBand = IndoorBand::Unknown;
  IndoorBand humidityBand = IndoorBand::Unknown;
  IndoorBand pressureBand = IndoorBand::Unknown;
  float co2Delta30m = NAN;
  float co2SlopePpmPerHour = NAN;
  const char *freshness = "unknown";
  const char *sensorStatus = "unknown";
  String sensorDetail;
  uint32_t sensorAgeSec = 0;
  String summary;
  String action;
  String trend;
};

static IndoorDerivedState buildIndoorDerivedState()
{
  IndoorDerivedState state;

  state.tempC = currentIndoorTemperatureC();
  state.humidity = currentIndoorHumidityPercent();

  if (!isnan(bmp280_pressure) && bmp280_pressure > 200.0f)
    state.pressureHpa = bmp280_pressure;
  if (currentAirCo2Ppm() > 0)
    state.co2ppm = static_cast<float>(currentAirCo2Ppm());

  state.co2Band = indoorBandFromCo2(state.co2ppm);
  state.tempBand = indoorBandFromTemp(state.tempC);
  state.humidityBand = indoorBandFromHumidity(state.humidity);
  state.pressureBand = indoorBandFromPressure(state.pressureHpa);

  struct WeightedBand
  {
    IndoorBand band;
    float weight;
  };
  const WeightedBand weightedBands[] = {
      {state.co2Band, 0.45f},
      {state.tempBand, 0.20f},
      {state.humidityBand, 0.20f},
      {state.pressureBand, 0.15f},
  };

  float weightedScore = 0.0f;
  float totalWeight = 0.0f;
  for (const auto &entry : weightedBands)
  {
    int score = indoorBandScore(entry.band);
    if (score < 0)
      continue;
    weightedScore += (static_cast<float>(score) / 3.0f) * entry.weight;
    totalWeight += entry.weight;
  }
  if (totalWeight > 0.0f)
  {
    state.eqi = static_cast<int>(roundf((weightedScore / totalWeight) * 100.0f));
    if (state.eqi >= 75)
      state.overallBand = IndoorBand::Good;
    else if (state.eqi >= 50)
      state.overallBand = IndoorBand::Moderate;
    else if (state.eqi >= 25)
      state.overallBand = IndoorBand::Poor;
    else
      state.overallBand = IndoorBand::Critical;
  }

  if (!isnan(state.co2ppm))
  {
    // In ENS160 mode this is estimated CO2 (eCO2), not direct NDIR CO2.
    // We still apply the same UI thresholds so indoor guidance works in both modes.
    if (state.co2ppm <= 600.0f)
      state.freshness = "fresh";
    else if (state.co2ppm <= 900.0f)
      state.freshness = "comfortable";
    else if (state.co2ppm <= 1200.0f)
      state.freshness = "elevated";
    else if (state.co2ppm <= 2000.0f)
      state.freshness = "stale";
    else
      state.freshness = "poor";
  }

  if (!hasAnyInternalSensors())
  {
    state.sensorStatus = "absent";
    state.sensorDetail = "no internal sensors detected";
  }
  else if (!hasIndoorCo2Sensor())
  {
    state.sensorStatus = "partial";
    state.sensorDetail = "no internal CO2 sensor detected";
  }
  else if (!airSensorReady)
  {
    state.sensorStatus = "fault";
    if (airSensorLastError != 0)
      state.sensorDetail = String(activeAirSensorShortName()) + " init/read error " + String(airSensorLastError);
    else
      state.sensorDetail = String(activeAirSensorShortName()) + " not ready";
  }
  else if (airSensorIsWarmingUp())
  {
    state.sensorStatus = "warming";
    state.sensorDetail = String(activeAirSensorShortName()) + " warmup in progress";
  }
  else if (!airSensorDataIsFresh())
  {
    state.sensorStatus = "stale";
    state.sensorDetail = String(activeAirSensorShortName()) + " data older than 90 seconds";
  }
  else
  {
    state.sensorStatus = "fresh";
    state.sensorDetail = String(activeAirSensorShortName()) + " data fresh";
  }
  if (bmp280Present && !bmp280Ready)
  {
    if (strcmp(state.sensorStatus, "fresh") == 0)
      state.sensorStatus = "fault";
    if (state.sensorDetail.length() > 0)
      state.sensorDetail += "; ";
    state.sensorDetail += "bmp280 not ready";
  }
  if (airSensorLastSuccessMs != 0)
    state.sensorAgeSec = static_cast<uint32_t>((millis() - airSensorLastSuccessMs) / 1000UL);

  const auto &log = getSensorLog();
  if (!isnan(state.co2ppm) && !log.empty())
  {
    const uint32_t latestTs = log.back().ts;
    float co2At30m = NAN;
    float earliestRecentCo2 = NAN;
    uint32_t earliestRecentTs = 0;
    for (size_t i = log.size(); i-- > 0;)
    {
      const SensorSample &sample = log[i];
      if (!isnan(sample.co2) && sample.co2 > 0.0f)
      {
        if (isnan(earliestRecentCo2))
        {
          earliestRecentCo2 = sample.co2;
          earliestRecentTs = sample.ts;
        }
        if (latestTs > sample.ts && (latestTs - sample.ts) >= 1800UL)
        {
          co2At30m = sample.co2;
          break;
        }
      }
    }
    if (!isnan(co2At30m))
      state.co2Delta30m = state.co2ppm - co2At30m;

    if (!isnan(earliestRecentCo2) && earliestRecentTs < latestTs)
    {
      const float hours = static_cast<float>(latestTs - earliestRecentTs) / 3600.0f;
      if (hours > 0.05f)
        state.co2SlopePpmPerHour = (state.co2ppm - earliestRecentCo2) / hours;
    }
  }

  if (!isnan(state.co2SlopePpmPerHour))
  {
    if (state.co2SlopePpmPerHour >= 180.0f)
      state.trend = "rising fast";
    else if (state.co2SlopePpmPerHour >= 60.0f)
      state.trend = "rising";
    else if (state.co2SlopePpmPerHour <= -180.0f)
      state.trend = "dropping fast";
    else if (state.co2SlopePpmPerHour <= -60.0f)
      state.trend = "dropping";
    else
      state.trend = "steady";
  }
  else
  {
    state.trend = "steady";
  }

  if (strcmp(state.sensorStatus, "warming") == 0)
  {
    state.summary = String(airSensorCo2Label()) + " sensor warming up";
    state.action = "Wait for a fresh baseline before trusting ventilation advice";
  }
  else if (strcmp(state.sensorStatus, "stale") == 0)
  {
    state.summary = "Indoor data is stale";
    state.action = "Check sensor connection before acting on CO2 readings";
  }
  else if (strcmp(state.sensorStatus, "fault") == 0)
  {
    if (bmp280Present && !bmp280Ready && hasIndoorCo2Sensor() && !airSensorReady)
    {
      state.summary = "Indoor sensors fault detected";
      state.action = String("Inspect ") + activeAirSensorShortName() + " and BMP280 wiring or power cycle the device";
    }
    else if (bmp280Present && !bmp280Ready)
    {
      state.summary = "Pressure sensor fault detected";
      state.action = "Inspect the BMP280 wiring or replace the sensor";
    }
    else
    {
      state.summary = String(airSensorCo2Label()) + " sensor fault detected";
      state.action = String("Inspect the ") + activeAirSensorShortName() + " wiring or power cycle the device";
    }
  }
  else if (!isnan(state.co2ppm) && state.co2ppm > 1200.0f)
  {
    state.summary = "Indoor air is stale";
    state.action = (!isnan(state.co2SlopePpmPerHour) && state.co2SlopePpmPerHour > 100.0f)
                       ? "Ventilate now, CO2 is climbing quickly"
                       : "Open windows or run ventilation";
  }
  else if (!isnan(state.co2ppm) && state.co2ppm > 900.0f)
  {
    state.summary = "CO2 is elevated";
    state.action = "Add light ventilation before the room gets stuffy";
  }
  else if (state.humidityBand == IndoorBand::Poor || state.humidityBand == IndoorBand::Critical)
  {
    state.summary = (isfinite(state.humidity) && state.humidity < 35.0f) ? "Indoor air is dry" : "Indoor air is humid";
    state.action = (isfinite(state.humidity) && state.humidity < 35.0f) ? "Run a humidifier or reduce HVAC drying" : "Run dehumidification or increase airflow";
  }
  else if (state.tempBand == IndoorBand::Poor || state.tempBand == IndoorBand::Critical)
  {
    state.summary = "Indoor temperature is outside the comfort range";
    state.action = "Adjust HVAC toward the comfort band";
  }
  else
  {
    state.summary = "Indoor air looks healthy";
    state.action = "No immediate action needed";
  }

  return state;
}

static String formatIsoLocalTime(time_t epoch)
{
  if (epoch <= 0)
    return String("");
  struct tm tmLocal = {};
  if (!localtime_r(&epoch, &tmLocal))
    return String("");

  char buf[40];
  if (strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S%z", &tmLocal) == 0)
    return String("");

  String iso(buf);
  if (iso.length() == 24)
  {
    iso = iso.substring(0, 22) + ":" + iso.substring(22);
  }
  return iso;
}

static String formatCurrentIsoLocalTime()
{
  return formatIsoLocalTime(static_cast<time_t>(currentEpoch()));
}

static String highestAlertSeverity()
{
  static const char *kNone = "none";
  static const char *kWatch = "watch";
  static const char *kAdvisory = "advisory";
  static const char *kWarning = "warning";

  size_t count = noaaAlertCount();
  if (count == 0)
    return String(kNone);

  int bestRank = 0;
  String best = kNone;
  NwsAlert alert;
  for (size_t i = 0; i < count; ++i)
  {
    if (!noaaGetAlert(i, alert))
      continue;

    String severity = alert.severity;
    severity.toLowerCase();
    int rank = 1;
    if (severity.indexOf("warning") >= 0)
    {
      rank = 4;
      severity = kWarning;
    }
    else if (severity.indexOf("watch") >= 0)
    {
      rank = 3;
      severity = kWatch;
    }
    else if (severity.indexOf("advisory") >= 0)
    {
      rank = 2;
      severity = kAdvisory;
    }

    if (rank > bestRank)
    {
      bestRank = rank;
      best = severity;
    }
  }
  return best;
}

static void serializeCompactFloat(JsonVariant dst, float value, uint8_t digits = 1)
{
  if (isfinite(value))
    dst.set(serialized(String(value, static_cast<unsigned int>(digits))));
  else
    dst.set(nullptr);
}

static String serializeJsonToReservedString(JsonDocument &doc)
{
  String payload;
  payload.reserve(measureJson(doc) + 1);
  serializeJson(doc, payload);
  return payload;
}

static String buildAppStateJson(const AppRuntimeState &state)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  JsonObject device = doc["device"].to<JsonObject>();
  device["name"] = state.device.name;
  device["ip"] = state.device.ip;
  device["online"] = state.device.online;
  device["uptimeSec"] = state.device.uptimeSec;
  device["currentScreen"] = state.device.currentScreen;

  JsonObject wifi = doc["wifi"].to<JsonObject>();
  wifi["ssid"] = state.wifi.ssid;
  wifi["rssi"] = state.wifi.rssi;

  JsonObject time = doc["time"].to<JsonObject>();
  time["local"] = state.time.localIso;
  time["timezone"] = state.time.timezone;
  time["display"] = state.time.display;

  JsonObject location = doc["location"].to<JsonObject>();
  serializeCompactFloat(location["lat"], state.location.lat, 4);
  serializeCompactFloat(location["lon"], state.location.lon, 4);

  JsonObject weather = doc["weather"].to<JsonObject>();
  weather["source"] = state.weather.source;
  serializeCompactFloat(weather["tempF"], state.weather.tempF);
  serializeCompactFloat(weather["pressureInHg"], state.weather.pressureInHg, 2);
  if (state.weather.humidity >= 0)
    weather["humidity"] = state.weather.humidity;
  else
    weather["humidity"] = nullptr;
  weather["condition"] = state.weather.condition;
  weather["updated"] = state.weather.updatedIso[0] ? state.weather.updatedIso : nullptr;

  JsonObject indoor = doc["indoor"].to<JsonObject>();
  serializeCompactFloat(indoor["tempF"], state.indoor.tempF);
  if (state.indoor.humidity >= 0)
    indoor["humidity"] = state.indoor.humidity;
  else
    indoor["humidity"] = nullptr;
  serializeCompactFloat(indoor["ahtTempF"], state.indoor.ahtTempF);
  if (state.indoor.ahtHumidity >= 0)
    indoor["ahtHumidity"] = state.indoor.ahtHumidity;
  else
    indoor["ahtHumidity"] = nullptr;
  if (state.indoor.co2ppm > 0)
    indoor["co2ppm"] = state.indoor.co2ppm;
  else
    indoor["co2ppm"] = nullptr;
  serializeCompactFloat(indoor["pressureInHg"], state.indoor.pressureInHg, 2);
  serializeCompactFloat(indoor["lightLux"], state.indoor.lightLux, 1);
  if (state.indoor.eqi >= 0)
    indoor["eqi"] = state.indoor.eqi;
  else
    indoor["eqi"] = nullptr;
  indoor["band"] = state.indoor.band[0] ? state.indoor.band : nullptr;
  indoor["freshness"] = state.indoor.freshness[0] ? state.indoor.freshness : nullptr;
  indoor["summary"] = state.indoor.summary[0] ? state.indoor.summary : nullptr;
  indoor["action"] = state.indoor.action[0] ? state.indoor.action : nullptr;
  indoor["trend"] = state.indoor.trend[0] ? state.indoor.trend : nullptr;
  indoor["sensorStatus"] = state.indoor.sensorStatus[0] ? state.indoor.sensorStatus : nullptr;
  indoor["sensorDetail"] = state.indoor.sensorDetail[0] ? state.indoor.sensorDetail : nullptr;
  indoor["sensorAgeSec"] = state.indoor.sensorAgeSec;

  JsonObject alerts = doc["alerts"].to<JsonObject>();
  alerts["activeCount"] = state.alerts.activeCount;
  alerts["highestSeverity"] = state.alerts.highestSeverity;
  if (state.alerts.itemCount > 0)
  {
    alerts["headline"] = state.alerts.items[0].headline;
    alerts["message"] = state.alerts.primaryFullMessage[0] ? state.alerts.primaryFullMessage : nullptr;
  }
  else
  {
    alerts["headline"] = nullptr;
    alerts["message"] = nullptr;
  }

  JsonObject lightning = doc["lightning"].to<JsonObject>();
  lightning["enabled"] = state.lightning.enabled;
  serializeCompactFloat(lightning["lastDistanceMi"], state.lightning.lastDistanceMi);
  lightning["strikeCount"] = state.lightning.strikeCount;

  return serializeJsonToReservedString(doc);
}

static void populateAppStateJson(JsonDocument &doc, const AppRuntimeState &state)
{
  JsonObject device = doc["device"].to<JsonObject>();
  device["name"] = state.device.name;
  device["ip"] = state.device.ip;
  device["online"] = state.device.online;
  device["uptimeSec"] = state.device.uptimeSec;
  device["currentScreen"] = state.device.currentScreen;

  JsonObject wifi = doc["wifi"].to<JsonObject>();
  wifi["ssid"] = state.wifi.ssid;
  wifi["rssi"] = state.wifi.rssi;

  JsonObject time = doc["time"].to<JsonObject>();
  time["local"] = state.time.localIso;
  time["timezone"] = state.time.timezone;
  time["display"] = state.time.display;

  JsonObject location = doc["location"].to<JsonObject>();
  serializeCompactFloat(location["lat"], state.location.lat, 4);
  serializeCompactFloat(location["lon"], state.location.lon, 4);

  JsonObject weather = doc["weather"].to<JsonObject>();
  weather["source"] = state.weather.source;
  serializeCompactFloat(weather["tempF"], state.weather.tempF);
  serializeCompactFloat(weather["pressureInHg"], state.weather.pressureInHg, 2);
  if (state.weather.humidity >= 0)
    weather["humidity"] = state.weather.humidity;
  else
    weather["humidity"] = nullptr;
  weather["condition"] = state.weather.condition;
  weather["updated"] = state.weather.updatedIso[0] ? state.weather.updatedIso : nullptr;

  JsonObject indoor = doc["indoor"].to<JsonObject>();
  serializeCompactFloat(indoor["tempF"], state.indoor.tempF);
  if (state.indoor.humidity >= 0)
    indoor["humidity"] = state.indoor.humidity;
  else
    indoor["humidity"] = nullptr;
  serializeCompactFloat(indoor["ahtTempF"], state.indoor.ahtTempF);
  if (state.indoor.ahtHumidity >= 0)
    indoor["ahtHumidity"] = state.indoor.ahtHumidity;
  else
    indoor["ahtHumidity"] = nullptr;
  if (state.indoor.co2ppm > 0)
    indoor["co2ppm"] = state.indoor.co2ppm;
  else
    indoor["co2ppm"] = nullptr;
  serializeCompactFloat(indoor["pressureInHg"], state.indoor.pressureInHg, 2);
  serializeCompactFloat(indoor["lightLux"], state.indoor.lightLux, 1);
  if (state.indoor.eqi >= 0)
    indoor["eqi"] = state.indoor.eqi;
  else
    indoor["eqi"] = nullptr;
  indoor["band"] = state.indoor.band[0] ? state.indoor.band : nullptr;
  indoor["freshness"] = state.indoor.freshness[0] ? state.indoor.freshness : nullptr;
  indoor["summary"] = state.indoor.summary[0] ? state.indoor.summary : nullptr;
  indoor["action"] = state.indoor.action[0] ? state.indoor.action : nullptr;
  indoor["trend"] = state.indoor.trend[0] ? state.indoor.trend : nullptr;
  indoor["sensorStatus"] = state.indoor.sensorStatus[0] ? state.indoor.sensorStatus : nullptr;
  indoor["sensorDetail"] = state.indoor.sensorDetail[0] ? state.indoor.sensorDetail : nullptr;
  indoor["sensorAgeSec"] = state.indoor.sensorAgeSec;

  JsonObject alerts = doc["alerts"].to<JsonObject>();
  alerts["activeCount"] = state.alerts.activeCount;
  alerts["highestSeverity"] = state.alerts.highestSeverity;
  if (state.alerts.itemCount > 0)
  {
    alerts["headline"] = state.alerts.items[0].headline;
    alerts["message"] = state.alerts.primaryFullMessage[0] ? state.alerts.primaryFullMessage : nullptr;
  }
  else
  {
    alerts["headline"] = nullptr;
    alerts["message"] = nullptr;
  }

  JsonObject lightning = doc["lightning"].to<JsonObject>();
  lightning["enabled"] = state.lightning.enabled;
  serializeCompactFloat(lightning["lastDistanceMi"], state.lightning.lastDistanceMi);
  lightning["strikeCount"] = state.lightning.strikeCount;
}

static String buildAppDashboardJson(const AppRuntimeState &state)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["time"] = state.time.display;
  serializeCompactFloat(doc["tempF"], state.weather.tempF);
  if (state.weather.humidity >= 0)
    doc["humidity"] = state.weather.humidity;
  else
    doc["humidity"] = nullptr;
  doc["condition"] = state.weather.condition;
  serializeCompactFloat(doc["indoorTempF"], state.indoor.tempF);
  if (state.indoor.humidity >= 0)
    doc["indoorHumidity"] = state.indoor.humidity;
  else
    doc["indoorHumidity"] = nullptr;
  if (state.indoor.co2ppm > 0)
    doc["co2ppm"] = state.indoor.co2ppm;
  else
    doc["co2ppm"] = nullptr;
  if (state.indoor.eqi >= 0)
    doc["indoorEqi"] = state.indoor.eqi;
  else
    doc["indoorEqi"] = nullptr;
  doc["indoorBand"] = state.indoor.band[0] ? state.indoor.band : nullptr;
  doc["indoorSummary"] = state.indoor.summary[0] ? state.indoor.summary : nullptr;
  doc["alertCount"] = state.alerts.activeCount;
  doc["currentScreen"] = state.device.currentScreen;
  doc["rssi"] = state.wifi.rssi;
  return serializeJsonToReservedString(doc);
}

static void populateAppDashboardJson(JsonDocument &doc, const AppRuntimeState &state)
{
  doc["time"] = state.time.display;
  serializeCompactFloat(doc["tempF"], state.weather.tempF);
  if (state.weather.humidity >= 0)
    doc["humidity"] = state.weather.humidity;
  else
    doc["humidity"] = nullptr;
  doc["condition"] = state.weather.condition;
  serializeCompactFloat(doc["indoorTempF"], state.indoor.tempF);
  if (state.indoor.humidity >= 0)
    doc["indoorHumidity"] = state.indoor.humidity;
  else
    doc["indoorHumidity"] = nullptr;
  if (state.indoor.co2ppm > 0)
    doc["co2ppm"] = state.indoor.co2ppm;
  else
    doc["co2ppm"] = nullptr;
  if (state.indoor.eqi >= 0)
    doc["indoorEqi"] = state.indoor.eqi;
  else
    doc["indoorEqi"] = nullptr;
  doc["indoorBand"] = state.indoor.band[0] ? state.indoor.band : nullptr;
  doc["indoorSummary"] = state.indoor.summary[0] ? state.indoor.summary : nullptr;
  doc["alertCount"] = state.alerts.activeCount;
  doc["currentScreen"] = state.device.currentScreen;
  doc["rssi"] = state.wifi.rssi;
}

static String buildAppAlertsJson(const AppRuntimeState &state)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["activeCount"] = state.alerts.activeCount;
  doc["highestSeverity"] = state.alerts.highestSeverity;
  if (state.alerts.itemCount > 0)
  {
    doc["headline"] = state.alerts.items[0].headline;
    doc["message"] = state.alerts.primaryFullMessage[0] ? state.alerts.primaryFullMessage : nullptr;
    doc["fullMessage"] = state.alerts.primaryFullMessage[0] ? state.alerts.primaryFullMessage : nullptr;
  }
  else
  {
    doc["headline"] = nullptr;
    doc["message"] = nullptr;
    doc["fullMessage"] = nullptr;
  }
  JsonArray items = doc["items"].to<JsonArray>();
  for (size_t i = 0; i < state.alerts.itemCount; ++i)
  {
    JsonObject item = items.add<JsonObject>();
    item["id"] = state.alerts.items[i].id;
    item["source"] = state.alerts.items[i].source;
    item["severity"] = state.alerts.items[i].severity;
    item["headline"] = state.alerts.items[i].headline;
    item["fullMessage"] = (i == 0 && state.alerts.primaryFullMessage[0]) ? state.alerts.primaryFullMessage : nullptr;
    item["expires"] = state.alerts.items[i].expires[0] ? state.alerts.items[i].expires : nullptr;
  }
  return serializeJsonToReservedString(doc);
}

static void populateAppAlertsJson(JsonDocument &doc, const AppRuntimeState &state)
{
  doc["activeCount"] = state.alerts.activeCount;
  doc["highestSeverity"] = state.alerts.highestSeverity;
  if (state.alerts.itemCount > 0)
  {
    doc["headline"] = state.alerts.items[0].headline;
    doc["message"] = state.alerts.primaryFullMessage[0] ? state.alerts.primaryFullMessage : nullptr;
    doc["fullMessage"] = state.alerts.primaryFullMessage[0] ? state.alerts.primaryFullMessage : nullptr;
  }
  else
  {
    doc["headline"] = nullptr;
    doc["message"] = nullptr;
    doc["fullMessage"] = nullptr;
  }
  JsonArray items = doc["items"].to<JsonArray>();
  for (size_t i = 0; i < state.alerts.itemCount; ++i)
  {
    JsonObject item = items.add<JsonObject>();
    item["id"] = state.alerts.items[i].id;
    item["source"] = state.alerts.items[i].source;
    item["severity"] = state.alerts.items[i].severity;
    item["headline"] = state.alerts.items[i].headline;
    item["fullMessage"] = (i == 0 && state.alerts.primaryFullMessage[0]) ? state.alerts.primaryFullMessage : nullptr;
    item["expires"] = state.alerts.items[i].expires[0] ? state.alerts.items[i].expires : nullptr;
  }
}

static String buildAppLightningJson(const AppRuntimeState &state)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["enabled"] = state.lightning.enabled;
  serializeCompactFloat(doc["lastDistanceMi"], state.lightning.lastDistanceMi);
  doc["lastTimestamp"] = state.lightning.lastTimestamp[0] ? state.lightning.lastTimestamp : nullptr;
  doc["strikeCount"] = state.lightning.strikeCount;
  doc["level"] = state.lightning.level;
  return serializeJsonToReservedString(doc);
}

static void populateAppLightningJson(JsonDocument &doc, const AppRuntimeState &state)
{
  doc["enabled"] = state.lightning.enabled;
  serializeCompactFloat(doc["lastDistanceMi"], state.lightning.lastDistanceMi);
  doc["lastTimestamp"] = state.lightning.lastTimestamp[0] ? state.lightning.lastTimestamp : nullptr;
  doc["strikeCount"] = state.lightning.strikeCount;
  doc["level"] = state.lightning.level;
}

static String buildAppDeviceJson(const AppRuntimeState &state)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  const wxv::cloud::CloudRuntimeState &cloud = wxv::cloud::cloudState();
  doc["name"] = state.device.name;
  doc["ip"] = state.device.ip;
  doc["mac"] = state.device.mac;
  doc["ssid"] = state.wifi.ssid;
  doc["rssi"] = state.wifi.rssi;
  doc["uptimeSec"] = state.device.uptimeSec;
  doc["currentScreen"] = state.device.currentScreen;
  doc["dataSource"] = state.device.dataSourceName;
  doc["deviceUuid"] = wxv::cloud::deviceIdentity().uuid;
  doc["discoveredName"] = wxv::cloud::deviceIdentity().name;
  doc["firmwareVersion"] = String(__DATE__) + " " + String(__TIME__);
  doc["cloudEnabled"] = cloudEnabled;
  doc["cloudRegistered"] = cloud.registered;
  doc["relayConnected"] = cloud.relayConnected;
  doc["relayAuthenticated"] = cloud.relayAuthenticated;
  doc["cloudTimeReady"] = cloud.timeReady;
  doc["cloudLastError"] = cloud.lastError;
  doc["cloudHeartbeatFailures"] = cloud.heartbeatFailures;
  doc["cloudLastRegisterStatusCode"] = cloud.lastRegisterStatusCode;
  doc["cloudLastRegisterDetail"] = cloud.lastRegisterDetail;
  return serializeJsonToReservedString(doc);
}

static void populateAppDeviceJson(JsonDocument &doc, const AppRuntimeState &state)
{
  const wxv::cloud::CloudRuntimeState &cloud = wxv::cloud::cloudState();
  doc["name"] = state.device.name;
  doc["ip"] = state.device.ip;
  doc["mac"] = state.device.mac;
  doc["ssid"] = state.wifi.ssid;
  doc["rssi"] = state.wifi.rssi;
  doc["uptimeSec"] = state.device.uptimeSec;
  doc["currentScreen"] = state.device.currentScreen;
  doc["dataSource"] = state.device.dataSourceName;
  doc["deviceUuid"] = wxv::cloud::deviceIdentity().uuid;
  doc["discoveredName"] = wxv::cloud::deviceIdentity().name;
  doc["firmwareVersion"] = String(__DATE__) + " " + String(__TIME__);
  doc["cloudEnabled"] = cloudEnabled;
  doc["cloudRegistered"] = cloud.registered;
  doc["relayConnected"] = cloud.relayConnected;
  doc["relayAuthenticated"] = cloud.relayAuthenticated;
  doc["cloudTimeReady"] = cloud.timeReady;
  doc["cloudLastError"] = cloud.lastError;
  doc["cloudHeartbeatFailures"] = cloud.heartbeatFailures;
  doc["cloudLastRegisterStatusCode"] = cloud.lastRegisterStatusCode;
  doc["cloudLastRegisterDetail"] = cloud.lastRegisterDetail;
}

static String buildWeatherWsJson(const AppRuntimeState &state)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["type"] = "weather_update";
  doc["ts"] = state.time.localIso;
  JsonObject data = doc["data"].to<JsonObject>();
  serializeCompactFloat(data["tempF"], state.weather.tempF);
  serializeCompactFloat(data["pressureInHg"], state.weather.pressureInHg, 2);
  if (state.weather.humidity >= 0)
    data["humidity"] = state.weather.humidity;
  else
    data["humidity"] = nullptr;
  data["condition"] = state.weather.condition;
  return serializeJsonToReservedString(doc);
}

static String buildIndoorWsJson(const AppRuntimeState &state)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["type"] = "indoor_update";
  doc["ts"] = state.time.localIso;
  JsonObject data = doc["data"].to<JsonObject>();
  serializeCompactFloat(data["tempF"], state.indoor.tempF);
  serializeCompactFloat(data["ahtTempF"], state.indoor.ahtTempF);
  if (state.indoor.humidity >= 0)
    data["humidity"] = state.indoor.humidity;
  else
    data["humidity"] = nullptr;
  if (state.indoor.ahtHumidity >= 0)
    data["ahtHumidity"] = state.indoor.ahtHumidity;
  else
    data["ahtHumidity"] = nullptr;
  if (state.indoor.co2ppm > 0)
    data["co2ppm"] = state.indoor.co2ppm;
  else
    data["co2ppm"] = nullptr;
  serializeCompactFloat(data["pressureInHg"], state.indoor.pressureInHg, 2);
  serializeCompactFloat(data["lightLux"], state.indoor.lightLux, 1);
  if (state.indoor.eqi >= 0)
    data["eqi"] = state.indoor.eqi;
  else
    data["eqi"] = nullptr;
  data["band"] = state.indoor.band[0] ? state.indoor.band : nullptr;
  data["freshness"] = state.indoor.freshness[0] ? state.indoor.freshness : nullptr;
  data["summary"] = state.indoor.summary[0] ? state.indoor.summary : nullptr;
  data["action"] = state.indoor.action[0] ? state.indoor.action : nullptr;
  data["trend"] = state.indoor.trend[0] ? state.indoor.trend : nullptr;
  data["sensorStatus"] = state.indoor.sensorStatus[0] ? state.indoor.sensorStatus : nullptr;
  data["sensorDetail"] = state.indoor.sensorDetail[0] ? state.indoor.sensorDetail : nullptr;
  data["sensorAgeSec"] = state.indoor.sensorAgeSec;
  return serializeJsonToReservedString(doc);
}

static String buildDeviceWsJson(const AppRuntimeState &state)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["type"] = "device_update";
  doc["ts"] = state.time.localIso;
  JsonObject data = doc["data"].to<JsonObject>();
  data["currentScreen"] = state.device.currentScreen;
  data["uptimeSec"] = state.device.uptimeSec;
  data["rssi"] = state.wifi.rssi;
  return serializeJsonToReservedString(doc);
}

static String buildAlertWsJson(const AppRuntimeState &state)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["type"] = "alert_update";
  doc["ts"] = state.time.localIso;
  JsonObject data = doc["data"].to<JsonObject>();
  data["activeCount"] = state.alerts.activeCount;
  data["highestSeverity"] = state.alerts.highestSeverity;
  if (state.alerts.itemCount > 0)
  {
    data["headline"] = state.alerts.items[0].headline;
    data["message"] = state.alerts.primaryFullMessage[0] ? state.alerts.primaryFullMessage : nullptr;
    data["fullMessage"] = state.alerts.primaryFullMessage[0] ? state.alerts.primaryFullMessage : nullptr;
  }
  else
  {
    data["headline"] = nullptr;
    data["message"] = nullptr;
    data["fullMessage"] = nullptr;
  }
  return serializeJsonToReservedString(doc);
}

static String buildLightningWsJson(const AppRuntimeState &state)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["type"] = "lightning_update";
  doc["ts"] = state.time.localIso;
  JsonObject data = doc["data"].to<JsonObject>();
  serializeCompactFloat(data["lastDistanceMi"], state.lightning.lastDistanceMi);
  data["strikeCount"] = state.lightning.strikeCount;
  return serializeJsonToReservedString(doc);
}

static void rebuildAppRuntimeJson(AppRuntimeState &state)
{
  {
    uint32_t sig = kSigSeed;
    sig = hashAppend(sig, state.weather.tempF, 1);
    sig = hashAppend(sig, state.weather.humidity);
    sig = hashAppend(sig, state.weather.condition);
    state.weatherWsSig = sig;
  }

  {
    uint32_t sig = kSigSeed;
    sig = hashAppend(sig, state.indoor.tempF, 1);
    sig = hashAppend(sig, state.indoor.humidity);
    sig = hashAppend(sig, state.indoor.co2ppm);
    sig = hashAppend(sig, state.indoor.pressureInHg, 2);
    sig = hashAppend(sig, state.indoor.eqi);
    sig = hashAppend(sig, state.indoor.sensorStatus);
    sig = hashAppend(sig, state.indoor.sensorDetail);
    state.indoorWsSig = sig;
  }

  {
    uint32_t sig = kSigSeed;
    sig = hashAppend(sig, state.device.currentScreen);
    sig = hashAppend(sig, state.device.uptimeSec);
    sig = hashAppend(sig, state.wifi.rssi);
    state.deviceWsSig = sig;
  }

  {
    uint32_t sig = kSigSeed;
    sig = hashAppend(sig, static_cast<uint32_t>(state.alerts.activeCount));
    sig = hashAppend(sig, state.alerts.highestSeverity);
    if (state.alerts.itemCount > 0)
    {
      sig = hashAppend(sig, state.alerts.items[0].headline);
      sig = hashAppend(sig, state.alerts.primaryFullMessage);
    }
    state.alertWsSig = sig;
  }

  {
    uint32_t sig = kSigSeed;
    sig = hashAppend(sig, state.lightning.lastDistanceMi, 1);
    sig = hashAppend(sig, state.lightning.strikeCount);
    sig = hashAppend(sig, state.lightning.level);
    state.lightningWsSig = sig;
  }
}

static void refreshAppRuntimeState(bool force = false)
{
  uint32_t nowMs = millis();
  if (!force && g_appRuntime.lastRefreshMs != 0 &&
      static_cast<uint32_t>(nowMs - g_appRuntime.lastRefreshMs) < 1000u)
  {
    return;
  }

  const uint32_t lastWeatherBroadcastMs = g_appRuntime.lastWeatherBroadcastMs;
  const uint32_t lastIndoorBroadcastMs = g_appRuntime.lastIndoorBroadcastMs;
  const uint32_t lastDeviceBroadcastMs = g_appRuntime.lastDeviceBroadcastMs;
  const uint32_t lastAlertBroadcastMs = g_appRuntime.lastAlertBroadcastMs;
  const uint32_t lastLightningBroadcastMs = g_appRuntime.lastLightningBroadcastMs;

  g_appRuntime.~AppRuntimeState();
  new (&g_appRuntime) AppRuntimeState();
  AppRuntimeState &next = g_appRuntime;
  copyToBuffer(next.device.name, sizeof(next.device.name), deviceHostname.length() ? deviceHostname : String("WxVision"));
  copyToBuffer(next.device.ip, sizeof(next.device.ip), WiFi.localIP().toString());
  copyToBuffer(next.device.mac, sizeof(next.device.mac), WiFi.macAddress());
  next.device.online = (WiFi.status() == WL_CONNECTED);
  next.device.uptimeSec = millis() / 1000UL;
  copyToBuffer(next.device.currentScreen, sizeof(next.device.currentScreen),
               isScreenOff() ? "Screen Off" : screenModeLabel(currentScreen));
  copyToBuffer(next.device.dataSourceName, sizeof(next.device.dataSourceName), dataSourceLabel(dataSource));

  copyToBuffer(next.wifi.ssid, sizeof(next.wifi.ssid), WiFi.SSID());
  next.wifi.rssi = WiFi.RSSI();

  String nowIso = formatCurrentIsoLocalTime();
  copyToBuffer(next.time.localIso, sizeof(next.time.localIso), nowIso);
  copyToBuffer(next.time.timezone, sizeof(next.time.timezone), timezoneIsCustom() ? "Custom" : currentTimezoneId());
  snprintf(next.time.display, sizeof(next.time.display), "%s:%s:%s %s",
           chr_t_hour, chr_t_minute, chr_t_second, (fmt24 ? "" : ((atoi(chr_t_hour) >= 12) ? "PM" : "AM")));
  if (fmt24)
  {
    snprintf(next.time.display, sizeof(next.time.display), "%s:%s:%s", chr_t_hour, chr_t_minute, chr_t_second);
  }

  next.location.lat = noaaLatitude;
  next.location.lon = noaaLongitude;

  copyToBuffer(next.weather.source, sizeof(next.weather.source), dataSourceLabel(dataSource));
  if (isDataSourceForecastModel())
  {
    if (!isnan(currentCond.temp))
      next.weather.tempF = celsiusToFahrenheitValue(static_cast<float>(currentCond.temp));
    if (!isnan(currentCond.pressure))
      next.weather.pressureInHg = hpaToInHgValue(static_cast<float>(currentCond.pressure));
    if (currentCond.humidity >= 0)
      next.weather.humidity = currentCond.humidity;
    if (currentCond.cond.length() > 0)
      copyToBuffer(next.weather.condition, sizeof(next.weather.condition), currentCond.cond);
    next.weather.updatedEpoch = currentCond.time;
  }
  else
  {
    if (str_Temp.length() > 0 && str_Temp != "--")
      next.weather.tempF = celsiusToFahrenheitValue(static_cast<float>(atof(str_Temp.c_str())));
    if (str_Humd.length() > 0 && str_Humd != "--")
      next.weather.humidity = str_Humd.toInt();
    if (!isnan(currentCond.pressure))
      next.weather.pressureInHg = hpaToInHgValue(static_cast<float>(currentCond.pressure));
  }
  if (next.weather.condition[0] == '\0' && str_Weather_Conditions.length() > 0)
    copyToBuffer(next.weather.condition, sizeof(next.weather.condition), str_Weather_Conditions);
  copyToBuffer(next.weather.updatedIso, sizeof(next.weather.updatedIso),
               formatIsoLocalTime(static_cast<time_t>(next.weather.updatedEpoch)));

  const float indoorTempC = currentIndoorTemperatureC();
  const float indoorHumidity = currentIndoorHumidityPercent();
  if (!isnan(indoorTempC))
    next.indoor.tempF = celsiusToFahrenheitValue(indoorTempC);
  if (!isnan(indoorHumidity))
    next.indoor.humidity = static_cast<int>(roundf(indoorHumidity));
  if (!isnan(aht20_temp))
    next.indoor.ahtTempF = celsiusToFahrenheitValue(aht20_temp + tempOffset);
  if (!isnan(aht20_hum))
    next.indoor.ahtHumidity = static_cast<int>(roundf(constrain(aht20_hum + static_cast<float>(humOffset), 0.0f, 100.0f)));
  next.indoor.co2ppm = (currentAirCo2Ppm() > 0) ? currentAirCo2Ppm() : 0;
  if (!isnan(bmp280_pressure))
    next.indoor.pressureInHg = hpaToInHgValue(bmp280_pressure);
  float luxNow = getLastCalibratedLux();
  if (!isfinite(luxNow))
  {
    float rawLux = readBrightnessSensor();
    if (isfinite(rawLux))
      luxNow = getCalibratedLux(rawLux);
  }
  if (isfinite(luxNow))
    next.indoor.lightLux = luxNow;

  const IndoorDerivedState indoorDerived = buildIndoorDerivedState();
  next.indoor.eqi = indoorDerived.eqi;
  copyToBuffer(next.indoor.band, sizeof(next.indoor.band), indoorBandLabel(indoorDerived.overallBand));
  copyToBuffer(next.indoor.freshness, sizeof(next.indoor.freshness), indoorDerived.freshness);
  copyToBuffer(next.indoor.summary, sizeof(next.indoor.summary), indoorDerived.summary);
  copyToBuffer(next.indoor.action, sizeof(next.indoor.action), indoorDerived.action);
  copyToBuffer(next.indoor.trend, sizeof(next.indoor.trend), indoorDerived.trend);
  copyToBuffer(next.indoor.sensorStatus, sizeof(next.indoor.sensorStatus), indoorDerived.sensorStatus);
  copyToBuffer(next.indoor.sensorDetail, sizeof(next.indoor.sensorDetail), indoorDerived.sensorDetail);
  next.indoor.sensorAgeSec = indoorDerived.sensorAgeSec;

  next.alerts.activeCount = noaaAlertCount();
  copyToBuffer(next.alerts.highestSeverity, sizeof(next.alerts.highestSeverity), highestAlertSeverity());
  next.alerts.primaryFullMessage[0] = '\0';
  next.alerts.itemCount = min(next.alerts.activeCount, static_cast<size_t>(3));
  for (size_t i = 0; i < next.alerts.itemCount; ++i)
  {
    NwsAlert alert;
    if (!noaaGetAlert(i, alert))
      continue;
    copyToBuffer(next.alerts.items[i].id, sizeof(next.alerts.items[i].id), alert.id);
    copyToBuffer(next.alerts.items[i].source, sizeof(next.alerts.items[i].source), "NOAA");
    String severity = alert.severity;
    severity.toLowerCase();
    copyToBuffer(next.alerts.items[i].severity, sizeof(next.alerts.items[i].severity), severity);
    copyToBuffer(next.alerts.items[i].headline, sizeof(next.alerts.items[i].headline), alert.headline);
    if (i == 0)
    {
      buildAlertPrimaryMessage(next.alerts.primaryFullMessage,
                               sizeof(next.alerts.primaryFullMessage),
                               alert.headline,
                               alert.description,
                               alert.instruction);
    }
    copyToBuffer(next.alerts.items[i].expires, sizeof(next.alerts.items[i].expires), alert.expires);
  }

  next.lightning.enabled = g_appLightningEnabled && (dataSource == DATA_SOURCE_WEATHERFLOW);
  next.lightning.strikeCount = tempest.strikeCount;
  if (!isnan(tempest.lightningLastEventDistanceKm))
  {
    next.lightning.lastDistanceMi = kmToMilesValue(static_cast<float>(tempest.lightningLastEventDistanceKm));
  }
  else if (!isnan(tempest.strikeDist))
  {
    next.lightning.lastDistanceMi = kmToMilesValue(static_cast<float>(tempest.strikeDist));
  }
  copyToBuffer(next.lightning.lastTimestamp, sizeof(next.lightning.lastTimestamp),
               formatIsoLocalTime(static_cast<time_t>(tempest.lightningLastEventEpoch)));
  if (isfinite(next.lightning.lastDistanceMi))
  {
    if (next.lightning.lastDistanceMi <= 5.0f)
      copyToBuffer(next.lightning.level, sizeof(next.lightning.level), "nearby");
    else if (next.lightning.lastDistanceMi <= 15.0f)
      copyToBuffer(next.lightning.level, sizeof(next.lightning.level), "watch");
    else
      copyToBuffer(next.lightning.level, sizeof(next.lightning.level), "distant");
  }
  else
  {
    copyToBuffer(next.lightning.level, sizeof(next.lightning.level), "none");
  }

  next.settings.autoRotateEnabled = autoRotate != 0;
  next.settings.rotateIntervalSec = autoRotateInterval;
  copyToBuffer(next.settings.manualScreenName, sizeof(next.settings.manualScreenName), manualScreenLabel(manualScreen));
  next.settings.returnToDefaultSec = returnToDefaultSec;
  next.settings.noaaEnabled = noaaAlertsEnabled;
  next.settings.lightningEnabled = g_appLightningEnabled;
  next.settings.soundEnabled = (speakerVolume > 0);
  next.lastRefreshMs = nowMs;
  next.lastWeatherBroadcastMs = lastWeatherBroadcastMs;
  next.lastIndoorBroadcastMs = lastIndoorBroadcastMs;
  next.lastDeviceBroadcastMs = lastDeviceBroadcastMs;
  next.lastAlertBroadcastMs = lastAlertBroadcastMs;
  next.lastLightningBroadcastMs = lastLightningBroadcastMs;

  rebuildAppRuntimeJson(next);
}

static void sendAppJson(AsyncWebServerRequest *req, const String &payload)
{
  AsyncWebServerResponse *res = req->beginResponse(200, "application/json", payload);
  res->addHeader("Cache-Control", "no-store, max-age=0");
  req->send(res);
}

static void sendAppJsonDocument(AsyncWebServerRequest *req, JsonDocument &doc)
{
  AsyncResponseStream *res = req->beginResponseStream("application/json");
  res->addHeader("Cache-Control", "no-store, max-age=0");
  serializeJson(doc, *res);
  req->send(res);
}

static String appHelloMessage()
{
  refreshAppRuntimeState();
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["type"] = "hello";
  doc["ts"] = g_appRuntime.time.localIso;
  JsonObject data = doc["data"].to<JsonObject>();
  data["deviceName"] = g_appRuntime.device.name;
  data["deviceUuid"] = wxv::cloud::deviceIdentity().uuid;
  data["discoveredName"] = wxv::cloud::deviceIdentity().name;
  data["firmwareVersion"] = String(__DATE__) + " " + String(__TIME__);
  data["protocolVersion"] = 1;
  return serializeJsonToReservedString(doc);
}

String buildAppHelloMessage()
{
  return appHelloMessage();
}

bool isLocalAppClientConnected()
{
  return g_activeAppWsClients > 0;
}

static void appRuntimeBroadcastTick()
{
  refreshAppRuntimeState();
  if (g_appWs.count() == 0)
  {
    return;
  }
  if (!g_appWs.availableForWriteAll())
  {
    return;
  }

  uint32_t nowMs = millis();
  if (g_appRuntime.weatherWsSig != g_lastWeatherWsSig &&
      static_cast<uint32_t>(nowMs - g_appRuntime.lastWeatherBroadcastMs) >= kAppWeatherBroadcastMinMs)
  {
    g_appWs.textAll(buildWeatherWsJson(g_appRuntime));
    g_lastWeatherWsSig = g_appRuntime.weatherWsSig;
    g_appRuntime.lastWeatherBroadcastMs = nowMs;
  }
  if (g_appRuntime.indoorWsSig != g_lastIndoorWsSig &&
      static_cast<uint32_t>(nowMs - g_appRuntime.lastIndoorBroadcastMs) >= kAppIndoorBroadcastMinMs)
  {
    g_appWs.textAll(buildIndoorWsJson(g_appRuntime));
    g_lastIndoorWsSig = g_appRuntime.indoorWsSig;
    g_appRuntime.lastIndoorBroadcastMs = nowMs;
  }
  if (g_appRuntime.deviceWsSig != g_lastDeviceWsSig &&
      static_cast<uint32_t>(nowMs - g_appRuntime.lastDeviceBroadcastMs) >= kAppDeviceBroadcastMinMs)
  {
    g_appWs.textAll(buildDeviceWsJson(g_appRuntime));
    g_lastDeviceWsSig = g_appRuntime.deviceWsSig;
    g_appRuntime.lastDeviceBroadcastMs = nowMs;
  }
  if (g_appRuntime.alertWsSig != g_lastAlertWsSig &&
      static_cast<uint32_t>(nowMs - g_appRuntime.lastAlertBroadcastMs) >= kAppAlertBroadcastMinMs)
  {
    g_appWs.textAll(buildAlertWsJson(g_appRuntime));
    g_lastAlertWsSig = g_appRuntime.alertWsSig;
    g_appRuntime.lastAlertBroadcastMs = nowMs;
  }
  if (g_appRuntime.lightningWsSig != g_lastLightningWsSig &&
      static_cast<uint32_t>(nowMs - g_appRuntime.lastLightningBroadcastMs) >= kAppLightningBroadcastMinMs)
  {
    g_appWs.textAll(buildLightningWsJson(g_appRuntime));
    g_lastLightningWsSig = g_appRuntime.lightningWsSig;
    g_appRuntime.lastLightningBroadcastMs = nowMs;
  }
}

static bool enqueueAppButton(const String &button)
{
  String value = button;
  value.trim();
  value.toLowerCase();
  if (value == "toggle_screen")
    return enqueueVirtualIRKey(IRCodes::WxKey::Screen);

  IRCodes::WxKey key = irKeyForButton(value);
  if (key == IRCodes::WxKey::Unknown)
    return false;
  return enqueueVirtualIRKey(key);
}

#if WEB_UI_MODE == WEB_UI_MINIMAL
static const char kMinimalBaseCss[] PROGMEM = R"rawliteral(
<style>
:root{color-scheme:dark;--bg:#0f1218;--card:#171c25;--line:#273246;--fg:#eef3fb;--muted:#9aabc3;--accent:#67d3ff;--warn:#ffcb6b;--danger:#ff7d7d;--ok:#79e28c}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:15px/1.45 Arial,sans-serif}main{max-width:860px;margin:0 auto;padding:20px 14px 40px;display:grid;gap:14px}a{color:var(--accent)}header{padding:18px 14px 0;max-width:860px;margin:0 auto}header h1{margin:0;font-size:24px}header p{margin:6px 0 0;color:var(--muted)}nav{display:flex;flex-wrap:wrap;gap:10px;margin-top:14px}.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:10px 14px}.kv{display:grid;gap:3px}.kv b{font-size:12px;text-transform:uppercase;letter-spacing:.05em;color:var(--muted)}.actions{display:flex;flex-wrap:wrap;gap:10px;margin-top:14px}.btn{display:inline-flex;align-items:center;justify-content:center;min-height:40px;padding:8px 14px;border-radius:10px;border:1px solid #3a4c68;background:#182232;color:var(--fg);text-decoration:none;cursor:pointer}.btn.primary{background:var(--accent);border-color:var(--accent);color:#071019}.btn.warn{background:var(--warn);border-color:var(--warn);color:#211500}.btn.danger{background:#3a1b1d;border-color:#7d3538;color:#ffd9d9}.btn:disabled{opacity:.55;cursor:default}.row{display:grid;gap:8px;margin-top:12px}label{font-size:13px;color:var(--muted)}input{width:100%;min-height:40px;padding:9px 11px;border-radius:10px;border:1px solid #33425b;background:#0f151e;color:var(--fg)}.msg{min-height:1.2em;color:var(--muted)}.msg.ok{color:var(--ok)}.msg.err{color:var(--danger)}ul{list-style:none;padding:0;margin:0;display:grid;gap:8px}.net{display:flex;justify-content:space-between;gap:12px;align-items:center;padding:10px;border:1px solid var(--line);border-radius:12px;background:#121824}.meta{font-size:12px;color:var(--muted)}pre{margin:0;padding:12px;border-radius:12px;background:#0d1219;border:1px solid var(--line);overflow:auto;white-space:pre-wrap;word-break:break-word}.tiny{font-size:12px;color:var(--muted)}
</style>
)rawliteral";

static void sendMinimalPage(AsyncWebServerRequest *req, const char *head, const char *body)
{
  AsyncResponseStream *res = req->beginResponseStream("text/html; charset=utf-8");
  res->addHeader("Cache-Control", "no-store, max-age=0");
  res->print(FPSTR(head));
  res->print(FPSTR(kMinimalBaseCss));
  res->print(FPSTR(body));
  req->send(res);
}

static const char kMinimalHomePage[] PROGMEM = R"rawliteral(
<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>WxVision Recovery</title>
)rawliteral"
R"rawliteral()rawliteral";

static const char kMinimalHomePage2[] PROGMEM = R"rawliteral(
</head><body><header><h1>WxVision Recovery</h1><p>Minimal admin interface. The app runtime API remains the primary interface.</p><nav><a class="btn primary" href="/">Home</a><a class="btn" href="/network">Network</a><a class="btn" href="/storage">Storage</a><a class="btn" href="/ota">OTA Update</a><a class="btn" href="/diagnostics">Diagnostics</a></nav></header><main><section class="card"><div class="grid"><div class="kv"><b>Device</b><span id="deviceName">--</span></div><div class="kv"><b>IP</b><span id="ip">--</span></div><div class="kv"><b>Wi-Fi SSID</b><span id="ssid">--</span></div><div class="kv"><b>RSSI</b><span id="rssi">--</span></div><div class="kv"><b>Uptime</b><span id="uptime">--</span></div><div class="kv"><b>Screen</b><span id="screen">--</span></div></div><div class="actions"><a class="btn" href="/network">Network</a><a class="btn" href="/storage">Storage</a><a class="btn" href="/ota">OTA Update</a><a class="btn" href="/diagnostics">Diagnostics</a><button class="btn warn" id="rebootBtn" type="button">Reboot</button><button class="btn" id="restoreBtn" type="button">Restore Defaults</button><button class="btn danger" id="factoryBtn" type="button">Factory Reset</button></div><p class="msg" id="msg"></p></section><section class="card"><div class="grid"><div class="kv"><b>App API</b><span id="appApi">Checking...</span></div><div class="kv"><b>App Device API</b><span id="deviceApi">Checking...</span></div><div class="kv"><b>WebSocket</b><span>/ws/app</span></div><div class="kv"><b>Diagnostics</b><span><a href="/status.json">status.json</a> | <a href="/trend.json?limit=60">trend.json</a></span></div></div></section></main><script>
function setText(id,v){var el=document.getElementById(id);if(el)el.textContent=(v===undefined||v===null||v==='')?'--':String(v);}
function setMsg(t,ok){var el=document.getElementById('msg');if(!el)return;el.textContent=t||'';el.className='msg'+(t?(' '+(ok?'ok':'err')):'');}
async function postAction(path,confirmText){if(confirmText&&!window.confirm(confirmText))return;setMsg('Working...',true);try{const res=await fetch(path,{method:'POST'});const data=await res.json().catch(()=>({}));if(!res.ok)throw new Error(data.error||data.message||'Request failed');setMsg(data.message||'Queued.',true);}catch(err){setMsg(err.message||'Request failed',false);}}
async function loadStatus(){try{const res=await fetch('/status.json',{cache:'no-store'});if(!res.ok)throw new Error('status unavailable');const data=await res.json();setText('deviceName',data.hostname||'WxVision');setText('ip',data.ip);setText('ssid',data.wifiSSID||data.wifiStatus);setText('rssi',(data.rssi===undefined||data.rssi===null)?'--':data.rssi+' dBm');setText('uptime',data.uptime);setText('screen',data.screenLabel||data.screen);}catch(err){setMsg(err.message||'Unable to load status',false);}}
async function checkApi(path,id){try{const res=await fetch(path,{cache:'no-store'});document.getElementById(id).textContent=res.ok?'OK':'HTTP '+res.status;}catch(err){document.getElementById(id).textContent='Unavailable';}}
document.getElementById('rebootBtn').addEventListener('click',function(){postAction('/action/reboot','Reboot the device now?');});
document.getElementById('restoreBtn').addEventListener('click',function(){postAction('/action/quick-restore','Restore defaults but keep Wi-Fi credentials and logs?');});
document.getElementById('factoryBtn').addEventListener('click',function(){postAction('/action/factory-reset','Factory reset will erase Wi-Fi credentials and logs. Continue?');});
loadStatus();checkApi('/api/app/state','appApi');checkApi('/api/app/device','deviceApi');setInterval(loadStatus,10000);
</script></body></html>
)rawliteral";

static const char kMinimalNetworkPage[] PROGMEM = R"rawliteral(
<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>WxVision Network</title>
)rawliteral";

static const char kMinimalNetworkPage2[] PROGMEM = R"rawliteral(
</head><body><header><h1>Network Recovery</h1><p>Reconnect the device without the full legacy web UI.</p><nav><a class="btn" href="/">Home</a><a class="btn primary" href="/network">Network</a><a class="btn" href="/storage">Storage</a><a class="btn" href="/ota">OTA Update</a><a class="btn" href="/diagnostics">Diagnostics</a></nav></header><main><section class="card"><div class="grid"><div class="kv"><b>Current SSID</b><span id="currentSsid">--</span></div><div class="kv"><b>Current IP</b><span id="currentIp">--</span></div><div class="kv"><b>AP Recovery</b><span id="apInfo">--</span></div></div><div class="row"><label for="ssid">Wi-Fi SSID</label><input id="ssid" autocomplete="username" spellcheck="false"></div><div class="row"><label for="password">Wi-Fi Password</label><input id="password" type="password" autocomplete="current-password"></div><div class="actions"><button class="btn primary" id="saveBtn" type="button">Save and Reconnect</button><button class="btn" id="scanBtn" type="button">Scan Networks</button><button class="btn" id="reconnectBtn" type="button">Reconnect Only</button></div><p class="msg" id="msg"></p></section><section class="card"><h2>Nearby Networks</h2><ul id="scanList"><li class="net"><span>No scan yet.</span></li></ul></section></main><script>
function setMsg(t,ok){var el=document.getElementById('msg');if(!el)return;el.textContent=t||'';el.className='msg'+(t?(' '+(ok?'ok':'err')):'');}
function text(v,fallback){return(v===undefined||v===null||v==='')?(fallback||'--'):String(v);}
function pickNetwork(ssid){document.getElementById('ssid').value=ssid||'';document.getElementById('password').focus();}
async function loadCurrent(){try{const [statusRes,deviceRes]=await Promise.all([fetch('/status.json',{cache:'no-store'}),fetch('/api/app/settings/device',{cache:'no-store'})]);const status=await statusRes.json();const device=await deviceRes.json().catch(()=>({}));document.getElementById('currentSsid').textContent=text(status.wifiSSID,status.wifiStatus);document.getElementById('currentIp').textContent=text(status.ip);document.getElementById('ssid').value=device.wifiSsid||status.wifiSSID||'';}catch(err){setMsg('Unable to load current network settings.',false);}}
async function reconnectOnly(){setMsg('Requesting Wi-Fi reconnect...',true);try{const res=await fetch('/api/app/action',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({action:'reconnect_wifi'})});const data=await res.json().catch(()=>({}));if(!res.ok||data.ok===false)throw new Error(data.error||'Reconnect failed');setMsg(data.queued?'Reconnect queued.':'Reconnect request sent.',true);}catch(err){setMsg(err.message||'Reconnect failed',false);}}
async function saveAndReconnect(){var ssid=document.getElementById('ssid').value.trim();var password=document.getElementById('password').value;if(!ssid){setMsg('SSID is required.',false);return;}setMsg('Saving Wi-Fi settings...',true);var payload={wifiSsid:ssid};if(password)payload.wifiPassword=password;try{const saveRes=await fetch('/api/app/settings/device',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(payload)});const saveData=await saveRes.json().catch(()=>({}));if(!saveRes.ok||saveData.ok===false)throw new Error('Save failed');await reconnectOnly();}catch(err){setMsg(err.message||'Save failed',false);}}
async function scanNetworks(){setMsg('Scanning for Wi-Fi networks...',true);var list=document.getElementById('scanList');list.innerHTML='<li class=\"net\"><span>Scanning...</span></li>';try{const res=await fetch('/wifi/scan',{cache:'no-store'});const data=await res.json();document.getElementById('apInfo').textContent=data.apActive?(text(data.apSSID)+' @ '+text(data.apIP)):'Inactive';if(!data.networks||!data.networks.length){list.innerHTML='<li class=\"net\"><span>No networks found.</span></li>';setMsg('Scan complete.',true);return;}list.innerHTML='';data.networks.forEach(function(net){var li=document.createElement('li');li.className='net';var secure=net.secure?'Secure':'Open';li.innerHTML='<div><div>'+text(net.ssid)+'</div><div class=\"meta\">'+secure+' | '+text(net.rssi)+' dBm | Ch '+text(net.channel)+'</div></div><button class=\"btn\" type=\"button\">Use</button>';li.querySelector('button').addEventListener('click',function(){pickNetwork(net.ssid);});list.appendChild(li);});setMsg('Scan complete.',true);}catch(err){list.innerHTML='<li class=\"net\"><span>Scan failed.</span></li>';setMsg(err.message||'Scan failed',false);}}
document.getElementById('saveBtn').addEventListener('click',saveAndReconnect);document.getElementById('scanBtn').addEventListener('click',scanNetworks);document.getElementById('reconnectBtn').addEventListener('click',reconnectOnly);loadCurrent();fetch('/wifi/scan',{cache:'no-store'}).then(function(r){return r.json();}).then(function(data){document.getElementById('apInfo').textContent=data.apActive?(text(data.apSSID)+' @ '+text(data.apIP)):'Inactive';}).catch(function(){});
</script></body></html>
)rawliteral";

static const char kMinimalDiagnosticsPage[] PROGMEM = R"rawliteral(
<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>WxVision Diagnostics</title>
)rawliteral";

static const char kMinimalDiagnosticsPage2[] PROGMEM = R"rawliteral(
</head><body><header><h1>Diagnostics</h1><p>Lightweight device info and app API health.</p><nav><a class="btn" href="/">Home</a><a class="btn" href="/network">Network</a><a class="btn" href="/storage">Storage</a><a class="btn" href="/ota">OTA Update</a><a class="btn primary" href="/diagnostics">Diagnostics</a></nav></header><main><section class="card"><div class="grid"><div class="kv"><b>Status JSON</b><span id="statusCheck">Checking...</span></div><div class="kv"><b>App State API</b><span id="stateCheck">Checking...</span></div><div class="kv"><b>App Device API</b><span id="deviceCheck">Checking...</span></div><div class="kv"><b>Trend Log</b><span><a href="/trend.json?limit=60">Open trend.json</a></span></div></div></section><section class="card"><h2>Device Snapshot</h2><pre id="statusDump">Loading...</pre></section><section class="card"><h2>App Snapshot</h2><pre id="appDump">Loading...</pre></section></main><script>
async function loadJson(path,target,statusId){try{const res=await fetch(path,{cache:'no-store'});document.getElementById(statusId).textContent=res.ok?'OK':'HTTP '+res.status;const data=await res.json().catch(()=>({error:'invalid json'}));document.getElementById(target).textContent=JSON.stringify(data,null,2);}catch(err){document.getElementById(statusId).textContent='Unavailable';document.getElementById(target).textContent=String(err&&err.message||err);}}
loadJson('/status.json','statusDump','statusCheck');loadJson('/api/app/state','appDump','stateCheck');fetch('/api/app/device',{cache:'no-store'}).then(function(res){document.getElementById('deviceCheck').textContent=res.ok?'OK':'HTTP '+res.status;}).catch(function(){document.getElementById('deviceCheck').textContent='Unavailable';});
</script></body></html>
)rawliteral";

static const char kMinimalOtaPage[] PROGMEM = R"rawliteral(
<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>WxVision OTA Update</title>
)rawliteral";

static const char kMinimalOtaPage2[] PROGMEM = R"rawliteral(
</head><body><header><h1>OTA Update</h1><p>Upload a firmware <code>.bin</code>. The device will reboot after a successful update.</p><nav><a class="btn" href="/">Home</a><a class="btn" href="/network">Network</a><a class="btn" href="/storage">Storage</a><a class="btn primary" href="/ota">OTA Update</a><a class="btn" href="/diagnostics">Diagnostics</a></nav></header><main><section class="card"><div class="row"><label for="firmware">Firmware File</label><input id="firmware" type="file" accept=".bin,application/octet-stream"></div><div class="actions"><button class="btn primary" id="uploadBtn" type="button">Upload Update</button></div><div class="row"><div id="progressWrap" style="display:none;width:100%;margin-top:12px"><div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:6px"><label style="margin:0">Upload Progress</label><span id="progressText">0%</span></div><div style="width:100%;height:12px;background:#1f2937;border-radius:999px;overflow:hidden;border:1px solid #374151"><div id="progressBar" style="width:0%;height:100%;background:linear-gradient(90deg,#22c55e,#06b6d4)"></div></div></div></div><p class="msg" id="msg"></p><div class="tiny">Expected file: <code>.pio/build/esp32dev/firmware.bin</code></div></section></main><script>
function setMsg(t,ok){var el=document.getElementById('msg');if(!el)return;el.textContent=t||'';el.className='msg'+(t?(' '+(ok?'ok':'err')):'');}
function setProgress(pct){var wrap=document.getElementById('progressWrap');var bar=document.getElementById('progressBar');var text=document.getElementById('progressText');if(!wrap||!bar||!text)return;var safe=Math.max(0,Math.min(100,Math.round(pct||0)));wrap.style.display='block';bar.style.width=safe+'%';text.textContent=safe+'%';}
function resetProgress(){var wrap=document.getElementById('progressWrap');if(wrap)wrap.style.display='none';setProgress(0);}
function pollForReturn(attempt){if(attempt>40){setMsg('Device did not come back. Power-cycle if needed.',false);document.getElementById('uploadBtn').disabled=false;return;}setTimeout(function(){fetch('/status.json',{cache:'no-store'}).then(function(res){if(!res.ok)throw new Error('offline');return res.json();}).then(function(){setMsg('Upgrade complete. New firmware is running.',true);}).catch(function(){pollForReturn(attempt+1);});},1000);}
document.getElementById('uploadBtn').addEventListener('click',function(){var input=document.getElementById('firmware');if(!input.files||!input.files.length){setMsg('Choose a firmware .bin file first.',false);return;}var file=input.files[0];var btn=this;var uploaded=false;btn.disabled=true;resetProgress();setProgress(0);setMsg('Uploading firmware...',true);var xhr=new XMLHttpRequest();xhr.open('POST','/update',true);xhr.upload.onprogress=function(event){if(!event.lengthComputable)return;setProgress((event.loaded/event.total)*100);};xhr.upload.onload=function(){uploaded=true;setProgress(100);setMsg('Upload sent. Waiting for device...',true);};xhr.onreadystatechange=function(){if(xhr.readyState!==4)return;if(xhr.status>=200&&xhr.status<300){setProgress(100);setMsg('Upload complete. Device will reboot shortly...',true);pollForReturn(0);}else if(uploaded&&xhr.status===0){setMsg('Upload sent. Device is rebooting...',true);setProgress(100);pollForReturn(0);}else{setMsg('OTA failed: '+(xhr.responseText||xhr.statusText||xhr.status),false);btn.disabled=false;}};xhr.onerror=function(){if(uploaded){setMsg('Upload sent. Device is rebooting...',true);setProgress(100);pollForReturn(0);}else{setMsg('OTA failed: network error',false);btn.disabled=false;}};var form=new FormData();form.append('firmware',file,file.name);xhr.send(form);});
</script></body></html>
)rawliteral";

static const char kMinimalStoragePage[] PROGMEM = R"rawliteral(
<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>WxVision Storage</title>
)rawliteral";

static const char kMinimalStoragePage2[] PROGMEM = R"rawliteral(
</head><body><header><h1>microSD Storage</h1><p>Browse, upload, create folders, download, play, and delete files on the device SD card.</p><nav><a class="btn" href="/">Home</a><a class="btn" href="/network">Network</a><a class="btn primary" href="/storage">Storage</a><a class="btn" href="/ota">OTA Update</a><a class="btn" href="/diagnostics">Diagnostics</a></nav></header><main><section class="card"><div class="grid"><div class="kv"><b>Card</b><span id="cardInfo">--</span></div><div class="kv"><b>Space</b><span id="spaceInfo">--</span></div><div class="kv"><b>Status</b><span id="mountInfo">--</span></div></div><p class="msg" id="msg"></p></section><section class="card"><div style="display:flex;justify-content:space-between;align-items:flex-start;gap:12px;flex-wrap:wrap"><div><h2 style="margin:0 0 6px">Directory Listing</h2><div class="tiny" id="listSummary">Loading...</div></div><div class="actions" style="margin-top:0"><button class="btn" id="upBtn" type="button">Up</button><button class="btn" id="refreshBtn" type="button">Refresh</button></div></div><div class="row"><label>Current Path</label><div><div id="crumbs" style="display:flex;gap:8px;flex-wrap:wrap;margin-bottom:8px"></div><div id="currentPath">/</div></div></div><div class="row"><label for="folderName">New Folder</label><div style="display:flex;gap:10px;align-items:center;flex-wrap:wrap"><input id="folderName" type="text" placeholder="folder name" style="flex:1 1 220px"><button class="btn" id="mkdirBtn" type="button">Create</button></div></div><div class="row"><label for="uploadFiles">Upload Files</label><div><input id="uploadFiles" type="file" multiple><div class="tiny" id="selectedFiles" style="margin-top:6px">No files selected.</div><div class="actions"><button class="btn primary" id="uploadBtn" type="button">Upload Selected</button></div><div id="progressWrap" style="display:none;width:100%;margin-top:12px"><div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:6px"><label style="margin:0">Upload Progress</label><span id="progressText">0%</span></div><div style="width:100%;height:12px;background:#1f2937;border-radius:999px;overflow:hidden;border:1px solid #374151"><div id="progressBar" style="width:0%;height:100%;background:linear-gradient(90deg,#22c55e,#06b6d4)"></div></div></div></div></div></div><ul id="entryList"><li class="net"><span>Loading...</span></li></ul></section><section class="card" id="playerCard" style="display:none;"><h2>Audio Player</h2><div class="tiny" id="playerFile">No file selected.</div><div class="row"><audio id="audioPlayer" controls preload="none" style="width:100%;"></audio></div></section></main><script>
var currentPath='/';
var playingPath='';
function setMsg(t,ok){var el=document.getElementById('msg');if(!el)return;el.textContent=t||'';el.className='msg'+(t?(' '+(ok?'ok':'err')):'');}
function text(v){return(v===undefined||v===null||v==='')?'--':String(v);}
function formatBytes(v){var n=Number(v);if(!isFinite(n)||n<0)return'--';var u=['B','KB','MB','GB'];var i=0;while(n>=1024&&i<u.length-1){n/=1024;i++;}var p=(i===0||n>=100)?0:(n>=10?1:2);return n.toFixed(p)+' '+u[i];}
function setProgress(pct){var wrap=document.getElementById('progressWrap');var bar=document.getElementById('progressBar');var textEl=document.getElementById('progressText');if(!wrap||!bar||!textEl)return;var safe=Math.max(0,Math.min(100,Math.round(pct||0)));wrap.style.display='block';bar.style.width=safe+'%';textEl.textContent=safe+'%';}
function resetProgress(){var wrap=document.getElementById('progressWrap');if(wrap)wrap.style.display='none';setProgress(0);}
function parentPath(path){if(!path||path==='/')return'/';var idx=path.lastIndexOf('/');return idx<=0?'/':path.slice(0,idx);}
function esc(value){return String(value).replace(/[&<>"]/g,function(ch){return({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'})[ch];});}
function updateSelectedFiles(){var input=document.getElementById('uploadFiles');var el=document.getElementById('selectedFiles');if(!input||!el||!input.files)return;if(input.files.length===0){el.textContent='No files selected.';return;}if(input.files.length===1){el.textContent=input.files[0].name;return;}el.textContent=input.files.length+' files selected';}
function renderCrumbs(path){var wrap=document.getElementById('crumbs');if(!wrap)return;wrap.innerHTML='';var mk=function(label,target,current){var b=document.createElement('button');b.type='button';b.className='btn';b.textContent=label;if(current){b.style.background='#67d3ff';b.style.color='#071019';b.style.borderColor='#67d3ff';}b.addEventListener('click',function(){loadDirectory(target);});wrap.appendChild(b);};mk('Root','/',path==='/');if(!path||path==='/')return;var parts=path.split('/').filter(Boolean);var built='';parts.forEach(function(part,idx){built+='/'+part;mk(part,built,idx===parts.length-1);});}
function isPlayable(entry){if(!entry||entry.isDir)return false;var name=String(entry.name||'').toLowerCase();return name.endsWith('.mp3')||name.endsWith('.wav')||name.endsWith('.ogg')||name.endsWith('.m4a')||name.endsWith('.aac');}
function fileUrl(path){return'/api/app/storage/file?path='+encodeURIComponent(path||'');}
function updatePlayButtons(){document.querySelectorAll('[data-play-path]').forEach(function(btn){var active=playingPath&&btn.getAttribute('data-play-path')===playingPath;btn.textContent=active?'Playing':'Play';if(active){btn.style.background='#67d3ff';btn.style.color='#071019';btn.style.borderColor='#67d3ff';}else{btn.style.background='';btn.style.color='';btn.style.borderColor='';}});}
function playEntry(entry){if(!isPlayable(entry))return;var card=document.getElementById('playerCard');var player=document.getElementById('audioPlayer');var label=document.getElementById('playerFile');if(!card||!player||!label)return;card.style.display='';label.textContent=entry.name||entry.path||'Audio';if(playingPath===entry.path){if(!player.paused){player.pause();updatePlayButtons();return;}player.play().then(updatePlayButtons).catch(function(){setMsg('Playback failed',false);});return;}playingPath=entry.path||'';player.src=fileUrl(entry.path);player.play().then(updatePlayButtons).catch(function(){setMsg('Playback failed',false);playingPath='';updatePlayButtons();});updatePlayButtons();}
function renderEntries(entries){var list=document.getElementById('entryList');if(!list)return;list.innerHTML='';entries=(entries||[]).slice().sort(function(a,b){if(!!a.isDir!==!!b.isDir)return a.isDir?-1:1;return String(a.name||'').localeCompare(String(b.name||''));});var folders=0,files=0;if(!entries.length){list.innerHTML='<li class=\"net\"><span>Directory is empty.</span></li>';document.getElementById('listSummary').textContent='0 items';return;}entries.forEach(function(entry){if(entry.isDir)folders++;else files++;var li=document.createElement('li');li.className='net';var left=document.createElement('div');left.innerHTML='<div>'+esc(entry.name||'--')+'</div><div class=\"meta\">'+(entry.isDir?'Folder':formatBytes(entry.size))+' | '+esc(entry.path||'--')+'</div>';var actions=document.createElement('div');actions.style.display='flex';actions.style.gap='8px';actions.style.flexWrap='wrap';if(entry.isDir){var openBtn=document.createElement('button');openBtn.className='btn';openBtn.type='button';openBtn.textContent='Open';openBtn.addEventListener('click',function(){loadDirectory(entry.path);});actions.appendChild(openBtn);}else{var down=document.createElement('a');down.className='btn';down.href=fileUrl(entry.path)+'&download=1';down.textContent='Download';actions.appendChild(down);if(isPlayable(entry)){var playBtn=document.createElement('button');playBtn.className='btn';playBtn.type='button';playBtn.setAttribute('data-play-path',entry.path||'');playBtn.textContent='Play';playBtn.addEventListener('click',function(){playEntry(entry);});actions.appendChild(playBtn);}}var del=document.createElement('button');del.className='btn danger';del.type='button';del.textContent='Delete';del.addEventListener('click',function(){deleteEntry(entry);});actions.appendChild(del);li.appendChild(left);li.appendChild(actions);list.appendChild(li);});document.getElementById('listSummary').textContent=entries.length+' items | '+folders+' folders | '+files+' files';updatePlayButtons();}
async function loadDirectory(path){var target=path||currentPath||'/';try{const res=await fetch('/api/app/storage/list?path='+encodeURIComponent(target),{cache:'no-store'});const data=await res.json().catch(()=>({}));if(!res.ok||data.ok===false)throw new Error(data.error||'Load failed');currentPath=data.path||'/';document.getElementById('currentPath').textContent=currentPath;document.getElementById('cardInfo').textContent=text(data.cardType);document.getElementById('spaceInfo').textContent=formatBytes(data.usedBytes)+' used / '+formatBytes(data.totalBytes);document.getElementById('mountInfo').textContent=data.mounted?'Mounted':'Unavailable';renderEntries(data.entries||[]);setMsg('',true);}catch(err){renderEntries([]);setMsg(err.message||'Load failed',false);}}
async function deleteEntry(entry){if(!entry||!entry.path)return;if(!window.confirm('Delete '+(entry.isDir?'folder':'file')+' '+entry.path+'?'))return;try{const res=await fetch('/api/app/storage/delete?path='+encodeURIComponent(entry.path)+'&recursive=1',{method:'POST'});const data=await res.json().catch(()=>({}));if(!res.ok||data.ok===false)throw new Error(data.error||'Delete failed');setMsg(data.message||'Deleted.',true);loadDirectory(currentPath);}catch(err){setMsg(err.message||'Delete failed',false);}}
async function createFolder(){var name=document.getElementById('folderName').value.trim();if(!name){setMsg('Folder name required.',false);return;}var path=(currentPath==='/'?'/'+name:currentPath+'/'+name);try{const res=await fetch('/api/app/storage/mkdir?path='+encodeURIComponent(path),{method:'POST'});const data=await res.json().catch(()=>({}));if(!res.ok||data.ok===false)throw new Error(data.error||'Create failed');document.getElementById('folderName').value='';setMsg(data.message||'Folder created.',true);loadDirectory(currentPath);}catch(err){setMsg(err.message||'Create failed',false);}}
function uploadOne(file){return new Promise(function(resolve,reject){var xhr=new XMLHttpRequest();xhr.open('POST','/api/app/storage/upload?dir='+encodeURIComponent(currentPath),true);xhr.upload.onprogress=function(ev){if(ev.lengthComputable)setProgress((ev.loaded/ev.total)*100);};xhr.onload=function(){var data={};try{data=JSON.parse(xhr.responseText||'{}');}catch(e){}if(xhr.status>=200&&xhr.status<300&&(data.ok!==false)){resolve(data);}else{reject(new Error(data.error||xhr.responseText||('HTTP '+xhr.status)));}};xhr.onerror=function(){reject(new Error('Upload failed'));};var form=new FormData();form.append('file',file,file.name);xhr.send(form);});}
async function uploadFiles(){var input=document.getElementById('uploadFiles');if(!input.files||!input.files.length){setMsg('Choose one or more files first.',false);return;}var btn=document.getElementById('uploadBtn');var uploadSucceeded=false;btn.disabled=true;resetProgress();try{for(var i=0;i<input.files.length;i++){setMsg('Uploading '+input.files[i].name+' ('+(i+1)+'/'+input.files.length+')...',true);await uploadOne(input.files[i]);}setProgress(100);setMsg('Upload complete.',true);input.value='';updateSelectedFiles();uploadSucceeded=true;loadDirectory(currentPath);}catch(err){setMsg(err.message||'Upload failed',false);}finally{btn.disabled=false;if(!uploadSucceeded)setTimeout(resetProgress,600);}}
document.getElementById('upBtn').addEventListener('click',function(){loadDirectory(parentPath(currentPath));});
document.getElementById('refreshBtn').addEventListener('click',function(){loadDirectory(currentPath);});
document.getElementById('mkdirBtn').addEventListener('click',createFolder);
document.getElementById('uploadBtn').addEventListener('click',uploadFiles);
document.getElementById('uploadFiles').addEventListener('change',updateSelectedFiles);
document.getElementById('audioPlayer').addEventListener('ended',function(){playingPath='';updatePlayButtons();});
document.getElementById('audioPlayer').addEventListener('pause',function(){updatePlayButtons();});
document.getElementById('audioPlayer').addEventListener('play',function(){updatePlayButtons();});
updateSelectedFiles();
loadDirectory('/');
</script></body></html>
)rawliteral";
#endif
} // namespace

// --- UnitPrefs helpers ---
static void unitsToJson(JsonObject obj)
{
  obj["temp"] = static_cast<uint8_t>(units.temp);
  obj["wind"] = static_cast<uint8_t>(units.wind);
  obj["press"] = static_cast<uint8_t>(units.press);
  obj["precip"] = static_cast<uint8_t>(units.precip);
  obj["distance"] = static_cast<uint8_t>(units.distance);
  obj["clock24h"] = units.clock24h;
}
static void applyLegacyUnitsInt(int legacy)
{
  if (legacy == 0)
  {
    units.temp = TempUnit::F;
    units.wind = WindUnit::MPH;
    units.press = PressUnit::INHG;
    units.precip = PrecipUnit::INCH;
    units.distance = DistanceUnit::MILE;
  }
  else
  {
    units.temp = TempUnit::C;
    units.wind = WindUnit::MPS;
    units.press = PressUnit::HPA;
    units.precip = PrecipUnit::MM;
    units.distance = DistanceUnit::KM;
  }
}
static void jsonToUnits(JsonVariantConst v)
{
  if (v.is<int>())
  {
    applyLegacyUnitsInt(v.as<int>());
    return;
  }
  if (!v.is<JsonObjectConst>())
    return;
  JsonObjectConst obj = v.as<JsonObjectConst>();
  if (!obj["temp"].isNull())
    units.temp = static_cast<TempUnit>(obj["temp"].as<uint8_t>());
  if (!obj["wind"].isNull())
    units.wind = static_cast<WindUnit>(obj["wind"].as<uint8_t>());
  if (!obj["press"].isNull())
    units.press = static_cast<PressUnit>(obj["press"].as<uint8_t>());
  if (!obj["precip"].isNull())
    units.precip = static_cast<PrecipUnit>(obj["precip"].as<uint8_t>());
  if (!obj["distance"].isNull())
    units.distance = static_cast<DistanceUnit>(obj["distance"].as<uint8_t>());
  if (!obj["clock24h"].isNull())
    units.clock24h = obj["clock24h"].as<bool>();
}

struct AppSettingsDirtyFlags
{
  bool device = false;
  bool unitPrefs = false;
  bool display = false;
  bool weather = false;
  bool calibration = false;
  bool alarms = false;
  bool noaa = false;
  bool dateTime = false;
  bool worldTime = false;
  bool mqtt = false;
  bool dataSourceChanged = false;
  int previousDataSource = DATA_SOURCE_NONE;
  int nextDataSource = DATA_SOURCE_NONE;
};

static constexpr size_t kAppSettingsSectionCount = 14;
static const char *const kAppSettingsSections[kAppSettingsSectionCount] = {
    "device", "units", "display", "wf-tempest", "forecast-ui", "calibration",
    "alarms", "noaa", "location", "datetime", "world-time", "sound", "mqtt", "cloud"};

struct AppSettingsSnapshot
{
  const char *section = nullptr;
  String payload;
};

static bool isKnownAppSettingsSection(const char *section);
static String buildAppSettingsJson(const char *section);
static AppSettingsSnapshot captureAppSettingsSnapshot(const char *section);
static bool broadcastChangedAppSettingsSections(const AppSettingsSnapshot *snapshots,
                                                size_t snapshotCount,
                                                bool collapseMultipleToAll);
static void persistAppSettingsChanges(const AppSettingsDirtyFlags &dirty);
static bool applyAppSettingsSection(const char *section, JsonVariantConst value, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty);

static const char *tempUnitName(TempUnit value)
{
  return (value == TempUnit::F) ? "F" : "C";
}

static const char *windUnitName(WindUnit value)
{
  switch (value)
  {
  case WindUnit::MPH:
    return "mph";
  case WindUnit::KTS:
    return "kts";
  case WindUnit::KPH:
    return "kph";
  default:
    return "mps";
  }
}

static const char *pressUnitName(PressUnit value)
{
  return (value == PressUnit::INHG) ? "inHg" : "hPa";
}

static const char *precipUnitName(PrecipUnit value)
{
  return (value == PrecipUnit::INCH) ? "in" : "mm";
}

static const char *distanceUnitName(DistanceUnit value)
{
  switch (value)
  {
  case DistanceUnit::M:
    return "m";
  case DistanceUnit::FEET:
    return "feet";
  case DistanceUnit::MILE:
    return "mile";
  default:
    return "km";
  }
}

static TempUnit tempUnitFromName(String value, bool &ok)
{
  value.trim();
  value.toUpperCase();
  if (value == "F")
  {
    ok = true;
    return TempUnit::F;
  }
  if (value == "C")
  {
    ok = true;
    return TempUnit::C;
  }
  ok = false;
  return units.temp;
}

static WindUnit windUnitFromName(String value, bool &ok)
{
  value.trim();
  value.toLowerCase();
  if (value == "mph")
  {
    ok = true;
    return WindUnit::MPH;
  }
  if (value == "kts" || value == "kt")
  {
    ok = true;
    return WindUnit::KTS;
  }
  if (value == "kph" || value == "km/h")
  {
    ok = true;
    return WindUnit::KPH;
  }
  if (value == "mps" || value == "m/s")
  {
    ok = true;
    return WindUnit::MPS;
  }
  ok = false;
  return units.wind;
}

static PressUnit pressUnitFromName(String value, bool &ok)
{
  value.trim();
  value.toLowerCase();
  if (value == "inhg")
  {
    ok = true;
    return PressUnit::INHG;
  }
  if (value == "hpa")
  {
    ok = true;
    return PressUnit::HPA;
  }
  ok = false;
  return units.press;
}

static PrecipUnit precipUnitFromName(String value, bool &ok)
{
  value.trim();
  value.toLowerCase();
  if (value == "in" || value == "inch" || value == "inches")
  {
    ok = true;
    return PrecipUnit::INCH;
  }
  if (value == "mm")
  {
    ok = true;
    return PrecipUnit::MM;
  }
  ok = false;
  return units.precip;
}

static DistanceUnit distanceUnitFromName(String value, bool &ok)
{
  value.trim();
  value.toLowerCase();
  if (value == "m" || value == "meter" || value == "meters")
  {
    ok = true;
    return DistanceUnit::M;
  }
  if (value == "km" || value == "kilometer" || value == "kilometers")
  {
    ok = true;
    return DistanceUnit::KM;
  }
  if (value == "feet" || value == "foot" || value == "ft")
  {
    ok = true;
    return DistanceUnit::FEET;
  }
  if (value == "mile" || value == "miles" || value == "mi")
  {
    ok = true;
    return DistanceUnit::MILE;
  }
  ok = false;
  return units.distance;
}

static const char *alarmRepeatName(AlarmRepeatMode mode)
{
  switch (mode)
  {
  case ALARM_REPEAT_DAILY:
    return "daily";
  case ALARM_REPEAT_WEEKLY:
    return "weekly";
  case ALARM_REPEAT_WEEKDAY:
    return "weekday";
  case ALARM_REPEAT_WEEKEND:
    return "weekend";
  default:
    return "none";
  }
}

static AlarmRepeatMode alarmRepeatModeFromValue(JsonVariantConst value, bool &ok)
{
  if (value.is<int>())
  {
    int raw = value.as<int>();
    if (raw >= ALARM_REPEAT_NONE && raw <= ALARM_REPEAT_WEEKEND)
    {
      ok = true;
      return static_cast<AlarmRepeatMode>(raw);
    }
    ok = false;
    return ALARM_REPEAT_NONE;
  }

  String text = value.as<String>();
  text.trim();
  text.toLowerCase();
  if (text == "daily")
  {
    ok = true;
    return ALARM_REPEAT_DAILY;
  }
  if (text == "weekly")
  {
    ok = true;
    return ALARM_REPEAT_WEEKLY;
  }
  if (text == "weekday" || text == "weekdays")
  {
    ok = true;
    return ALARM_REPEAT_WEEKDAY;
  }
  if (text == "weekend" || text == "weekends")
  {
    ok = true;
    return ALARM_REPEAT_WEEKEND;
  }
  if (text == "none" || text.length() == 0)
  {
    ok = true;
    return ALARM_REPEAT_NONE;
  }
  ok = false;
  return ALARM_REPEAT_NONE;
}

static void setFieldError(JsonObject fieldErrors, const char *field, const char *message)
{
  if (field && message && fieldErrors[field].isNull())
    fieldErrors[field] = message;
}

static void serializeAppDeviceSettings(JsonObject obj)
{
  obj["wifiSsid"] = wifiSSID;
  obj["wifiPassword"] = "";
  obj["wifiPasswordSet"] = !wifiPass.isEmpty();
  obj["dayFormat"] = dayFormat;
  obj["dataSource"] = dataSource;
  obj["dataSourceLabel"] = dataSourceLabel(dataSource);
  obj["autoRotate"] = autoRotate != 0;
  obj["rotateIntervalSec"] = autoRotateInterval;
  obj["manualScreen"] = manualScreenLabel(manualScreen);
  obj["deviceUuid"] = wxv::cloud::deviceIdentity().uuid;
  obj["deviceName"] = wxv::cloud::deviceIdentity().name;
  obj["cloudEnabled"] = cloudEnabled;
  obj["debugMemoryLogs"] = debugMemoryLogs;
}

static void serializeAppUnitsSettings(JsonObject obj)
{
  obj["temperature"] = tempUnitName(units.temp);
  obj["wind"] = windUnitName(units.wind);
  obj["pressure"] = pressUnitName(units.press);
  obj["rain"] = precipUnitName(units.precip);
  obj["distance"] = distanceUnitName(units.distance);
  obj["clock24h"] = units.clock24h;
}

static void serializeAppDisplaySettings(JsonObject obj)
{
  obj["theme"] = theme;
  obj["autoThemeMode"] = autoThemeAmbient ? 2 : (autoThemeSchedule ? 1 : 0);
  obj["autoThemeSchedule"] = autoThemeSchedule;
  obj["autoThemeAmbient"] = autoThemeAmbient;
  obj["themeLightThreshold"] = autoThemeLightThreshold;
  obj["dayThemeStartMinutes"] = dayThemeStartMinutes;
  obj["nightThemeStartMinutes"] = nightThemeStartMinutes;
  obj["brightness"] = brightness;
  obj["autoBrightness"] = autoBrightness;
  obj["scrollLevel"] = scrollLevel;
  obj["scrollSpeed"] = scrollSpeed;
  obj["verticalScrollLevel"] = verticalScrollLevel;
  obj["verticalScrollSpeed"] = verticalScrollSpeed;
  obj["customMessage"] = customMsg;
  obj["sceneClockEnabled"] = sceneClockEnabled;
  obj["systemBusyMessageEnabled"] = systemBusyMessageEnabled;
  obj["returnToDefaultSec"] = returnToDefaultSec;
  obj["splashDurationSec"] = splashDurationSec;
}

static void serializeAppWfTempestSettings(JsonObject obj)
{
  obj["dataSource"] = dataSource;
  obj["selected"] = (dataSource == DATA_SOURCE_WEATHERFLOW);
  obj["token"] = wfToken;
  obj["tokenSet"] = !wfToken.isEmpty();
  obj["stationId"] = wfStationId;
  obj["owmCity"] = owmCity;
  obj["owmCountryIndex"] = owmCountryIndex;
  obj["owmCountryCustom"] = owmCountryCustom;
  obj["owmApiKey"] = owmApiKey;
}

static void serializeAppForecastUiSettings(JsonObject obj)
{
  obj["linesPerDay"] = forecastLinesPerDay;
  obj["pauseMs"] = forecastPauseMs;
  obj["iconSize"] = forecastIconSize;
}

static void serializeAppCalibrationSettings(JsonObject obj)
{
  obj["tempOffset"] = serialized(String(dispTempOffset(tempOffset), 1));
  obj["humidityOffset"] = humOffset;
  obj["lightGain"] = lightGain;
  obj["co2Enabled"] = envAlertCo2Enabled;
  obj["co2Threshold"] = envAlertCo2Threshold;
  obj["tempEnabled"] = envAlertTempEnabled;
  obj["tempThreshold"] = serialized(String(dispTemp(envAlertTempThresholdC), 1));
  obj["humidityEnabled"] = envAlertHumidityEnabled;
  obj["humidityLowThreshold"] = envAlertHumidityLowThreshold;
  obj["humidityHighThreshold"] = envAlertHumidityHighThreshold;
}

static void serializeAppAlarmsSettings(JsonObject obj)
{
  JsonArray alarms = obj["items"].to<JsonArray>();
  for (int i = 0; i < 3; ++i)
  {
    JsonObject item = alarms.add<JsonObject>();
    item["index"] = i;
    item["enabled"] = alarmEnabled[i];
    item["hour"] = alarmHour[i];
    item["minute"] = alarmMinute[i];
    item["repeat"] = alarmRepeatName(alarmRepeatMode[i]);
    item["repeatCode"] = static_cast<uint8_t>(alarmRepeatMode[i]);
    item["weekDay"] = alarmWeeklyDay[i];
    item["oneShotPending"] = alarmOneShotPending[i];
  }
  obj["alarmSound"] = alarmSoundMode;
  obj["co2Enabled"] = envAlertCo2Enabled;
  obj["co2Threshold"] = envAlertCo2Threshold;
  obj["tempEnabled"] = envAlertTempEnabled;
  obj["tempThreshold"] = serialized(String(dispTemp(envAlertTempThresholdC), 1));
  obj["humidityEnabled"] = envAlertHumidityEnabled;
  obj["humidityLowThreshold"] = envAlertHumidityLowThreshold;
  obj["humidityHighThreshold"] = envAlertHumidityHighThreshold;
}

static void serializeAppNoaaSettings(JsonObject obj)
{
  obj["enabled"] = noaaAlertsEnabled;
  obj["lightningEnabled"] = g_appLightningEnabled;
  obj["source"] = static_cast<uint8_t>(noaaFetchSource);
  obj["latitude"] = serialized(String(noaaLatitude, 4));
  obj["longitude"] = serialized(String(noaaLongitude, 4));
}

static void serializeAppLocationSettings(JsonObject obj)
{
  obj["mode"] = static_cast<uint8_t>(deviceLocationMode);
  obj["country"] = deviceLocationCountry;
  obj["city"] = deviceLocationCity;
  obj["postalCode"] = deviceLocationPostalCode;
  obj["resolvedName"] = deviceLocationResolvedName;
  obj["parsedLocality"] = deviceLocationParsedLocality;
  obj["postalLabelLocality"] = deviceLocationPostalLabelLocality;
  obj["reverseLocality"] = deviceLocationReverseLocality;
  obj["resolverSource"] = deviceLocationResolverSource;
  obj["resolverStage"] = deviceLocationResolverStage;
  obj["resolverRawLabel"] = deviceLocationResolverRawLabel;
  obj["latitude"] = serialized(String(noaaLatitude, 4));
  obj["longitude"] = serialized(String(noaaLongitude, 4));
  obj["elevationM"] = serialized(String(deviceElevationM, 0));
}

static void serializeAppDateTimeSettings(JsonObject obj)
{
  obj["timezoneMode"] = tzAutoByLocation ? 0 : 1;
  obj["autoByLocation"] = tzAutoByLocation;
  obj["timezone"] = timezoneIsCustom() ? "" : currentTimezoneId();
  obj["tzOffset"] = tzOffset;
  obj["tzStandardOffset"] = tzStandardOffset;
  obj["autoDst"] = tzAutoDst;
  obj["dateFormat"] = dateFmt;
  obj["clock24h"] = units.clock24h;
  obj["ntpServer"] = ntpServerHost;
  obj["ntpPreset"] = ntpServerPreset;
}

static void serializeAppWorldTimeSettings(JsonObject obj)
{
  obj["autoCycle"] = worldTimeAutoCycleEnabled();
  JsonArray items = obj["items"].to<JsonArray>();
  for (size_t i = 0; i < worldTimeSelectionCount(); ++i)
  {
    int tzIndex = worldTimeSelectionAt(i);
    if (tzIndex < 0 || tzIndex >= static_cast<int>(timezoneCount()))
      continue;
    const TimezoneInfo &info = timezoneInfoAt(static_cast<size_t>(tzIndex));
    JsonObject item = items.add<JsonObject>();
    item["label"] = info.city;
    item["timezone"] = info.id;
    item["index"] = tzIndex;
  }

  JsonArray custom = obj["customCities"].to<JsonArray>();
  for (size_t i = 0; i < worldTimeCustomCityCount(); ++i)
  {
    WorldTimeCustomCity city;
    if (!worldTimeGetCustomCity(i, city))
      continue;
    JsonObject item = custom.add<JsonObject>();
    item["name"] = city.name;
    item["lat"] = city.lat;
    item["lon"] = city.lon;
    item["enabled"] = city.enabled;
    item["tzIndex"] = city.tzIndex;
    if (city.tzIndex >= 0 && city.tzIndex < static_cast<int>(timezoneCount()))
      item["timezone"] = timezoneInfoAt(static_cast<size_t>(city.tzIndex)).id;
  }
}

static void serializeAppSoundSettings(JsonObject obj)
{
  obj["enabled"] = speakerVolume > 0;
  obj["speakerVolume"] = speakerVolume;
  obj["notificationVolume"] = notificationVolume;
  obj["mp3Volume"] = mp3Volume;
  obj["alarmVolume"] = alarmVolume;
  obj["alarmSound"] = alarmSoundMode;
  obj["mp3Mode"] = mp3PlayMode;
}

static void serializeAppMqttSettings(JsonObject obj)
{
  obj["enabled"] = mqttEnabled;
  obj["host"] = mqttHost;
  obj["port"] = mqttPort;
  obj["username"] = mqttUser;
  obj["password"] = mqttPass;
  obj["deviceId"] = mqttDeviceId;
  obj["publishTemp"] = mqttPublishTemp;
  obj["publishHumidity"] = mqttPublishHumidity;
  obj["publishCO2"] = mqttPublishCO2;
  obj["publishPressure"] = mqttPublishPressure;
  obj["publishLight"] = mqttPublishLight;
}

static void serializeAppCloudSettings(JsonObject obj)
{
  const wxv::cloud::CloudRuntimeState &cloud = wxv::cloud::cloudState();
  obj["enabled"] = cloudEnabled;
  obj["apiBaseUrl"] = cloudApiBaseUrl;
  obj["relayUrl"] = cloudRelayUrl;
  obj["heartbeatIntervalMs"] = cloudHeartbeatIntervalMs;
  obj["reconnectInitialMs"] = cloudReconnectInitialMs;
  obj["reconnectMaxMs"] = cloudReconnectMaxMs;
  obj["registered"] = cloud.registered;
  obj["relayConnected"] = cloud.relayConnected;
  obj["relayAuthenticated"] = cloud.relayAuthenticated;
  obj["jobRunning"] = cloud.jobRunning;
  obj["identityReady"] = cloud.identityReady;
  obj["timeReady"] = cloud.timeReady;
  obj["lastRegisterMs"] = cloud.lastRegisterMs;
  obj["lastHeartbeatMs"] = cloud.lastHeartbeatMs;
  obj["nextRegisterAttemptMs"] = cloud.nextRegisterAttemptMs;
  obj["nextRelayAttemptMs"] = cloud.nextRelayAttemptMs;
  obj["registerBackoffMs"] = cloud.registerBackoffMs;
  obj["relayBackoffMs"] = cloud.relayBackoffMs;
  obj["heartbeatFailures"] = cloud.heartbeatFailures;
  obj["lastError"] = cloud.lastError;
  obj["lastRegisterStatusCode"] = cloud.lastRegisterStatusCode;
  obj["lastHeartbeatStatusCode"] = cloud.lastHeartbeatStatusCode;
  obj["lastRegisterDetail"] = cloud.lastRegisterDetail;
  obj["lastHeartbeatDetail"] = cloud.lastHeartbeatDetail;
}

static void serializeNamedAppSettingsSection(JsonObject obj, const char *section)
{
  if (strcmp(section, "device") == 0)
    serializeAppDeviceSettings(obj);
  else if (strcmp(section, "units") == 0)
    serializeAppUnitsSettings(obj);
  else if (strcmp(section, "display") == 0)
    serializeAppDisplaySettings(obj);
  else if (strcmp(section, "wf-tempest") == 0)
    serializeAppWfTempestSettings(obj);
  else if (strcmp(section, "forecast-ui") == 0)
    serializeAppForecastUiSettings(obj);
  else if (strcmp(section, "calibration") == 0)
    serializeAppCalibrationSettings(obj);
  else if (strcmp(section, "alarms") == 0)
    serializeAppAlarmsSettings(obj);
  else if (strcmp(section, "noaa") == 0)
    serializeAppNoaaSettings(obj);
  else if (strcmp(section, "location") == 0)
    serializeAppLocationSettings(obj);
  else if (strcmp(section, "datetime") == 0)
    serializeAppDateTimeSettings(obj);
  else if (strcmp(section, "world-time") == 0)
    serializeAppWorldTimeSettings(obj);
  else if (strcmp(section, "sound") == 0)
    serializeAppSoundSettings(obj);
  else if (strcmp(section, "mqtt") == 0)
    serializeAppMqttSettings(obj);
  else if (strcmp(section, "cloud") == 0)
    serializeAppCloudSettings(obj);
}

static void serializeAppSettingsSection(JsonObject root, const char *section)
{
  JsonObject obj = root[section].to<JsonObject>();
  serializeNamedAppSettingsSection(obj, section);
}

static bool isKnownAppSettingsSection(const char *section)
{
  for (const char *name : kAppSettingsSections)
  {
    if (strcmp(name, section) == 0)
      return true;
  }
  return false;
}

static String buildAppSettingsJson(const char *section)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  if (section && *section)
  {
    if (strcmp(section, "device") == 0)
      serializeAppDeviceSettings(doc.to<JsonObject>());
    else if (strcmp(section, "units") == 0)
      serializeAppUnitsSettings(doc.to<JsonObject>());
    else if (strcmp(section, "display") == 0)
      serializeAppDisplaySettings(doc.to<JsonObject>());
    else if (strcmp(section, "wf-tempest") == 0)
      serializeAppWfTempestSettings(doc.to<JsonObject>());
    else if (strcmp(section, "forecast-ui") == 0)
      serializeAppForecastUiSettings(doc.to<JsonObject>());
    else if (strcmp(section, "calibration") == 0)
      serializeAppCalibrationSettings(doc.to<JsonObject>());
    else if (strcmp(section, "alarms") == 0)
      serializeAppAlarmsSettings(doc.to<JsonObject>());
    else if (strcmp(section, "noaa") == 0)
      serializeAppNoaaSettings(doc.to<JsonObject>());
    else if (strcmp(section, "location") == 0)
      serializeAppLocationSettings(doc.to<JsonObject>());
    else if (strcmp(section, "datetime") == 0)
      serializeAppDateTimeSettings(doc.to<JsonObject>());
    else if (strcmp(section, "world-time") == 0)
      serializeAppWorldTimeSettings(doc.to<JsonObject>());
    else if (strcmp(section, "sound") == 0)
      serializeAppSoundSettings(doc.to<JsonObject>());
    else if (strcmp(section, "mqtt") == 0)
      serializeAppMqttSettings(doc.to<JsonObject>());
    else if (strcmp(section, "cloud") == 0)
      serializeAppCloudSettings(doc.to<JsonObject>());
  }
  else
  {
    for (const char *name : kAppSettingsSections)
      serializeAppSettingsSection(doc.to<JsonObject>(), name);
  }

  return serializeJsonToReservedString(doc);
}

static void populateAppSettingsJson(JsonDocument &doc, const char *section)
{
  if (section && *section)
  {
    if (strcmp(section, "device") == 0)
      serializeAppDeviceSettings(doc.to<JsonObject>());
    else if (strcmp(section, "units") == 0)
      serializeAppUnitsSettings(doc.to<JsonObject>());
    else if (strcmp(section, "display") == 0)
      serializeAppDisplaySettings(doc.to<JsonObject>());
    else if (strcmp(section, "wf-tempest") == 0)
      serializeAppWfTempestSettings(doc.to<JsonObject>());
    else if (strcmp(section, "forecast-ui") == 0)
      serializeAppForecastUiSettings(doc.to<JsonObject>());
    else if (strcmp(section, "calibration") == 0)
      serializeAppCalibrationSettings(doc.to<JsonObject>());
    else if (strcmp(section, "alarms") == 0)
      serializeAppAlarmsSettings(doc.to<JsonObject>());
    else if (strcmp(section, "noaa") == 0)
      serializeAppNoaaSettings(doc.to<JsonObject>());
    else if (strcmp(section, "location") == 0)
      serializeAppLocationSettings(doc.to<JsonObject>());
    else if (strcmp(section, "datetime") == 0)
      serializeAppDateTimeSettings(doc.to<JsonObject>());
    else if (strcmp(section, "world-time") == 0)
      serializeAppWorldTimeSettings(doc.to<JsonObject>());
    else if (strcmp(section, "sound") == 0)
      serializeAppSoundSettings(doc.to<JsonObject>());
    else if (strcmp(section, "mqtt") == 0)
      serializeAppMqttSettings(doc.to<JsonObject>());
    else if (strcmp(section, "cloud") == 0)
      serializeAppCloudSettings(doc.to<JsonObject>());
  }
  else
  {
    for (const char *name : kAppSettingsSections)
      serializeAppSettingsSection(doc.to<JsonObject>(), name);
  }
}

static void sendAppValidationError(AsyncWebServerRequest *req, JsonObject fieldErrors)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["ok"] = false;
  doc["error"] = "validation_failed";
  JsonObject out = doc["fieldErrors"].to<JsonObject>();
  for (JsonPair pair : fieldErrors)
    out[pair.key().c_str()] = pair.value().as<const char *>();

  req->send(400, "application/json", serializeJsonToReservedString(doc));
}

void broadcastAppSettingsUpdate(const char *section)
{
  if (g_appWs.count() == 0)
    return;

  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["type"] = "settings_update";
  doc["ts"] = formatCurrentIsoLocalTime();
  JsonObject data = doc["data"].to<JsonObject>();
  data["section"] = section;
  g_appWs.textAll(serializeJsonToReservedString(doc));
}

static AppSettingsSnapshot captureAppSettingsSnapshot(const char *section)
{
  AppSettingsSnapshot snapshot;
  snapshot.section = section;
  snapshot.payload = buildAppSettingsJson(section);
  return snapshot;
}

static size_t collectChangedAppSettingsSections(const AppSettingsSnapshot *snapshots,
                                                size_t snapshotCount,
                                                const char **changedSections,
                                                size_t changedCapacity)
{
  size_t changedCount = 0;
  for (size_t i = 0; i < snapshotCount; ++i)
  {
    if (!snapshots[i].section || changedCount >= changedCapacity)
      break;

    if (buildAppSettingsJson(snapshots[i].section) != snapshots[i].payload)
      changedSections[changedCount++] = snapshots[i].section;
  }
  return changedCount;
}

static bool broadcastChangedAppSettingsSections(const AppSettingsSnapshot *snapshots,
                                                size_t snapshotCount,
                                                bool collapseMultipleToAll)
{
  const char *changed[kAppSettingsSectionCount] = {};
  size_t changedCount = collectChangedAppSettingsSections(
      snapshots, snapshotCount, changed, kAppSettingsSectionCount);
  if (changedCount == 0)
    return false;

  if (collapseMultipleToAll && changedCount > 1)
  {
    broadcastAppSettingsUpdate("all");
    return true;
  }

  for (size_t i = 0; i < changedCount; ++i)
    broadcastAppSettingsUpdate(changed[i]);
  return true;
}

static void applyDataSourceRuntimeChange(int previousSource, int nextSource)
{
  if (previousSource == nextSource)
    return;

  // Let applyDataSourcePolicies() own the real provider transition so the
  // switch happens once in the main loop instead of being duplicated here.
  requestScrollRebuild();
  reset_Time_and_Date_Display = true;
}

static void persistAppSettingsChanges(const AppSettingsDirtyFlags &dirty)
{
  if (dirty.unitPrefs)
  {
    saveUnits();
    serviceScrollRebuild();
    refreshVisibleScreen();
  }
  fmt24 = units.clock24h ? 1 : 0;
  if (dirty.device)
    saveDeviceSettings();
  if (dirty.display)
    saveDisplaySettings();
  if (dirty.weather)
    saveWeatherSettings();
  if (dirty.calibration)
    saveCalibrationSettings();
  if (dirty.alarms)
  {
    saveAlarmSettings();
    notifyAlarmSettingsChanged();
  }
  if (dirty.noaa)
  {
    saveNoaaSettings();
    Preferences appPrefs;
    if (appPrefs.begin("visionwx", false))
    {
      appPrefs.putBool("appLtngEn", g_appLightningEnabled);
      appPrefs.end();
    }
    notifyNoaaSettingsChanged();
  }
  if (dirty.dateTime)
    saveDateTimeSettings();
  if (dirty.worldTime)
    saveWorldTimeSettings();
  if (dirty.mqtt)
  {
    saveMqttSettings();
    mqttApplySettings();
  }
  if (dirty.dataSourceChanged)
    applyDataSourceRuntimeChange(dirty.previousDataSource, dirty.nextDataSource);
  if (dirty.weather)
  {
    // no-op hook placeholder kept for symmetry with remote cloud bridge
  }
}

static bool applyAppDeviceSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  if (!obj["wifiSsid"].isNull())
  {
    wifiSSID = obj["wifiSsid"].as<String>();
    dirty.device = true;
  }
  if (!obj["wifiPassword"].isNull())
  {
    String value = obj["wifiPassword"].as<String>();
    if (!value.isEmpty())
    {
      wifiPass = value;
      dirty.device = true;
    }
  }
  if (!obj["dayFormat"].isNull())
  {
    int value = obj["dayFormat"].as<int>();
    if (value < 0 || value > 1)
      setFieldError(fieldErrors, "dayFormat", "must be 0 or 1");
    else
    {
      dayFormat = value;
      dirty.device = true;
    }
  }
  if (!obj["dataSource"].isNull())
  {
    int value = obj["dataSource"].as<int>();
    if (value < DATA_SOURCE_OWM || value > DATA_SOURCE_OPEN_METEO)
      setFieldError(fieldErrors, "dataSource", "must be between 0 and 3");
    else
    {
      const int previousSource = dataSource;
      setDataSource(value);
      dirty.device = true;
      dirty.weather = true;
      if (previousSource != dataSource)
      {
        dirty.dataSourceChanged = true;
        dirty.previousDataSource = previousSource;
        dirty.nextDataSource = dataSource;
      }
    }
  }
  if (!obj["autoRotate"].isNull())
  {
    setAutoRotateEnabled(obj["autoRotate"].as<bool>(), false);
    dirty.device = true;
  }
  if (!obj["rotateIntervalSec"].isNull())
  {
    int value = obj["rotateIntervalSec"].as<int>();
    if (value < 5 || value > 300)
      setFieldError(fieldErrors, "rotateIntervalSec", "must be between 5 and 300");
    else
    {
      setAutoRotateInterval(value, false);
      dirty.device = true;
    }
  }
  if (!obj["manualScreen"].isNull())
  {
    int nextScreen = manualScreen;
    if (obj["manualScreen"].is<int>())
      nextScreen = obj["manualScreen"].as<int>();
    else
      nextScreen = manualScreenValueFromName(obj["manualScreen"].as<String>());
    if (nextScreen < 0 || nextScreen > 6)
      setFieldError(fieldErrors, "manualScreen", "must be a supported screen");
    else
    {
      manualScreen = nextScreen;
      dirty.device = true;
    }
  }
  if (!obj["debugMemoryLogs"].isNull())
  {
    debugMemoryLogs = obj["debugMemoryLogs"].as<bool>();
    dirty.device = true;
  }

  return fieldErrors.size() == 0;
}

static bool applyAppUnitsSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  if (!obj["temperature"].isNull())
  {
    bool ok = false;
    TempUnit value = tempUnitFromName(obj["temperature"].as<String>(), ok);
    if (!ok)
      setFieldError(fieldErrors, "temperature", "must be C or F");
    else
    {
      units.temp = value;
      dirty.unitPrefs = true;
    }
  }
  if (!obj["wind"].isNull())
  {
    bool ok = false;
    WindUnit value = windUnitFromName(obj["wind"].as<String>(), ok);
    if (!ok)
      setFieldError(fieldErrors, "wind", "must be mps, mph, kts, or kph");
    else
    {
      units.wind = value;
      dirty.unitPrefs = true;
    }
  }
  if (!obj["pressure"].isNull())
  {
    bool ok = false;
    PressUnit value = pressUnitFromName(obj["pressure"].as<String>(), ok);
    if (!ok)
      setFieldError(fieldErrors, "pressure", "must be hPa or inHg");
    else
    {
      units.press = value;
      dirty.unitPrefs = true;
    }
  }
  if (!obj["rain"].isNull())
  {
    bool ok = false;
    PrecipUnit value = precipUnitFromName(obj["rain"].as<String>(), ok);
    if (!ok)
      setFieldError(fieldErrors, "rain", "must be mm or in");
    else
    {
      units.precip = value;
      dirty.unitPrefs = true;
    }
  }
  if (!obj["distance"].isNull())
  {
    bool ok = false;
    DistanceUnit value = distanceUnitFromName(obj["distance"].as<String>(), ok);
    if (!ok)
      setFieldError(fieldErrors, "distance", "must be m, km, feet, or mile");
    else
    {
      units.distance = value;
      dirty.unitPrefs = true;
    }
  }
  if (!obj["clock24h"].isNull())
  {
    units.clock24h = obj["clock24h"].as<bool>();
    dirty.unitPrefs = true;
    dirty.dateTime = true;
  }

  return fieldErrors.size() == 0;
}

static bool applyAppDisplaySettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  if (!obj["theme"].isNull())
  {
    int value = obj["theme"].as<int>();
    if (value < 0 || value > 1)
      setFieldError(fieldErrors, "theme", "must be 0 or 1");
    else
    {
      theme = value;
      dirty.display = true;
    }
  }
  if (!obj["autoThemeMode"].isNull())
  {
    int value = obj["autoThemeMode"].as<int>();
    if (value < 0 || value > 2)
      setFieldError(fieldErrors, "autoThemeMode", "must be between 0 and 2");
    else
    {
      autoThemeSchedule = (value == 1);
      autoThemeAmbient = (value == 2);
      dirty.display = true;
    }
  }
  if (!obj["themeLightThreshold"].isNull())
  {
    autoThemeLightThreshold = constrain(obj["themeLightThreshold"].as<int>(), 0, 200000);
    dirty.display = true;
  }
  if (!obj["dayThemeStartMinutes"].isNull())
  {
    dayThemeStartMinutes = normalizeThemeScheduleMinutes(obj["dayThemeStartMinutes"].as<int>());
    dirty.display = true;
  }
  if (!obj["nightThemeStartMinutes"].isNull())
  {
    nightThemeStartMinutes = normalizeThemeScheduleMinutes(obj["nightThemeStartMinutes"].as<int>());
    dirty.display = true;
  }
  if (!obj["brightness"].isNull())
  {
    int value = obj["brightness"].as<int>();
    if (value < 1 || value > 100)
      setFieldError(fieldErrors, "brightness", "must be between 1 and 100");
    else
    {
      brightness = value;
      dirty.display = true;
    }
  }
  if (!obj["autoBrightness"].isNull())
  {
    autoBrightness = obj["autoBrightness"].as<bool>();
    dirty.display = true;
  }
  if (!obj["scrollLevel"].isNull())
  {
    int value = obj["scrollLevel"].as<int>();
    if (value < 0 || value > 9)
      setFieldError(fieldErrors, "scrollLevel", "must be between 0 and 9");
    else
    {
      scrollLevel = value;
      scrollSpeed = scrollDelays[scrollLevel];
      dirty.display = true;
    }
  }
  if (!obj["verticalScrollLevel"].isNull())
  {
    int value = obj["verticalScrollLevel"].as<int>();
    if (value < 0 || value > 9)
      setFieldError(fieldErrors, "verticalScrollLevel", "must be between 0 and 9");
    else
    {
      verticalScrollLevel = value;
      verticalScrollSpeed = scrollDelays[verticalScrollLevel];
      dirty.display = true;
    }
  }
  if (!obj["customMessage"].isNull())
  {
    customMsg = obj["customMessage"].as<String>();
    dirty.display = true;
  }
  if (!obj["sceneClockEnabled"].isNull())
  {
    sceneClockEnabled = obj["sceneClockEnabled"].as<bool>();
    dirty.display = true;
  }
  if (!obj["systemBusyMessageEnabled"].isNull())
  {
    systemBusyMessageEnabled = obj["systemBusyMessageEnabled"].as<bool>();
    dirty.display = true;
  }
  if (!obj["returnToDefaultSec"].isNull())
  {
    int value = obj["returnToDefaultSec"].as<int>();
    if (value < 0 || value > 3600)
      setFieldError(fieldErrors, "returnToDefaultSec", "must be between 0 and 3600");
    else
    {
      returnToDefaultSec = value;
      dirty.display = true;
    }
  }
  if (!obj["splashDurationSec"].isNull())
  {
    int value = obj["splashDurationSec"].as<int>();
    if (value < 1 || value > 10)
      setFieldError(fieldErrors, "splashDurationSec", "must be between 1 and 10");
    else
    {
      splashDurationSec = value;
      dirty.display = true;
    }
  }

  return fieldErrors.size() == 0;
}

static bool applyAppWfTempestSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  if (!obj["dataSource"].isNull())
  {
    int value = obj["dataSource"].as<int>();
    if (value < DATA_SOURCE_OWM || value > DATA_SOURCE_OPEN_METEO)
      setFieldError(fieldErrors, "dataSource", "must be between 0 and 3");
    else
    {
      const int previousSource = dataSource;
      setDataSource(value);
      dirty.device = true;
      dirty.weather = true;
      if (previousSource != dataSource)
      {
        dirty.dataSourceChanged = true;
        dirty.previousDataSource = previousSource;
        dirty.nextDataSource = dataSource;
      }
    }
  }
  if (!obj["selected"].isNull())
  {
    const int previousSource = dataSource;
    if (obj["selected"].as<bool>())
      setDataSource(DATA_SOURCE_WEATHERFLOW);
    else if (dataSource == DATA_SOURCE_WEATHERFLOW)
      setDataSource(DATA_SOURCE_OWM);
    dirty.device = true;
    dirty.weather = true;
    if (previousSource != dataSource)
    {
      dirty.dataSourceChanged = true;
      dirty.previousDataSource = previousSource;
      dirty.nextDataSource = dataSource;
    }
  }
  if (!obj["token"].isNull())
  {
    String value = obj["token"].as<String>();
    if (!value.isEmpty())
    {
      wfToken = value;
      dirty.weather = true;
    }
  }
  if (!obj["stationId"].isNull())
  {
    wfStationId = obj["stationId"].as<String>();
    dirty.weather = true;
  }
  if (!obj["owmCity"].isNull())
  {
    owmCity = obj["owmCity"].as<String>();
    dirty.weather = true;
  }
  if (!obj["owmCountryIndex"].isNull())
  {
    int value = obj["owmCountryIndex"].as<int>();
    if (value < 0 || value > 10)
      setFieldError(fieldErrors, "owmCountryIndex", "must be between 0 and 10");
    else
    {
      owmCountryIndex = value;
      dirty.weather = true;
    }
  }
  if (!obj["owmCountryCustom"].isNull())
  {
    owmCountryCustom = obj["owmCountryCustom"].as<String>();
    dirty.weather = true;
  }
  if (!obj["owmApiKey"].isNull())
  {
    owmApiKey = obj["owmApiKey"].as<String>();
    dirty.weather = true;
  }

  return fieldErrors.size() == 0;
}

static bool applyAppForecastUiSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  if (!obj["linesPerDay"].isNull())
  {
    int value = obj["linesPerDay"].as<int>();
    if (value < 2 || value > 3)
      setFieldError(fieldErrors, "linesPerDay", "must be 2 or 3");
    else
    {
      forecastLinesPerDay = value;
      dirty.display = true;
    }
  }
  if (!obj["pauseMs"].isNull())
  {
    int value = obj["pauseMs"].as<int>();
    if (value < 0 || value > 10000)
      setFieldError(fieldErrors, "pauseMs", "must be between 0 and 10000");
    else
    {
      forecastPauseMs = value;
      dirty.display = true;
    }
  }
  if (!obj["iconSize"].isNull())
  {
    int value = obj["iconSize"].as<int>();
    if (value != 0 && value != 16)
      setFieldError(fieldErrors, "iconSize", "must be 0 or 16");
    else
    {
      forecastIconSize = value;
      dirty.display = true;
    }
  }

  return fieldErrors.size() == 0;
}

static bool applyAppCalibrationSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  if (!obj["tempOffset"].isNull())
  {
    float valueC = static_cast<float>(tempOffsetToC(obj["tempOffset"].as<float>()));
    if (valueC < wxv::defaults::kTempOffsetMinC || valueC > wxv::defaults::kTempOffsetMaxC)
      setFieldError(fieldErrors, "tempOffset", "must be within the supported calibration range");
    else
    {
      tempOffset = valueC;
      dirty.calibration = true;
    }
  }
  if (!obj["humidityOffset"].isNull())
  {
    int value = obj["humidityOffset"].as<int>();
    if (value < -50 || value > 50)
      setFieldError(fieldErrors, "humidityOffset", "must be between -50 and 50");
    else
    {
      humOffset = value;
      dirty.calibration = true;
    }
  }
  if (!obj["lightGain"].isNull())
  {
    int value = obj["lightGain"].as<int>();
    if (value < LIGHT_GAIN_MIN || value > LIGHT_GAIN_MAX)
      setFieldError(fieldErrors, "lightGain", "must be between 1 and 300");
    else
    {
      lightGain = value;
      dirty.calibration = true;
    }
  }
  if (!obj["co2Threshold"].isNull())
  {
    int value = obj["co2Threshold"].as<int>();
    if (value < 400 || value > 5000)
      setFieldError(fieldErrors, "co2Threshold", "must be between 400 and 5000");
    else
    {
      envAlertCo2Threshold = value;
      dirty.calibration = true;
    }
  }
  if (!obj["co2Enabled"].isNull())
  {
    envAlertCo2Enabled = obj["co2Enabled"].as<bool>();
    dirty.calibration = true;
  }
  if (!obj["tempThreshold"].isNull())
  {
    float value = obj["tempThreshold"].as<float>();
    float tempC = (units.temp == TempUnit::F)
                      ? static_cast<float>((value - 32.0f) * 5.0f / 9.0f)
                      : value;
    if (tempC < 10.0f || tempC > 50.0f)
      setFieldError(fieldErrors, "tempThreshold", "must be between 10C and 50C equivalent");
    else
    {
      envAlertTempThresholdC = tempC;
      dirty.calibration = true;
    }
  }
  if (!obj["tempEnabled"].isNull())
  {
    envAlertTempEnabled = obj["tempEnabled"].as<bool>();
    dirty.calibration = true;
  }
  if (!obj["humidityLowThreshold"].isNull())
  {
    int value = obj["humidityLowThreshold"].as<int>();
    if (value < 0 || value > 100)
      setFieldError(fieldErrors, "humidityLowThreshold", "must be between 0 and 100");
    else
    {
      envAlertHumidityLowThreshold = value;
      dirty.calibration = true;
    }
  }
  if (!obj["humidityHighThreshold"].isNull())
  {
    int value = obj["humidityHighThreshold"].as<int>();
    if (value < 0 || value > 100)
      setFieldError(fieldErrors, "humidityHighThreshold", "must be between 0 and 100");
    else
    {
      envAlertHumidityHighThreshold = value;
      dirty.calibration = true;
    }
  }
  if (!obj["humidityEnabled"].isNull())
  {
    envAlertHumidityEnabled = obj["humidityEnabled"].as<bool>();
    dirty.calibration = true;
  }
  if (envAlertHumidityLowThreshold > envAlertHumidityHighThreshold)
    setFieldError(fieldErrors, "humidityLowThreshold", "must be less than or equal to humidityHighThreshold");

  return fieldErrors.size() == 0;
}

static bool applyAppAlarmsSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  if (obj["items"].is<JsonArrayConst>())
  {
    JsonArrayConst alarms = obj["items"].as<JsonArrayConst>();
    for (JsonObjectConst item : alarms)
    {
      int index = item["index"] | -1;
      if (index < 0 || index >= 3)
      {
        setFieldError(fieldErrors, "items", "alarm index must be between 0 and 2");
        continue;
      }
      if (!item["enabled"].isNull())
        alarmEnabled[index] = item["enabled"].as<bool>();
      if (!item["hour"].isNull())
      {
        int value = item["hour"].as<int>();
        if (value < 0 || value > 23)
          setFieldError(fieldErrors, "items.hour", "hour must be between 0 and 23");
        else
          alarmHour[index] = value;
      }
      if (!item["minute"].isNull())
      {
        int value = item["minute"].as<int>();
        if (value < 0 || value > 59)
          setFieldError(fieldErrors, "items.minute", "minute must be between 0 and 59");
        else
          alarmMinute[index] = value;
      }
      if (!item["repeat"].isNull())
      {
        bool ok = false;
        AlarmRepeatMode mode = alarmRepeatModeFromValue(item["repeat"], ok);
        if (!ok)
          setFieldError(fieldErrors, "items.repeat", "repeat must be a supported value");
        else
          alarmRepeatMode[index] = mode;
      }
      if (!item["weekDay"].isNull())
      {
        int value = item["weekDay"].as<int>();
        if (value < 0 || value > 6)
          setFieldError(fieldErrors, "items.weekDay", "weekDay must be between 0 and 6");
        else
          alarmWeeklyDay[index] = value;
      }
      dirty.alarms = true;
    }
  }
  if (!obj["alarmSound"].isNull())
  {
    int value = obj["alarmSound"].as<int>();
    const int clamped = wxv::audio::clampChimeIndex(value);
    if (clamped != value)
      setFieldError(fieldErrors, "alarmSound", "must be a valid chime index");
    else
    {
      alarmSoundMode = clamped;
      dirty.alarms = true;
      dirty.device = true;
    }
  }

  return fieldErrors.size() == 0;
}

static bool applyAppNoaaSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  if (!obj["enabled"].isNull())
  {
    noaaAlertsEnabled = obj["enabled"].as<bool>();
    dirty.noaa = true;
  }
  if (!obj["lightningEnabled"].isNull())
  {
    g_appLightningEnabled = obj["lightningEnabled"].as<bool>();
    dirty.noaa = true;
  }
  if (!obj["source"].isNull())
  {
    int value = obj["source"].as<int>();
    if (value != static_cast<int>(NOAA_FETCH_SOURCE_RELAY) &&
        value != static_cast<int>(NOAA_FETCH_SOURCE_DIRECT))
      setFieldError(fieldErrors, "source", "must be 0 (relay) or 1 (direct)");
    else
    {
      noaaFetchSource = static_cast<NoaaFetchSource>(value);
      dirty.noaa = true;
    }
  }
  if (!obj["latitude"].isNull())
  {
    float value = obj["latitude"].as<float>();
    if (!isfinite(value) || value < -90.0f || value > 90.0f)
      setFieldError(fieldErrors, "latitude", "must be between -90 and 90");
    else
    {
      noaaLatitude = value;
      dirty.noaa = true;
    }
  }
  if (!obj["longitude"].isNull())
  {
    float value = obj["longitude"].as<float>();
    if (!isfinite(value) || value < -180.0f || value > 180.0f)
      setFieldError(fieldErrors, "longitude", "must be between -180 and 180");
    else
    {
      noaaLongitude = value;
      dirty.noaa = true;
    }
  }

  return fieldErrors.size() == 0;
}

static bool applyAppLocationSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  const bool skipResolve = obj["skipResolve"].as<bool>();

  if (!obj["mode"].isNull())
  {
    int value = obj["mode"].as<int>();
    if (value < static_cast<int>(DEVICE_LOCATION_MODE_CITY) ||
        value > static_cast<int>(DEVICE_LOCATION_MODE_LAT_LON))
      setFieldError(fieldErrors, "mode", "must be 0 (city), 1 (zip), or 2 (lat/lon)");
    else
    {
      deviceLocationMode = static_cast<DeviceLocationMode>(value);
      dirty.noaa = true;
    }
  }
  if (!obj["country"].isNull())
  {
    deviceLocationCountry = String(obj["country"] | "");
    deviceLocationCountry.trim();
    dirty.noaa = true;
  }
  if (!obj["city"].isNull())
  {
    deviceLocationCity = String(obj["city"] | "");
    deviceLocationCity.trim();
    dirty.noaa = true;
  }
  if (!obj["postalCode"].isNull())
  {
    deviceLocationPostalCode = String(obj["postalCode"] | "");
    deviceLocationPostalCode.trim();
    dirty.noaa = true;
  }
  if (!obj["latitude"].isNull())
  {
    float value = obj["latitude"].as<float>();
    if (!isfinite(value) || value < -90.0f || value > 90.0f)
      setFieldError(fieldErrors, "latitude", "must be between -90 and 90");
    else
    {
      noaaLatitude = value;
      dirty.noaa = true;
    }
  }
  if (!obj["longitude"].isNull())
  {
    float value = obj["longitude"].as<float>();
    if (!isfinite(value) || value < -180.0f || value > 180.0f)
      setFieldError(fieldErrors, "longitude", "must be between -180 and 180");
    else
    {
      noaaLongitude = value;
      dirty.noaa = true;
    }
  }
  if (!obj["elevationM"].isNull())
  {
    float value = obj["elevationM"].as<float>();
    if (!isfinite(value) || value < -500.0f || value > 9000.0f)
      setFieldError(fieldErrors, "elevationM", "must be between -500 and 9000");
    else
    {
      deviceElevationM = value;
      deviceElevationAuto = false;
      dirty.noaa = true;
    }
  }
  if (skipResolve && !obj["resolvedName"].isNull())
  {
    deviceLocationResolvedName = String(obj["resolvedName"] | "");
    deviceLocationResolvedName.trim();
  }

  if (deviceLocationMode == DEVICE_LOCATION_MODE_CITY && deviceLocationCity.isEmpty())
    setFieldError(fieldErrors, "city", "city is required in City mode");
  if (deviceLocationMode == DEVICE_LOCATION_MODE_ZIP && deviceLocationPostalCode.isEmpty())
    setFieldError(fieldErrors, "postalCode", "ZIP / postal code is required in ZIP mode");
  if ((deviceLocationMode == DEVICE_LOCATION_MODE_CITY || deviceLocationMode == DEVICE_LOCATION_MODE_ZIP) &&
      deviceLocationCountry.isEmpty())
    setFieldError(fieldErrors, "country", "country is required in City and ZIP modes");
  if (deviceLocationMode == DEVICE_LOCATION_MODE_LAT_LON && !deviceLocationCoordinatesValid())
    setFieldError(fieldErrors, "latitude", "latitude and longitude are required in Lat / Lon mode");

  if (fieldErrors.size() == 0 && dirty.noaa)
  {
    if (!skipResolve)
    {
      deviceLocationResolvedName = "";
      deviceLocationParsedLocality = "";
      deviceLocationPostalLabelLocality = "";
      deviceLocationReverseLocality = "";
      deviceLocationResolverSource = "";
      deviceLocationResolverStage = "";
      deviceLocationResolverRawLabel = "";
    }
    if (deviceLocationMode != DEVICE_LOCATION_MODE_LAT_LON)
    {
      if (!skipResolve)
      {
        noaaLatitude = 0.0f;
        noaaLongitude = 0.0f;
      }
    }
    if (skipResolve)
    {
      if (!deviceLocationCoordinatesValid())
      {
        setFieldError(fieldErrors, "resolve", "resolved latitude and longitude are invalid");
      }
      else
      {
        if (deviceLocationMode == DEVICE_LOCATION_MODE_ZIP)
        {
          refineDeviceLocationResolvedNameFromPostal(deviceLocationResolvedName);
          if (deviceLocationResolverStage == "postal-openmeteo-label")
            deviceLocationResolverStage = "client-postal-openmeteo-label";
          else if (deviceLocationResolverStage == "postal-nominatim-label")
            deviceLocationResolverStage = "client-postal-nominatim-label";
          else if (deviceLocationResolverStage == "postal-reverse-label")
            deviceLocationResolverStage = "client-postal-reverse-label";
        }

        if (deviceLocationResolvedName.isEmpty())
        {
          if (deviceLocationMode == DEVICE_LOCATION_MODE_CITY)
            deviceLocationResolvedName = deviceLocationCity;
          else if (deviceLocationMode == DEVICE_LOCATION_MODE_ZIP)
            deviceLocationResolvedName = deviceLocationPostalCode + (deviceLocationCountry.isEmpty() ? "" : ", " + deviceLocationCountry);
          else
            deviceLocationResolvedName = String(noaaLatitude, 4) + ", " + String(noaaLongitude, 4);
        }
        if (deviceLocationParsedLocality.isEmpty())
          deviceLocationParsedLocality = deviceLocationCity;
        if (deviceLocationPostalLabelLocality.isEmpty())
          deviceLocationPostalLabelLocality = deviceLocationCity;
        if (deviceLocationResolverSource.isEmpty())
          deviceLocationResolverSource = "web-client";
        if (deviceLocationResolverStage.isEmpty())
          deviceLocationResolverStage = "client-resolved";
        deviceLocationResolverRawLabel = deviceLocationResolvedName;
      }
    }
    else if (g_deferLocationResolveInWebRequest)
    {
      deviceLocationResolverSource = "web-task";
      deviceLocationResolverStage = g_webLocationResolveRunning ? "already-running" : "queued";
      if (!scheduleWebLocationResolve())
      {
        deviceLocationResolverStage = "queue-fail";
        setFieldError(fieldErrors, "resolve", "device could not queue the location resolve task");
      }
    }
    else if (!resolveDeviceLocationCoordinates(false))
    {
      setFieldError(fieldErrors,
                    "resolve",
                    (deviceLocationMode == DEVICE_LOCATION_MODE_LAT_LON)
                        ? "device could not resolve the location name from latitude / longitude"
                        : ((WiFi.status() == WL_CONNECTED)
                               ? "device could not resolve that city / ZIP"
                               : "WiFi is required to resolve city / ZIP mode"));
    }
  }

  return fieldErrors.size() == 0;
}

static bool applyAppDateTimeSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  int timezoneMode = tzAutoByLocation ? 0 : 1;
  if (!obj["timezoneMode"].isNull())
  {
    timezoneMode = obj["timezoneMode"].as<int>();
  }
  else if (!obj["autoByLocation"].isNull())
  {
    timezoneMode = obj["autoByLocation"].as<bool>() ? 0 : 1;
  }
  if (timezoneMode < 0 || timezoneMode > 1)
  {
    setFieldError(fieldErrors, "timezoneMode", "must be 0 (auto) or 1 (manual)");
    return false;
  }

  setTimezoneAutoByLocation(timezoneMode == 0);
  dirty.dateTime = true;

  bool timezoneUpdated = false;
  if (timezoneMode == 1 && !obj["timezone"].isNull())
  {
    String value = obj["timezone"].as<String>();
    value.trim();
    if (value.isEmpty())
    {
      if (!obj["tzOffset"].isNull())
      {
        int offset = obj["tzOffset"].as<int>();
        if (offset < -720 || offset > 840)
          setFieldError(fieldErrors, "tzOffset", "must be between -720 and 840");
        else
        {
          setCustomTimezoneOffset(offset);
          timezoneUpdated = true;
          dirty.dateTime = true;
        }
      }
    }
    else
    {
      int idx = timezoneIndexFromId(value.c_str());
      if (idx < 0)
        setFieldError(fieldErrors, "timezone", "must be a supported timezone");
      else
      {
        selectTimezoneByIndex(idx);
        timezoneUpdated = true;
        dirty.dateTime = true;
      }
    }
  }
  if (timezoneMode == 1 && !timezoneUpdated && !obj["tzOffset"].isNull())
  {
    int offset = obj["tzOffset"].as<int>();
    if (offset < -720 || offset > 840)
      setFieldError(fieldErrors, "tzOffset", "must be between -720 and 840");
    else
    {
      setCustomTimezoneOffset(offset);
      dirty.dateTime = true;
    }
  }
  if (!obj["autoDst"].isNull())
  {
    setTimezoneAutoDst(obj["autoDst"].as<bool>());
    dirty.dateTime = true;
  }
  if (!obj["dateFormat"].isNull())
  {
    int value = obj["dateFormat"].as<int>();
    if (value < 0 || value > 2)
      setFieldError(fieldErrors, "dateFormat", "must be between 0 and 2");
    else
    {
      dateFmt = value;
      dirty.dateTime = true;
    }
  }
  if (!obj["clock24h"].isNull())
  {
    units.clock24h = obj["clock24h"].as<bool>();
    dirty.unitPrefs = true;
    dirty.dateTime = true;
  }
  if (!obj["ntpPreset"].isNull())
  {
    int value = obj["ntpPreset"].as<int>();
    if (value < 0 || value > NTP_PRESET_CUSTOM)
      setFieldError(fieldErrors, "ntpPreset", "must be a supported preset");
    else
    {
      ntpServerPreset = value;
      if (value != NTP_PRESET_CUSTOM)
      {
        strncpy(ntpServerHost, ntpPresetHost(value), sizeof(ntpServerHost) - 1);
        ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
      }
      dirty.dateTime = true;
    }
  }
  if (!obj["ntpServer"].isNull())
  {
    String host = obj["ntpServer"].as<String>();
    host.trim();
    if (host.isEmpty())
      host = "pool.ntp.org";
    setNtpServerFromHostString(host);
    dirty.dateTime = true;
  }

  if (timezoneMode == 0)
  {
    applyTimezoneFromDeviceLocationCoordinates();
  }

  if (!obj["epoch"].isNull())
  {
    long epoch = obj["epoch"].as<long>();
    if (epoch <= 0)
    {
      setFieldError(fieldErrors, "epoch", "must be a valid Unix timestamp");
    }
    else
    {
      const DateTime manualUtc(static_cast<uint32_t>(epoch));
      if (!rtcReady)
        rtcReady = rtc.begin();
      if (rtcReady)
        rtc.adjust(manualUtc);
      setSystemTimeFromDateTime(manualUtc);
      updateTimezoneOffsetWithUtc(manualUtc);
      dirty.dateTime = true;
    }
  }

  return fieldErrors.size() == 0;
}

static bool applyAppWorldTimeSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  bool nextAutoCycle = worldTimeAutoCycleEnabled();
  if (!obj["autoCycle"].isNull())
    nextAutoCycle = obj["autoCycle"].as<bool>();

  bool hasItems = obj["items"].is<JsonArrayConst>();
  bool hasCustom = obj["customCities"].is<JsonArrayConst>();
  std::vector<int, wxv::memory::PsramAllocator<int>> selections;
  std::vector<WorldTimeCustomCity, wxv::memory::PsramAllocator<WorldTimeCustomCity>> customCities;

  if (hasItems)
  {
    for (JsonObjectConst item : obj["items"].as<JsonArrayConst>())
    {
      int tzIndex = -1;
      if (!item["timezone"].isNull())
        tzIndex = timezoneIndexFromId(item["timezone"].as<const char *>());
      if (tzIndex < 0 && !item["index"].isNull())
        tzIndex = item["index"].as<int>();
      if (tzIndex < 0 || tzIndex >= static_cast<int>(timezoneCount()))
      {
        setFieldError(fieldErrors, "items", "contains an unsupported timezone");
        continue;
      }
      selections.push_back(tzIndex);
    }
  }

  if (hasCustom)
  {
    for (JsonObjectConst item : obj["customCities"].as<JsonArrayConst>())
    {
      String name = item["name"] | "";
      name.trim();
      float lat = item["lat"] | NAN;
      float lon = item["lon"] | NAN;
      int tzIndex = -1;
      if (!item["timezone"].isNull())
        tzIndex = timezoneIndexFromId(item["timezone"].as<const char *>());
      if (tzIndex < 0 && !item["tzIndex"].isNull())
        tzIndex = item["tzIndex"].as<int>();
      if (name.isEmpty() || !isfinite(lat) || !isfinite(lon) || tzIndex < 0 || tzIndex >= static_cast<int>(timezoneCount()))
      {
        setFieldError(fieldErrors, "customCities", "contains an invalid custom city");
        continue;
      }
      WorldTimeCustomCity city;
      city.name = name;
      city.lat = constrain(lat, -90.0f, 90.0f);
      city.lon = constrain(lon, -180.0f, 180.0f);
      city.tzIndex = tzIndex;
      city.enabled = item["enabled"].isNull() ? true : item["enabled"].as<bool>();
      customCities.push_back(city);
    }
  }

  if (fieldErrors.size() != 0)
    return false;

  worldTimeSetAutoCycleEnabled(nextAutoCycle);
  if (!hasItems && !hasCustom)
  {
    dirty.worldTime = true;
    return true;
  }

  worldTimeClearSelections();
  worldTimeClearCustomCities();
  for (int tzIndex : selections)
    worldTimeAddTimezone(tzIndex);
  for (const WorldTimeCustomCity &city : customCities)
    worldTimeAddCustomCity(city);
  worldTimeResetView();
  dirty.worldTime = true;
  return fieldErrors.size() == 0;
}

static bool applyAppSoundSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  if (!obj["enabled"].isNull())
  {
    bool enabled = obj["enabled"].as<bool>();
    speakerVolume = enabled ? max(speakerVolume, 35) : 0;
    dirty.device = true;
  }
  if (!obj["speakerVolume"].isNull() || !obj["volume"].isNull())
  {
    int value = !obj["speakerVolume"].isNull()
                    ? obj["speakerVolume"].as<int>()
                    : obj["volume"].as<int>();
    if (value < 0 || value > 100)
      setFieldError(fieldErrors, "speakerVolume", "must be between 0 and 100");
    else
    {
      speakerVolume = value;
      dirty.device = true;
    }
  }
  if (!obj["mp3Volume"].isNull())
  {
    int value = obj["mp3Volume"].as<int>();
    if (value < 0 || value > 100)
      setFieldError(fieldErrors, "mp3Volume", "must be between 0 and 100");
    else
    {
      mp3Volume = value;
      dirty.device = true;
    }
  }
  if (!obj["alarmVolume"].isNull())
  {
    int value = obj["alarmVolume"].as<int>();
    if (value < 0 || value > 100)
      setFieldError(fieldErrors, "alarmVolume", "must be between 0 and 100");
    else
    {
      alarmVolume = value;
      dirty.device = true;
      dirty.alarms = true;
    }
  }
  if (!obj["notificationVolume"].isNull())
  {
    int value = obj["notificationVolume"].as<int>();
    if (value < 0 || value > 100)
      setFieldError(fieldErrors, "notificationVolume", "must be between 0 and 100");
    else
    {
      notificationVolume = value;
      dirty.device = true;
    }
  }
  if (!obj["alarmSound"].isNull())
  {
    int value = obj["alarmSound"].as<int>();
    const int clamped = wxv::audio::clampChimeIndex(value);
    if (clamped != value)
      setFieldError(fieldErrors, "alarmSound", "must be a valid chime index");
    else
    {
      alarmSoundMode = clamped;
      dirty.device = true;
      dirty.alarms = true;
    }
  }
  if (!obj["mp3Mode"].isNull())
  {
    int value = obj["mp3Mode"].as<int>();
    if (value < 0 || value > 3)
      setFieldError(fieldErrors, "mp3Mode", "must be between 0 and 3");
    else
    {
      mp3PlayMode = value;
      dirty.device = true;
    }
  }

  if (dirty.device)
  {
    wxv::audio::setSdMp3VolumePercent(mp3Volume);
    wxv::announce::refreshOutputVolume();
  }

  return fieldErrors.size() == 0;
}

static bool applyAppMqttSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  if (obj.isNull())
    return true;

  if (!obj["enabled"].isNull())
  {
    mqttEnabled = obj["enabled"].as<bool>();
    dirty.mqtt = true;
  }
  if (!obj["host"].isNull())
  {
    mqttHost = obj["host"].as<String>();
    mqttHost.trim();
    dirty.mqtt = true;
  }
  if (!obj["port"].isNull())
  {
    int value = obj["port"].as<int>();
    if (value < 1 || value > 65535)
      setFieldError(fieldErrors, "port", "must be between 1 and 65535");
    else
    {
      mqttPort = static_cast<uint16_t>(value);
      dirty.mqtt = true;
    }
  }
  if (!obj["username"].isNull())
  {
    mqttUser = obj["username"].as<String>();
    mqttUser.trim();
    dirty.mqtt = true;
  }
  if (!obj["password"].isNull())
  {
    mqttPass = obj["password"].as<String>();
    mqttPass.trim();
    dirty.mqtt = true;
  }
  if (!obj["deviceId"].isNull())
  {
    mqttDeviceId = obj["deviceId"].as<String>();
    mqttDeviceId.trim();
    dirty.mqtt = true;
  }
  if (!obj["publishTemp"].isNull())
  {
    mqttPublishTemp = obj["publishTemp"].as<bool>();
    dirty.mqtt = true;
  }
  if (!obj["publishHumidity"].isNull())
  {
    mqttPublishHumidity = obj["publishHumidity"].as<bool>();
    dirty.mqtt = true;
  }
  if (!obj["publishCO2"].isNull())
  {
    mqttPublishCO2 = obj["publishCO2"].as<bool>();
    dirty.mqtt = true;
  }
  if (!obj["publishPressure"].isNull())
  {
    mqttPublishPressure = obj["publishPressure"].as<bool>();
    dirty.mqtt = true;
  }
  if (!obj["publishLight"].isNull())
  {
    mqttPublishLight = obj["publishLight"].as<bool>();
    dirty.mqtt = true;
  }

  return fieldErrors.size() == 0;
}

static bool applyAppCloudSettings(JsonObjectConst obj, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  (void)dirty;
  if (obj.isNull())
    return true;

  if (!obj["enabled"].isNull())
    cloudEnabled = obj["enabled"].as<bool>();

  if (!obj["apiBaseUrl"].isNull())
  {
    cloudApiBaseUrl = obj["apiBaseUrl"].as<String>();
    cloudApiBaseUrl.trim();
    if (cloudApiBaseUrl.isEmpty())
      setFieldError(fieldErrors, "apiBaseUrl", "must not be empty");
  }

  if (!obj["relayUrl"].isNull())
  {
    cloudRelayUrl = obj["relayUrl"].as<String>();
    cloudRelayUrl.trim();
    if (cloudRelayUrl.isEmpty())
      setFieldError(fieldErrors, "relayUrl", "must not be empty");
  }

  if (!obj["heartbeatIntervalMs"].isNull())
  {
    uint32_t value = obj["heartbeatIntervalMs"].as<uint32_t>();
    if (value < 10000U || value > 300000U)
      setFieldError(fieldErrors, "heartbeatIntervalMs", "must be between 10000 and 300000");
    else
      cloudHeartbeatIntervalMs = value;
  }

  if (!obj["reconnectInitialMs"].isNull())
  {
    uint32_t value = obj["reconnectInitialMs"].as<uint32_t>();
    if (value < 1000U || value > 120000U)
      setFieldError(fieldErrors, "reconnectInitialMs", "must be between 1000 and 120000");
    else
      cloudReconnectInitialMs = value;
  }

  if (!obj["reconnectMaxMs"].isNull())
  {
    uint32_t value = obj["reconnectMaxMs"].as<uint32_t>();
    if (value < cloudReconnectInitialMs || value > 600000U)
      setFieldError(fieldErrors, "reconnectMaxMs", "must be >= reconnectInitialMs and <= 600000");
    else
      cloudReconnectMaxMs = value;
  }

  if (fieldErrors.size() == 0)
    saveCloudSettings();
  return fieldErrors.size() == 0;
}

static bool applyAppSettingsSection(const char *section, JsonVariantConst value, JsonObject fieldErrors, AppSettingsDirtyFlags &dirty)
{
  JsonObjectConst obj = value.as<JsonObjectConst>();
  if (!value.is<JsonObjectConst>())
  {
    setFieldError(fieldErrors, "body", "section payload must be an object");
    return false;
  }

  if (strcmp(section, "device") == 0)
    return applyAppDeviceSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "units") == 0)
    return applyAppUnitsSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "display") == 0)
    return applyAppDisplaySettings(obj, fieldErrors, dirty);
  if (strcmp(section, "wf-tempest") == 0)
    return applyAppWfTempestSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "forecast-ui") == 0)
    return applyAppForecastUiSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "calibration") == 0)
    return applyAppCalibrationSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "alarms") == 0)
    return applyAppAlarmsSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "noaa") == 0)
    return applyAppNoaaSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "location") == 0)
    return applyAppLocationSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "datetime") == 0)
    return applyAppDateTimeSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "world-time") == 0)
    return applyAppWorldTimeSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "sound") == 0)
    return applyAppSoundSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "mqtt") == 0)
    return applyAppMqttSettings(obj, fieldErrors, dirty);
  if (strcmp(section, "cloud") == 0)
    return applyAppCloudSettings(obj, fieldErrors, dirty);

  setFieldError(fieldErrors, "section", "unsupported section");
  return false;
}

static void setAppApiJsonBody(AppApiResponse &response, int statusCode, const String &body)
{
  response.statusCode = statusCode;
  response.contentType = "application/json";
  response.body = body;
}

static String formatUptime(unsigned long seconds);
static String formatEpochLocalTime(uint32_t epoch);

static void logWebMemoryCheckpoint(const char *tag)
{
  if (!debugMemoryLogs)
    return;

  const size_t heapFree = ESP.getFreeHeap();
  const size_t heapMin = ESP.getMinFreeHeap();
  const size_t heapLargest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (psramFound())
  {
    Serial.printf("[WEB][MEM] %s heap=%u min=%u maxblk=%u psram=%u psmax=%u\n",
                  tag ? tag : "?",
                  static_cast<unsigned>(heapFree),
                  static_cast<unsigned>(heapMin),
                  static_cast<unsigned>(heapLargest),
                  static_cast<unsigned>(ESP.getFreePsram()),
                  static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
  }
  else
  {
    Serial.printf("[WEB][MEM] %s heap=%u min=%u maxblk=%u psram=none\n",
                  tag ? tag : "?",
                  static_cast<unsigned>(heapFree),
                  static_cast<unsigned>(heapMin),
                  static_cast<unsigned>(heapLargest));
  }
}

static String buildStatusJsonPayload()
{
  size_t heapTotal = 327680; // align with System Info modal
  size_t heapFree = ESP.getFreeHeap();
  size_t heapMinFree = ESP.getMinFreeHeap();
  size_t heapLargest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  const bool hasPsram = psramFound();
  const size_t psramTotal = hasPsram ? ESP.getPsramSize() : 0;
  const size_t psramFree = hasPsram ? ESP.getFreePsram() : 0;
  const size_t psramLargest = hasPsram ? heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : 0;
  if (heapFree > heapTotal) {
    heapTotal = heapFree;
  }
  size_t heapUsed = (heapTotal > heapFree) ? (heapTotal - heapFree) : 0;

  JsonDocument doc(wxv::memory::psramJsonAllocator());
  String dispTemp;
  String humidityValue;
  String conditionsValue = str_Weather_Conditions;
  uint32_t weatherUpdatedEpoch = 0;

  if (isDataSourceForecastModel()) {
    dispTemp = fmtTemp(currentCond.temp, 0);
    humidityValue = (currentCond.humidity >= 0) ? String(currentCond.humidity) : "--";
    if (!currentCond.cond.isEmpty()) conditionsValue = currentCond.cond;
    weatherUpdatedEpoch = currentCond.time;
  } else {
    dispTemp = fmtTemp(atof(str_Temp.c_str()), 0);
    humidityValue = str_Humd;
  }

  doc["wifiSSID"] = WiFi.SSID();
  doc["wifiStatus"] = (WiFi.status() == WL_CONNECTED) ? "Connected" : "Disconnected";
  doc["hostname"] = deviceHostname;
  doc["deviceUuid"] = wxv::cloud::deviceIdentity().uuid;
  doc["discoveredName"] = wxv::cloud::deviceIdentity().name;
  doc["firmwareVersion"] = String(__DATE__) + " " + String(__TIME__);
  doc["ip"] = WiFi.localIP().toString();
  doc["mac"] = WiFi.macAddress();
  doc["rssi"] = WiFi.RSSI();
  float luxNow = getLastRawLux();
  doc["lux"] = isfinite(luxNow) ? luxNow : NAN;

  unsigned long uptimeSec = millis() / 1000UL;
  doc["uptimeSec"] = uptimeSec;
  doc["uptime"] = formatUptime(uptimeSec);

  const wxv::cloud::CloudRuntimeState &cloud = wxv::cloud::cloudState();
  JsonObject cloudObj = doc["cloud"].to<JsonObject>();
  cloudObj["enabled"] = cloudEnabled;
  cloudObj["identityReady"] = cloud.identityReady;
  cloudObj["timeReady"] = cloud.timeReady;
  cloudObj["registered"] = cloud.registered;
  cloudObj["relayConnected"] = cloud.relayConnected;
  cloudObj["relayAuthenticated"] = cloud.relayAuthenticated;
  cloudObj["jobRunning"] = cloud.jobRunning;
  cloudObj["lastRegisterMs"] = cloud.lastRegisterMs;
  cloudObj["lastHeartbeatMs"] = cloud.lastHeartbeatMs;
  cloudObj["nextRegisterAttemptMs"] = cloud.nextRegisterAttemptMs;
  cloudObj["nextRelayAttemptMs"] = cloud.nextRelayAttemptMs;
  cloudObj["registerBackoffMs"] = cloud.registerBackoffMs;
  cloudObj["relayBackoffMs"] = cloud.relayBackoffMs;
  cloudObj["heartbeatFailures"] = cloud.heartbeatFailures;
  cloudObj["lastError"] = cloud.lastError;
  cloudObj["lastRegisterStatusCode"] = cloud.lastRegisterStatusCode;
  cloudObj["lastHeartbeatStatusCode"] = cloud.lastHeartbeatStatusCode;
  cloudObj["lastRegisterDetail"] = cloud.lastRegisterDetail;
  cloudObj["lastHeartbeatDetail"] = cloud.lastHeartbeatDetail;

  doc["freeHeap"] = heapFree;
  doc["heapTotal"] = heapTotal;
  doc["heapFree"] = heapFree;
  doc["heapMinFree"] = heapMinFree;
  doc["heapLargestBlock"] = heapLargest;
  doc["heapUsed"] = heapUsed;
  doc["heapUsedPercent"] = (heapTotal > 0) ? static_cast<uint8_t>((heapUsed * 100 + heapTotal / 2) / heapTotal) : 0;
  doc["psramPresent"] = hasPsram;
  doc["psramTotal"] = psramTotal;
  doc["psramFree"] = psramFree;
  doc["psramLargestBlock"] = psramLargest;
  doc["debugMemoryLogs"] = debugMemoryLogs;

  size_t fsTotal = SPIFFS.totalBytes();
  size_t fsUsed = SPIFFS.usedBytes();
  size_t fsFree = (fsTotal > fsUsed) ? (fsTotal - fsUsed) : 0;
  doc["fsTotal"] = fsTotal;
  doc["fsUsed"] = fsUsed;
  doc["fsFree"] = fsFree;
  doc["fsUsedPercent"] = (fsTotal > 0) ? static_cast<uint8_t>((fsUsed * 100 + fsTotal / 2) / fsTotal) : 0;

  size_t sketchSize = ESP.getSketchSize();
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *nextUpdate = esp_ota_get_next_update_partition(nullptr);
  size_t sketchFree = ESP.getFreeSketchSpace();
  size_t flashTotal = running ? running->size : 0;
  size_t flashFree = (flashTotal > sketchSize) ? (flashTotal - sketchSize) : 0;
  if (flashTotal == 0) {
    flashTotal = sketchSize + sketchFree;
    flashFree = (flashTotal > sketchSize) ? (flashTotal - sketchSize) : 0;
  }
  doc["flashTotal"] = flashTotal;
  doc["flashUsed"] = sketchSize;
  doc["flashFree"] = flashFree;
  doc["flashUsedPercent"] = (flashTotal > 0) ? static_cast<uint8_t>((sketchSize * 100 + flashTotal / 2) / flashTotal) : 0;
  doc["flashChipSize"] = ESP.getFlashChipSize();
  doc["sketchSize"] = sketchSize;
  doc["freeSketchSpace"] = sketchFree;
  doc["otaInProgress"] = otaInProgress;
  doc["otaUploadStarted"] = g_otaUploadStarted;
  doc["otaUploadFinished"] = g_otaUploadFinished;
  doc["otaLastError"] = g_otaLastError;
  doc["runningPartitionLabel"] = running ? running->label : "";
  doc["runningPartitionAddress"] = running ? running->address : 0;
  doc["runningPartitionSize"] = running ? running->size : 0;
  doc["runningPartitionSubtype"] = running ? running->subtype : -1;
  doc["nextUpdatePartitionLabel"] = nextUpdate ? nextUpdate->label : "";
  doc["nextUpdatePartitionAddress"] = nextUpdate ? nextUpdate->address : 0;
  doc["nextUpdatePartitionSize"] = nextUpdate ? nextUpdate->size : 0;
  doc["nextUpdatePartitionSubtype"] = nextUpdate ? nextUpdate->subtype : -1;

  doc["dataSource"] = dataSource;
  doc["dataSourceLabel"] = dataSourceLabel(dataSource);
  bool screenOff = isScreenOff();
  doc["screenOff"] = screenOff;
  doc["screen"] = static_cast<uint8_t>(currentScreen);
  doc["screenLabel"] = screenOff ? "Screen Off" : screenModeLabel(currentScreen);

  doc["temp"] = dispTemp;
  doc["humidity"] = humidityValue;
  doc["conditions"] = conditionsValue;
  doc["time"] = String(chr_t_hour) + ":" + String(chr_t_minute) + ":" + String(chr_t_second);
  doc["locationLat"] = noaaLatitude;
  doc["locationLon"] = noaaLongitude;
  doc["weatherUpdatedEpoch"] = weatherUpdatedEpoch;
  doc["weatherUpdated"] = formatEpochLocalTime(weatherUpdatedEpoch);

  const float indoorCal = currentIndoorTemperatureC();
  if (!isnan(indoorCal)) {
    doc["indoorTemp"] = fmtTemp(indoorCal, 1);
    doc["indoorTempRaw"] = indoorCal;
    doc["indoorTempSensor"] = currentIndoorTemperatureSensorC();
  }
  const float indoorHumCal = currentIndoorHumidityPercent();
  if (!isnan(indoorHumCal)) {
    doc["indoorHumidity"] = String(static_cast<int>(indoorHumCal + 0.5f)) + "%";
    doc["indoorHumidityRaw"] = indoorHumCal;
    doc["indoorHumiditySensor"] = currentIndoorHumiditySensorPercent();
  }
  if (!isnan(aht20_temp)) {
    const float ahtTempCal = aht20_temp + tempOffset;
    doc["ahtTemp"] = fmtTemp(ahtTempCal, 1);
    doc["ahtTempRaw"] = ahtTempCal;
    doc["ahtTempSensor"] = aht20_temp;
  }
  if (!isnan(aht20_hum)) {
    float ahtHumidityCal = aht20_hum + static_cast<float>(humOffset);
    if (ahtHumidityCal < 0.0f) ahtHumidityCal = 0.0f;
    if (ahtHumidityCal > 100.0f) ahtHumidityCal = 100.0f;
    doc["ahtHumidity"] = String(static_cast<int>(ahtHumidityCal + 0.5f)) + "%";
    doc["ahtHumidityRaw"] = ahtHumidityCal;
    doc["ahtHumiditySensor"] = aht20_hum;
  }
  doc["indoorTempSource"] = currentIndoorTemperatureSourceLabel();
  doc["indoorHumiditySource"] = currentIndoorHumiditySourceLabel();
  doc["airSensorSource"] = activeAirSensorLongName();
  doc["co2Label"] = airSensorCo2Label();
  if (currentAirCo2Ppm() > 0) {
    if (airSensorUsesEstimatedCo2())
      doc["eco2"] = currentAirCo2Ppm();
    else
      doc["co2"] = currentAirCo2Ppm();
  }
  if (currentAirTvocPpb() >= 0) {
    doc["tvoc"] = currentAirTvocPpb();
  }
  if (currentAirQualityIndex() >= 0) {
    doc["airQualityIndex"] = currentAirQualityIndex();
  }

  if (!isnan(bmp280_pressure)) {
    doc["pressure"] = fmtPress(bmp280_pressure, 1);
    doc["pressureRaw"] = bmp280_pressure;
  }

  const IndoorDerivedState indoorDerived = buildIndoorDerivedState();
  if (indoorDerived.eqi >= 0)
    doc["indoorEqi"] = indoorDerived.eqi;
  doc["indoorBand"] = indoorBandLabel(indoorDerived.overallBand);
  doc["indoorFreshness"] = indoorDerived.freshness;
  doc["indoorSummary"] = indoorDerived.summary;
  doc["indoorAction"] = indoorDerived.action;
  doc["indoorTrend"] = indoorDerived.trend;
  doc["indoorSensorStatus"] = indoorDerived.sensorStatus;
  if (indoorDerived.sensorDetail.length())
    doc["indoorSensorDetail"] = indoorDerived.sensorDetail;
  else
    doc["indoorSensorDetail"] = nullptr;
  doc["indoorSensorAgeSec"] = indoorDerived.sensorAgeSec;
  if (isfinite(indoorDerived.co2SlopePpmPerHour))
    doc["co2SlopePpmPerHour"] = serialized(String(indoorDerived.co2SlopePpmPerHour, 1));
  else
    doc["co2SlopePpmPerHour"] = nullptr;
  if (isfinite(indoorDerived.co2Delta30m))
    doc["co2Delta30m"] = serialized(String(indoorDerived.co2Delta30m, 0));
  else
    doc["co2Delta30m"] = nullptr;

  String payload;
  serializeJson(doc, payload);
  return payload;
}

static String buildValidationErrorPayload(JsonObject fieldErrors)
{
  JsonDocument doc(wxv::memory::psramJsonAllocator());
  doc["ok"] = false;
  doc["error"] = "validation_failed";
  JsonObject out = doc["fieldErrors"].to<JsonObject>();
  for (JsonPair pair : fieldErrors)
    out[pair.key().c_str()] = pair.value().as<const char *>();

  return serializeJsonToReservedString(doc);
}

bool handleAppApiRequest(const String &method, const String &path, const String &requestBody, AppApiResponse &response)
{
  String normalizedMethod = method;
  normalizedMethod.trim();
  normalizedMethod.toUpperCase();

  String normalizedPath = path;
  normalizedPath.trim();
  if (normalizedPath.isEmpty())
    return false;

  if (normalizedMethod == "GET")
  {
    if (normalizedPath == "/status.json")
    {
      setAppApiJsonBody(response, 200, buildStatusJsonPayload());
      return true;
    }
    if (normalizedPath == "/timezones.json")
    {
      JsonDocument doc(wxv::memory::psramJsonAllocator());
      JsonArray arr = doc.to<JsonArray>();
      const size_t count = timezoneCount();
      for (size_t i = 0; i < count; ++i)
      {
        const TimezoneInfo &info = timezoneInfoAt(i);
        JsonObject o = arr.add<JsonObject>();
        o["id"] = info.id;
        o["city"] = info.city;
        o["country"] = info.country;
        o["offset"] = info.offsetMinutes;
        o["label"] = timezoneLabelAt(i);
        o["supportsDst"] = timezoneSupportsDst(i);
      }
      String payloadJson;
      serializeJson(doc, payloadJson);
      setAppApiJsonBody(response, 200, payloadJson);
      return true;
    }
    if (normalizedPath == "/time.json")
    {
      JsonDocument doc(wxv::memory::psramJsonAllocator());
      doc["epoch"] = (long)currentEpoch();
      doc["tzOffset"] = tzOffset;
      doc["tzStdOffset"] = tzStandardOffset;
      doc["tzName"] = timezoneIsCustom() ? "" : currentTimezoneId();
      doc["tzAutoDst"] = tzAutoDst;
      const int currentIdx = timezoneCurrentIndex();
      const bool hasSelection = currentIdx >= 0;
      if (hasSelection)
      {
        doc["tzLabel"] = timezoneLabelAt(static_cast<size_t>(currentIdx));
        doc["tzSupportsDst"] = timezoneSupportsDst(static_cast<size_t>(currentIdx));
      }
      else
      {
        doc["tzLabel"] = "Custom Offset";
        doc["tzSupportsDst"] = false;
      }
      doc["dateFmt"] = dateFmt;
      doc["ntpServer"] = ntpServerHost;
      doc["ntpPreset"] = ntpServerPreset;
      String payloadJson;
      serializeJson(doc, payloadJson);
      setAppApiJsonBody(response, 200, payloadJson);
      return true;
    }
    if (normalizedPath == "/worldtime.json")
    {
      JsonDocument doc(wxv::memory::psramJsonAllocator());
      JsonArray ids = doc["ids"].to<JsonArray>();
      JsonArray selections = doc["selections"].to<JsonArray>();
      const size_t count = worldTimeSelectionCount();
      for (size_t i = 0; i < count; ++i)
      {
        const int tzIndex = worldTimeSelectionAt(i);
        if (tzIndex < 0 || tzIndex >= static_cast<int>(timezoneCount()))
          continue;
        const TimezoneInfo &tz = timezoneInfoAt(static_cast<size_t>(tzIndex));
        ids.add(tz.id);
        JsonObject item = selections.add<JsonObject>();
        item["id"] = tz.id;
        item["index"] = tzIndex;
        item["city"] = tz.city;
        item["label"] = timezoneLabelAt(static_cast<size_t>(tzIndex));
      }
      doc["autoCycle"] = worldTimeAutoCycleEnabled();
      JsonArray customCities = doc["customCities"].to<JsonArray>();
      for (size_t i = 0; i < worldTimeCustomCityCount(); ++i)
      {
        WorldTimeCustomCity city;
        if (!worldTimeGetCustomCity(i, city))
          continue;
        JsonObject c = customCities.add<JsonObject>();
        c["name"] = city.name;
        c["lat"] = city.lat;
        c["lon"] = city.lon;
        c["enabled"] = city.enabled;
        c["tzIndex"] = city.tzIndex;
        if (city.tzIndex >= 0 && city.tzIndex < static_cast<int>(timezoneCount()))
        {
          c["tzId"] = timezoneInfoAt(static_cast<size_t>(city.tzIndex)).id;
          c["tzLabel"] = timezoneLabelAt(static_cast<size_t>(city.tzIndex));
        }
      }
      doc["count"] = selections.size();
      String payloadJson;
      serializeJson(doc, payloadJson);
      setAppApiJsonBody(response, 200, payloadJson);
      return true;
    }
    if (normalizedPath == "/api/app/state")
    {
      refreshAppRuntimeState();
      setAppApiJsonBody(response, 200, buildAppStateJson(g_appRuntime));
      return true;
    }
    if (normalizedPath == "/api/app/dashboard")
    {
      refreshAppRuntimeState();
      setAppApiJsonBody(response, 200, buildAppDashboardJson(g_appRuntime));
      return true;
    }
    if (normalizedPath == "/api/app/alerts")
    {
      refreshAppRuntimeState();
      setAppApiJsonBody(response, 200, buildAppAlertsJson(g_appRuntime));
      return true;
    }
    if (normalizedPath == "/api/app/lightning")
    {
      refreshAppRuntimeState();
      setAppApiJsonBody(response, 200, buildAppLightningJson(g_appRuntime));
      return true;
    }
    if (normalizedPath == "/api/app/device")
    {
      refreshAppRuntimeState();
      setAppApiJsonBody(response, 200, buildAppDeviceJson(g_appRuntime));
      return true;
    }
    if (normalizedPath == "/api/app/settings")
    {
      setAppApiJsonBody(response, 200, buildAppSettingsJson(nullptr));
      return true;
    }
    if (normalizedPath.startsWith("/api/app/settings/"))
    {
      String section = normalizedPath.substring(strlen("/api/app/settings/"));
      if (!isKnownAppSettingsSection(section.c_str()))
        return false;
      setAppApiJsonBody(response, 200, buildAppSettingsJson(section.c_str()));
      return true;
    }
    return false;
  }

  if (normalizedMethod != "POST")
    return false;

  if (normalizedPath == "/api/app/remote")
  {
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    if (deserializeJson(doc, requestBody) != DeserializationError::Ok)
    {
      setAppApiJsonBody(response, 400, "{\"ok\":false,\"error\":\"invalid_json\"}");
      return true;
    }

    String button = doc["button"].as<String>();
    button.trim();
    if (button.isEmpty())
    {
      setAppApiJsonBody(response, 400, "{\"ok\":false,\"error\":\"missing button\"}");
      return true;
    }
    if (!enqueueAppButton(button))
    {
      setAppApiJsonBody(response, 503, "{\"ok\":false,\"error\":\"busy or invalid button\"}");
      return true;
    }

      JsonDocument resp(wxv::memory::psramJsonAllocator());
      resp["ok"] = true;
      resp["button"] = button;
      resp["queued"] = true;
      setAppApiJsonBody(response, 200, serializeJsonToReservedString(resp));
    return true;
  }

  if (normalizedPath == "/api/app/action")
  {
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    if (deserializeJson(doc, requestBody) != DeserializationError::Ok)
    {
      setAppApiJsonBody(response, 400, "{\"ok\":false,\"error\":\"invalid_json\"}");
      return true;
    }

    String action = doc["action"].as<String>();
    action.trim();
    action.toLowerCase();

    bool ok = false;
    bool queued = false;
    String allSettingsSnapshot = buildAppSettingsJson(nullptr);
    if (action == "sync_ntp")
    {
      ok = true;
      queued = queueNtpSyncTask();
    }
    else if (action == "refresh_alerts")
    {
      NoaaManualFetchResult result = requestNoaaManualFetch();
      ok = (result == NOAA_MANUAL_FETCH_STARTED || result == NOAA_MANUAL_FETCH_BUSY);
      queued = (result == NOAA_MANUAL_FETCH_STARTED);
    }
    else if (action == "reboot")
    {
      scheduleDeferredReboot(150);
      ok = true;
      queued = true;
    }
    else if (action == "reconnect_wifi")
    {
      wifiMarkManualConnect();
      ok = startBackgroundWifiReconnect(isAccessPointActive());
      queued = ok;
    }
    else if (action == "save_settings")
    {
      saveAllSettings();
      saveWorldTimeSettings();
      refreshAppRuntimeState(true);
      ok = true;
    }
    else if (action == "restore_defaults")
    {
      g_webPendingQuickRestore = true;
      broadcastAppSettingsUpdate("all");
      ok = true;
      queued = true;
    }
    JsonDocument resp(wxv::memory::psramJsonAllocator());
    resp["ok"] = ok;
    resp["action"] = action;
    resp["queued"] = queued;
    if (!ok)
      resp["error"] = "unsupported action";
    setAppApiJsonBody(response, ok ? 200 : 400, serializeJsonToReservedString(resp));
    if (ok && action == "save_settings" && buildAppSettingsJson(nullptr) != allSettingsSnapshot)
      broadcastAppSettingsUpdate("all");
    return true;
  }

  if (normalizedPath == "/api/app/settings")
  {
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    if (deserializeJson(doc, requestBody) != DeserializationError::Ok || !doc.is<JsonObject>())
    {
      setAppApiJsonBody(response, 400, "{\"ok\":false,\"error\":\"invalid_json\"}");
      return true;
    }

    JsonDocument errorsDoc(wxv::memory::psramJsonAllocator());
    JsonObject allErrors = errorsDoc.to<JsonObject>();
    AppSettingsDirtyFlags dirty;
    JsonObjectConst root = doc.as<JsonObjectConst>();
    AppSettingsSnapshot snapshots[kAppSettingsSectionCount];
    size_t snapshotCount = 0;
    for (JsonPairConst pair : root)
    {
      const char *section = pair.key().c_str();
      if (!isKnownAppSettingsSection(section))
        continue;

      bool alreadyCaptured = false;
      for (size_t i = 0; i < snapshotCount; ++i)
      {
        if (strcmp(snapshots[i].section, section) == 0)
        {
          alreadyCaptured = true;
          break;
        }
      }
      if (!alreadyCaptured && snapshotCount < kAppSettingsSectionCount)
        snapshots[snapshotCount++] = captureAppSettingsSnapshot(section);

      JsonDocument sectionErrorsDoc(wxv::memory::psramJsonAllocator());
      JsonObject sectionErrors = sectionErrorsDoc.to<JsonObject>();
      applyAppSettingsSection(section, pair.value(), sectionErrors, dirty);
      if (sectionErrors.size() != 0)
      {
        JsonObject out = allErrors[section].to<JsonObject>();
        for (JsonPair item : sectionErrors)
          out[item.key().c_str()] = item.value().as<const char *>();
      }
    }

    if (allErrors.size() != 0)
    {
      JsonDocument resp(wxv::memory::psramJsonAllocator());
      resp["ok"] = false;
      resp["error"] = "validation_failed";
      JsonObject out = resp["fieldErrors"].to<JsonObject>();
      for (JsonPair pair : allErrors)
      {
        JsonObject sectionOut = out[pair.key().c_str()].to<JsonObject>();
        for (JsonPairConst item : pair.value().as<JsonObjectConst>())
          sectionOut[item.key().c_str()] = item.value().as<const char *>();
      }
      setAppApiJsonBody(response, 400, serializeJsonToReservedString(resp));
      return true;
    }

    persistAppSettingsChanges(dirty);
    refreshAppRuntimeState(true);
    broadcastChangedAppSettingsSections(snapshots, snapshotCount, true);
    setAppApiJsonBody(response, 200, "{\"ok\":true,\"saved\":true,\"applied\":true}");
    return true;
  }

  if (normalizedPath.startsWith("/api/app/settings/"))
  {
    String section = normalizedPath.substring(strlen("/api/app/settings/"));
    if (!isKnownAppSettingsSection(section.c_str()))
      return false;

    JsonDocument doc(wxv::memory::psramJsonAllocator());
    if (deserializeJson(doc, requestBody) != DeserializationError::Ok || !doc.is<JsonObject>())
    {
      setAppApiJsonBody(response, 400, "{\"ok\":false,\"error\":\"invalid_json\"}");
      return true;
    }

    JsonDocument errorDoc(wxv::memory::psramJsonAllocator());
    JsonObject fieldErrors = errorDoc.to<JsonObject>();
    AppSettingsDirtyFlags dirty;
    AppSettingsSnapshot snapshot = captureAppSettingsSnapshot(section.c_str());
    applyAppSettingsSection(section.c_str(), doc.as<JsonObjectConst>(), fieldErrors, dirty);
    if (fieldErrors.size() != 0)
    {
      setAppApiJsonBody(response, 400, buildValidationErrorPayload(fieldErrors));
      return true;
    }

    persistAppSettingsChanges(dirty);
    refreshAppRuntimeState(true);
    broadcastChangedAppSettingsSections(&snapshot, 1, false);

    JsonDocument resp(wxv::memory::psramJsonAllocator());
    resp["ok"] = true;
    resp["saved"] = true;
    resp["applied"] = true;
    resp["section"] = section;
    setAppApiJsonBody(response, 200, serializeJsonToReservedString(resp));
    return true;
  }

  return false;
}

static String formatUptime(unsigned long seconds)
{
  unsigned long days = seconds / 86400UL;
  seconds %= 86400UL;
  unsigned int hours = seconds / 3600UL;
  seconds %= 3600UL;
  unsigned int minutes = seconds / 60UL;
  unsigned int secs = seconds % 60UL;

  char buffer[40];
  if (days > 0)
    snprintf(buffer, sizeof(buffer), "%lu d %02u:%02u:%02u", days, hours, minutes, secs);
  else
    snprintf(buffer, sizeof(buffer), "%02u:%02u:%02u", hours, minutes, secs);
  return String(buffer);
}

static const char *dataSourceLabel(int value)
{
  switch (value)
  {
  case 0:
    return "Open Weather Map";
  case 1:
    return "WeatherFlow Tempest";
  case 2:
    return "Offline";
  case 3:
    return "Open-Meteo";
  default:
    return "Unknown";
  }
}

static const char *screenModeLabel(ScreenMode mode)
{
  switch (mode)
  {
  case SCREEN_CLOCK:
    return "Clock";
  case SCREEN_WORLD_CLOCK:
    return "World Clock";
  case SCREEN_MP3_PLAYER:
    return "MP3 Player";
  case SCREEN_MP3_BROWSER:
    return "MP3 Browser";
  case SCREEN_ASTRONOMY:
#if WXV_ENABLE_ASTRONOMY
    return "Astronomy";
#else
    return "Astronomy (disabled)";
#endif
  case SCREEN_SKY_BRIEF:
#if WXV_ENABLE_SKY_BRIEF
    return "Sky Brief";
#else
    return "Sky Brief (disabled)";
#endif
  case SCREEN_OWM:
    return "Forecast (OWM)";
  case SCREEN_UDP_DATA:
      return "UDP Live Weather";
  case SCREEN_LIGHTNING:
      return "Lightning";
  case SCREEN_UDP_FORECAST:
    return "UDP Forecast";
  case SCREEN_WIND_DIR:
    return "Wind Direction";
  case SCREEN_ENV_INDEX:
    return "Air Quality";
  case SCREEN_INDOOR_ENV:
    return "Indoor Environment";
  case SCREEN_INDOOR_AIR:
    return "Indoor Air";
  case SCREEN_INDOOR_STATUS:
    return "Indoor Status";
  case SCREEN_TEMP_HISTORY:
  case SCREEN_HUM_HISTORY:
  case SCREEN_CO2_HISTORY:
  case SCREEN_BARO_HISTORY:
    return "24 Hours";
  case SCREEN_CONDITION_SCENE:
    return "Weather Scene";
  case SCREEN_CURRENT:
    return "Current Conditions";
  case SCREEN_HOURLY:
    return "Hourly Forecast";
  case SCREEN_FORECAST_SUMMARY:
    return "Forecast Summary";
  case SCREEN_NOAA_ALERT:
    return "NOAA Alerts";
  default:
    return "Info Screen";
  }
}

static IRCodes::WxKey irKeyForButton(String btn)
{
  btn.trim();
  btn.toLowerCase();
  if (btn.length() == 0)
    return IRCodes::WxKey::Unknown;

  if (btn == "up")
    return IRCodes::WxKey::Up;
  if (btn == "down")
    return IRCodes::WxKey::Down;
  if (btn == "left")
    return IRCodes::WxKey::Left;
  if (btn == "right")
    return IRCodes::WxKey::Right;
  if (btn == "volup" || btn == "volumeup" || btn == "volume+" || btn == "vol+")
    return IRCodes::WxKey::VolumeUp;
  if (btn == "voldown" || btn == "volumedown" || btn == "volume-" || btn == "vol-")
    return IRCodes::WxKey::VolumeDown;
  if (btn == "select" || btn == "enter" || btn == "ok")
    return IRCodes::WxKey::Ok;
  if (btn == "menu" || btn == "setup" || btn == "cancel")
    return IRCodes::WxKey::Cancel;
  if (btn == "screen" || btn == "shutdown" || btn == "power")
    return IRCodes::WxKey::Screen;
  if (btn == "theme" || btn == "color")
    return IRCodes::WxKey::Theme;

  // allow raw hex codes prefixed with 0x or without
  if (btn.startsWith("0x"))
    btn.remove(0, 2);
  if (btn.length() > 0)
  {
    char *endptr = nullptr;
    uint32_t code = strtoul(btn.c_str(), &endptr, 16);
    if (endptr && *endptr == '\0')
      return IRCodes::mapLegacyCodeToKey(code);
  }

  return IRCodes::WxKey::Unknown;
}

static const char *wifiAuthLabel(wifi_auth_mode_t mode)
{
  switch (mode)
  {
  case WIFI_AUTH_OPEN:
    return "Open";
  case WIFI_AUTH_WEP:
    return "WEP";
  case WIFI_AUTH_WPA_PSK:
    return "WPA";
  case WIFI_AUTH_WPA2_PSK:
    return "WPA2";
  case WIFI_AUTH_WPA_WPA2_PSK:
    return "WPA/WPA2";
  case WIFI_AUTH_WPA2_ENTERPRISE:
    return "WPA2-Enterprise";
  case WIFI_AUTH_WPA3_PSK:
    return "WPA3";
  case WIFI_AUTH_WPA2_WPA3_PSK:
    return "WPA2/WPA3";
  case WIFI_AUTH_WAPI_PSK:
    return "WAPI";
  default:
    return "Unknown";
  }
}

// Always use RTC so web clock matches on-device display
static long currentEpoch()
{
  DateTime utcNow;
  if (rtcReady)
  {
    utcNow = rtc.now();
  }
  else
  {
    DateTime localNow;
    if (!getLocalDateTime(localNow))
    {
      DateTime fallback(2000, 1, 1, 0, 0, 0);
      return (long)fallback.unixtime();
    }
    utcNow = localToUtc(localNow);
  }
  updateTimezoneOffsetWithUtc(utcNow);
  return (long)utcNow.unixtime();
}

static String formatEpochLocalTime(uint32_t epoch)
{
  if (epoch == 0)
    return String("--");
  time_t rawTime = static_cast<time_t>(epoch);
  struct tm *ti = localtime(&rawTime);
  if (!ti)
    return String("--");
  char buf[22];
  strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", ti);
  return String(buf);
}

static void ntpSyncTask(void *param)
{
  (void)param;
  bool ok = syncTimeFromNTP();
  g_ntpSyncLastOk = ok;
  g_ntpSyncRunning = false;
  vTaskDelete(nullptr);
}

static bool queueNtpSyncTask()
{
  if (g_ntpSyncRunning)
  {
    return false;
  }

  g_ntpSyncRunning = true;
  g_ntpSyncLastOk = false;
  BaseType_t created = xTaskCreatePinnedToCore(
      ntpSyncTask,
      "wxv-ntp-sync",
      6144,
      nullptr,
      1,
      nullptr,
      0);
  if (created != pdPASS)
  {
    g_ntpSyncRunning = false;
    return false;
  }
  return true;
}

void webTick()
{
  g_appWs.cleanupClients(kMaxAppWsClients);
  appRuntimeBroadcastTick();

  if (g_webPendingReboot && static_cast<int32_t>(millis() - g_webRebootAtMs) >= 0)
  {
    g_webPendingReboot = false;
    g_rebootTaskScheduled = false;
    ESP.restart();
    return;
  }

  if (g_webPendingQuickRestore)
  {
    g_webPendingQuickRestore = false;
    quickRestore();
    return;
  }

  if (g_webPendingFactoryReset)
  {
    g_webPendingFactoryReset = false;
    factoryReset();
    return;
  }

}

bool webServerIsRunning()
{
  return webServerRunning;
}

void setupWebServer() {
  if (webServerRunning) {
    return;
  }
  if (!SPIFFS.begin(true)) {
    Serial.println("SPIFFS Mount Failed! Continuing without filesystem-backed web assets.");
  }

  Preferences appPrefs;
  if (appPrefs.begin("visionwx", true)) {
    g_appLightningEnabled = appPrefs.getBool("appLtngEn", true);
    appPrefs.end();
  }

  // ---------- JSON endpoints ----------
  // Place dynamic endpoints before the catch-all static handler so they aren't shadowed.
  server.on("/trend.json", HTTP_GET, [](AsyncWebServerRequest *req) {
    const auto &log = getSensorLog();
    // Cap payload to keep client/server responsive.
    // Optional query: /trend.json?limit=120
    constexpr size_t kDefaultTrendSamples = 200;
    constexpr size_t kMinTrendSamples = 20;
    constexpr size_t kMaxTrendSamples = 1000;
    size_t requestedSamples = kDefaultTrendSamples;
    if (req->hasParam("limit"))
    {
      String raw = req->getParam("limit")->value();
      long parsed = raw.toInt();
      if (parsed > 0)
      {
        requestedSamples = static_cast<size_t>(parsed);
      }
    }
    if (requestedSamples < kMinTrendSamples)
      requestedSamples = kMinTrendSamples;
    if (requestedSamples > kMaxTrendSamples)
      requestedSamples = kMaxTrendSamples;

    struct TrendChunkState
    {
      const SensorLogVector *logPtr = nullptr;
      size_t total = 0;
      size_t stride = 1;
      size_t nextIndex = 0;
      size_t emittedCount = 0;
      bool emitLastSample = false;
      bool sentLastSample = false;
      bool sentOpen = false;
      bool sentClose = false;
      String pending;
      size_t pendingOffset = 0;

      static void formatFloat(float value, uint8_t digits, char *out, size_t outLen)
      {
        if (isnan(value) || !isfinite(value))
        {
          snprintf(out, outLen, "null");
          return;
        }
        snprintf(out, outLen, "%.*f", digits, value);
      }

      void buildNextToken()
      {
        pending = "";
        pendingOffset = 0;

        if (!sentOpen)
        {
          pending = "[";
          sentOpen = true;
          return;
        }

        if (logPtr && total > 0 && nextIndex < total)
        {
          const SensorSample &s = (*logPtr)[nextIndex];
          nextIndex += stride;
          char tempBuf[24];
          char humBuf[24];
          char pressBuf[24];
          char luxBuf[24];
          char co2Buf[24];
          formatFloat(s.temp, 5, tempBuf, sizeof(tempBuf));
          formatFloat(s.hum, 5, humBuf, sizeof(humBuf));
          formatFloat(s.press, 3, pressBuf, sizeof(pressBuf));
          formatFloat(s.lux, 6, luxBuf, sizeof(luxBuf));
          if (isnan(s.co2) || !isfinite(s.co2) || s.co2 <= 0.0f)
            snprintf(co2Buf, sizeof(co2Buf), "null");
          else
            formatFloat(s.co2, 3, co2Buf, sizeof(co2Buf));

          char objBuf[220];
          snprintf(objBuf, sizeof(objBuf),
                   "%s{\"ts\":%lu,\"temp\":%s,\"hum\":%s,\"press\":%s,\"lux\":%s,\"co2\":%s}",
                   (emittedCount == 0) ? "" : ",",
                   static_cast<unsigned long>(s.ts),
                   tempBuf,
                   humBuf,
                   pressBuf,
                   luxBuf,
                   co2Buf);
          pending = objBuf;
          ++emittedCount;
          return;
        }

        if (logPtr && total > 0 && emitLastSample && !sentLastSample)
        {
          const SensorSample &s = (*logPtr)[total - 1];
          sentLastSample = true;
          char tempBuf[24];
          char humBuf[24];
          char pressBuf[24];
          char luxBuf[24];
          char co2Buf[24];
          formatFloat(s.temp, 5, tempBuf, sizeof(tempBuf));
          formatFloat(s.hum, 5, humBuf, sizeof(humBuf));
          formatFloat(s.press, 3, pressBuf, sizeof(pressBuf));
          formatFloat(s.lux, 6, luxBuf, sizeof(luxBuf));
          if (isnan(s.co2) || !isfinite(s.co2) || s.co2 <= 0.0f)
            snprintf(co2Buf, sizeof(co2Buf), "null");
          else
            formatFloat(s.co2, 3, co2Buf, sizeof(co2Buf));

          char objBuf[220];
          snprintf(objBuf, sizeof(objBuf),
                   "%s{\"ts\":%lu,\"temp\":%s,\"hum\":%s,\"press\":%s,\"lux\":%s,\"co2\":%s}",
                   (emittedCount == 0) ? "" : ",",
                   static_cast<unsigned long>(s.ts),
                   tempBuf,
                   humBuf,
                   pressBuf,
                   luxBuf,
                   co2Buf);
          pending = objBuf;
          ++emittedCount;
          return;
        }

        if (!sentClose)
        {
          pending = "]";
          sentClose = true;
          return;
        }
      }

      size_t fill(uint8_t *buffer, size_t maxLen)
      {
        if (maxLen == 0)
          return 0;

        size_t written = 0;
        while (written < maxLen)
        {
          if (pendingOffset >= pending.length())
          {
            buildNextToken();
            if (pending.length() == 0)
              break;
          }

          size_t remaining = pending.length() - pendingOffset;
          size_t room = maxLen - written;
          size_t chunk = (remaining < room) ? remaining : room;
          memcpy(buffer + written, pending.c_str() + pendingOffset, chunk);
          pendingOffset += chunk;
          written += chunk;
        }
        return written;
      }
    };

    auto state = std::make_shared<TrendChunkState>();
    state->logPtr = &log;
    state->total = log.size();
    if (state->total > 0 && requestedSamples > 0)
    {
      state->stride = (state->total + requestedSamples - 1) / requestedSamples; // ceil
      if (state->stride < 1)
        state->stride = 1;
      state->emitLastSample = ((state->total - 1) % state->stride) != 0;
    }

    AsyncWebServerResponse *res = req->beginChunkedResponse(
        "application/json",
        [state](uint8_t *buffer, size_t maxLen, size_t index) -> size_t
        {
          (void)index;
          return state->fill(buffer, maxLen);
        });
    req->send(res);
  });

  // Browser UI registration
#if WEB_UI_MODE == WEB_UI_FULL
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendEmbeddedAssetByPath(req, "/index.html");
  });
  server.on("/index.html", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendEmbeddedAssetByPath(req, "/index.html");
  });
  server.on("/config.html", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendEmbeddedAssetByPath(req, "/config.html");
  });
  server.on("/status.html", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendEmbeddedAssetByPath(req, "/status.html");
  });
  server.on("/ota.html", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendEmbeddedAssetByPath(req, "/ota.html");
  });
  server.on("/storage.html", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendEmbeddedAssetByPath(req, "/storage.html");
  });
  server.on("/style.css", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendEmbeddedAssetByPath(req, "/style.css");
  });
  server.on("/script.js", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendEmbeddedAssetByPath(req, "/script.js");
  });
  server.on("/ota", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendEmbeddedAssetByPath(req, "/ota.html");
  });
  server.on("/storage", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendEmbeddedAssetByPath(req, "/storage.html");
  });
#elif WEB_UI_MODE == WEB_UI_MINIMAL
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendMinimalPage(req, kMinimalHomePage, kMinimalHomePage2);
  });

  server.on("/network", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendMinimalPage(req, kMinimalNetworkPage, kMinimalNetworkPage2);
  });

  server.on("/diagnostics", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendMinimalPage(req, kMinimalDiagnosticsPage, kMinimalDiagnosticsPage2);
  });

  server.on("/status", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendMinimalPage(req, kMinimalDiagnosticsPage, kMinimalDiagnosticsPage2);
  });

  server.on("/ota", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendMinimalPage(req, kMinimalOtaPage, kMinimalOtaPage2);
  });

  server.on("/storage", HTTP_GET, [](AsyncWebServerRequest *req) {
    sendMinimalPage(req, kMinimalStoragePage, kMinimalStoragePage2);
  });
#endif

  server.on("/status.json", HTTP_GET, [](AsyncWebServerRequest *req) {
      static String cachedPayload;
      static uint32_t cacheBuiltAt = 0;
      uint32_t now = millis();
      bool refreshCache = cachedPayload.isEmpty() || static_cast<uint32_t>(now - cacheBuiltAt) >= 2000u;
      if (refreshCache) {
        cachedPayload = buildStatusJsonPayload();
        cacheBuiltAt = now;
      }

    AsyncWebServerResponse *res = req->beginResponse(200, "application/json", cachedPayload);
    res->addHeader("Cache-Control", "no-store, max-age=0");
    req->send(res);
  });

  server.on("/status-brief.json", HTTP_GET, [](AsyncWebServerRequest *req) {
    static String cachedPayload;
    static uint32_t cacheBuiltAt = 0;
    uint32_t now = millis();
    bool refreshCache = cachedPayload.isEmpty() || static_cast<uint32_t>(now - cacheBuiltAt) >= 5000u;
    if (refreshCache) {
      JsonDocument doc(wxv::memory::psramJsonAllocator());
      uint32_t weatherUpdatedEpoch = 0;

      String dispTemp;
      if (isDataSourceForecastModel()) {
        dispTemp = fmtTemp(currentCond.temp, 0);
        weatherUpdatedEpoch = currentCond.time;
      } else {
        dispTemp = fmtTemp(atof(str_Temp.c_str()), 0);
      }

      doc["wifiSSID"] = WiFi.SSID();
      doc["ip"] = WiFi.localIP().toString();
      doc["temp"] = dispTemp;
      doc["humidity"] = (isDataSourceForecastModel() && currentCond.humidity >= 0)
        ? String(currentCond.humidity)
        : str_Humd;
      doc["time"] = String(chr_t_hour) + ":" + String(chr_t_minute) + ":" + String(chr_t_second);
      doc["locationLat"] = noaaLatitude;
      doc["locationLon"] = noaaLongitude;
      doc["weatherUpdatedEpoch"] = weatherUpdatedEpoch;
      doc["weatherUpdated"] = formatEpochLocalTime(weatherUpdatedEpoch);

      int currentIdx = timezoneCurrentIndex();
      if (currentIdx >= 0) {
        doc["tzLabel"] = timezoneLabelAt(static_cast<size_t>(currentIdx));
      } else {
        doc["tzLabel"] = "Custom Offset";
      }
      doc["tzOffset"] = tzOffset;

      cachedPayload = "";
      serializeJson(doc, cachedPayload);
      cacheBuiltAt = now;
    }

    AsyncWebServerResponse *res = req->beginResponse(200, "application/json", cachedPayload);
    res->addHeader("Cache-Control", "no-store, max-age=0");
    req->send(res);
  });

  server.on("/wifi/scan", HTTP_GET, [](AsyncWebServerRequest *req) {
    bool includeHidden = false;
    if (req->hasParam("hidden"))
    {
      String hiddenParam = req->getParam("hidden")->value();
      includeHidden = hiddenParam.toInt() != 0;
    }

    bool wifiConnected = (WiFi.status() == WL_CONNECTED);
    bool apActive = isAccessPointActive();
    wifi_mode_t prevMode = WiFi.getMode();
    bool restoreMode = false;

    if (prevMode == WIFI_OFF)
    {
      WiFi.mode(apActive ? WIFI_AP_STA : WIFI_STA);
      restoreMode = true;
    }
    else if (prevMode == WIFI_AP && !wifiConnected)
    {
      WiFi.mode(WIFI_AP_STA);
      restoreMode = true;
    }

    if (!wifiConnected)
    {
      WiFi.disconnect(false, false);
    }

    bool startScan = !g_wifiScanPrimed || (g_wifiScanIncludeHidden != includeHidden);
    if (startScan)
    {
      WiFi.scanDelete();
      WiFi.scanNetworks(true, includeHidden);
      g_wifiScanPrimed = true;
      g_wifiScanIncludeHidden = includeHidden;
    }

    int found = WiFi.scanComplete();
    if (found == WIFI_SCAN_FAILED)
    {
      WiFi.scanDelete();
      WiFi.scanNetworks(true, includeHidden);
      found = 0;
    }
    bool scanning = (found == WIFI_SCAN_RUNNING || found == -1);
    if (found < 0)
      found = 0;

    JsonDocument doc(wxv::memory::psramJsonAllocator());
    JsonArray arr = doc["networks"].to<JsonArray>();
    const int MAX_NETWORKS = 25;
    int emitted = 0;
    for (int i = 0; i < found && emitted < MAX_NETWORKS; ++i)
    {
      String ssid = WiFi.SSID(i);
      ssid.trim();
      if (ssid.isEmpty())
        continue;

      JsonObject net = arr.add<JsonObject>();
      net["ssid"] = ssid;
      net["bssid"] = WiFi.BSSIDstr(i);
      net["channel"] = WiFi.channel(i);
      net["rssi"] = WiFi.RSSI(i);
      wifi_auth_mode_t auth = WiFi.encryptionType(i);
      net["auth"] = static_cast<uint8_t>(auth);
      net["security"] = wifiAuthLabel(auth);
      net["secure"] = (auth != WIFI_AUTH_OPEN);
      emitted++;
    }
    doc["count"] = emitted;
    doc["scanning"] = scanning;
    doc["connected"] = wifiConnected;
    if (wifiConnected)
    {
      doc["connectedSSID"] = WiFi.SSID();
      doc["ip"] = WiFi.localIP().toString();
    }
    doc["apActive"] = apActive;
    if (apActive)
    {
      doc["apSSID"] = getAccessPointSSID();
      doc["apIP"] = getAccessPointIP().toString();
    }
    doc["timestamp"] = millis();

    if (!scanning)
    {
      WiFi.scanDelete();
    }
    if (restoreMode)
    {
      WiFi.mode(prevMode);
    }

    AsyncResponseStream *res = req->beginResponseStream("application/json");
    serializeJson(doc, *res);
    req->send(res);
  });

  server.on("/api/app/storage/list", HTTP_GET, [](AsyncWebServerRequest *req) {
    String requestedPath = req->hasParam("path") ? req->getParam("path")->value() : "/";
    String path;
    if (!normalizeStoragePath(requestedPath, path))
    {
      sendJsonMessage(req, 400, false, "Invalid path.");
      return;
    }

    if (!ensureStorageMounted())
    {
      sendJsonMessage(req, 503, false, wxv::storage::lastStatus());
      return;
    }

    File dir = SD.open(path.c_str(), FILE_READ);
    if (!dir)
    {
      sendJsonMessage(req, 404, false, "Path not found.");
      return;
    }
    if (!dir.isDirectory())
    {
      dir.close();
      sendJsonMessage(req, 400, false, "Path is not a directory.");
      return;
    }

    JsonDocument doc(wxv::memory::psramJsonAllocator());
    doc["ok"] = true;
    doc["mounted"] = true;
    doc["path"] = path;
    doc["parent"] = storageParentPath(path);
    doc["cardType"] = wxv::storage::cardTypeName();
    doc["totalBytes"] = SD.totalBytes();
    doc["usedBytes"] = SD.usedBytes();
    doc["freeBytes"] = (SD.totalBytes() >= SD.usedBytes()) ? (SD.totalBytes() - SD.usedBytes()) : 0;
    JsonArray entries = doc["entries"].to<JsonArray>();

    size_t count = 0;
    File entry = dir.openNextFile();
    while (entry)
    {
      if (count >= kMaxSdEntriesPerResponse)
      {
        doc["truncated"] = true;
        entry.close();
        break;
      }

      JsonObject item = entries.add<JsonObject>();
      item["name"] = entry.name();
      item["path"] = entry.path();
      item["isDir"] = entry.isDirectory();
      item["size"] = static_cast<uint64_t>(entry.size());
      ++count;
      entry.close();
      entry = dir.openNextFile();
    }
    dir.close();

    AsyncResponseStream *res = req->beginResponseStream("application/json");
    res->addHeader("Cache-Control", "no-store, max-age=0");
    serializeJson(doc, *res);
    req->send(res);
  });

  server.on("/api/app/storage/file", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (!req->hasParam("path"))
    {
      sendJsonMessage(req, 400, false, "Missing path.");
      return;
    }

    String path;
    if (!normalizeStoragePath(req->getParam("path")->value(), path))
    {
      sendJsonMessage(req, 400, false, "Invalid path.");
      return;
    }

    if (!ensureStorageMounted())
    {
      sendJsonMessage(req, 503, false, wxv::storage::lastStatus());
      return;
    }
    if (!wxv::storage::exists(path.c_str()))
    {
      sendJsonMessage(req, 404, false, "File not found.");
      return;
    }
    if (storagePathIsDirectory(path))
    {
      sendJsonMessage(req, 400, false, "Path is a directory.");
      return;
    }

    req->send(SD, path.c_str(), storageContentType(path), req->hasParam("download"));
  });

  server.on("/api/app/storage/mkdir", HTTP_POST, [](AsyncWebServerRequest *req) {
    if (!req->hasParam("path"))
    {
      sendJsonMessage(req, 400, false, "Missing path.");
      return;
    }

    String path;
    if (!normalizeStoragePath(req->getParam("path")->value(), path) || path == "/")
    {
      sendJsonMessage(req, 400, false, "Invalid path.");
      return;
    }

    if (!ensureStorageMounted())
    {
      sendJsonMessage(req, 503, false, wxv::storage::lastStatus());
      return;
    }

    if (wxv::storage::exists(path.c_str()))
    {
      sendJsonMessage(req, 409, false, "Path already exists.");
      return;
    }

    if (!wxv::storage::mkdir(path.c_str()))
    {
      sendJsonMessage(req, 500, false, "Create folder failed.");
      return;
    }

    sendJsonMessage(req, 200, true, "Folder created.");
  });

  server.on("/api/app/storage/delete", HTTP_POST, [](AsyncWebServerRequest *req) {
    if (!req->hasParam("path"))
    {
      sendJsonMessage(req, 400, false, "Missing path.");
      return;
    }

    String path;
    if (!normalizeStoragePath(req->getParam("path")->value(), path) || path == "/")
    {
      sendJsonMessage(req, 400, false, "Invalid path.");
      return;
    }

    if (!ensureStorageMounted())
    {
      sendJsonMessage(req, 503, false, wxv::storage::lastStatus());
      return;
    }
    if (!wxv::storage::exists(path.c_str()))
    {
      sendJsonMessage(req, 404, false, "Path not found.");
      return;
    }

    const bool recursive = req->hasParam("recursive") && req->getParam("recursive")->value().toInt() != 0;
    bool ok = false;
    if (storagePathIsDirectory(path))
    {
      ok = recursive ? deleteStorageRecursive(path) : wxv::storage::rmdir(path.c_str());
    }
    else
    {
      ok = wxv::storage::remove(path.c_str());
    }

    if (!ok)
    {
      sendJsonMessage(req, 500, false, "Delete failed.");
      return;
    }

    sendJsonMessage(req, 200, true, "Deleted.");
  });

  server.on("/api/app/storage/upload", HTTP_POST,
    [](AsyncWebServerRequest *req) {
      SdUploadState *state = static_cast<SdUploadState *>(req->_tempObject);
      bool ok = state && state->error.isEmpty() && !state->path.isEmpty();
      if (!ok && state && !state->path.isEmpty())
      {
        wxv::storage::remove(state->path.c_str());
      }

      if (ok)
        sendJsonMessage(req, 200, true, "Upload complete.");
      else
        sendJsonMessage(req, 500, false, state ? state->error : String("Upload failed."));

      delete state;
      req->_tempObject = nullptr;
    },
    [](AsyncWebServerRequest *req, String filename, size_t index, uint8_t *data, size_t len, bool final) {
      SdUploadState *state = static_cast<SdUploadState *>(req->_tempObject);
      if (index == 0)
      {
        state = new (std::nothrow) SdUploadState();
        req->_tempObject = state;
        if (!state)
          return;

        if (!ensureStorageMounted())
        {
          state->error = wxv::storage::lastStatus();
          return;
        }

        String dir = req->hasParam("dir") ? req->getParam("dir")->value() : "/";
        String normalizedDir;
        String normalizedName;
        if (!normalizeStoragePath(dir, normalizedDir) || !normalizeStorageName(filename, normalizedName))
        {
          state->error = "Invalid upload path.";
          return;
        }
        if (!joinStoragePath(normalizedDir, normalizedName, state->path))
        {
          state->error = "Invalid upload target.";
          return;
        }
        if (wxv::storage::exists(state->path.c_str()) && storagePathIsDirectory(state->path))
        {
          state->error = "Target is a directory.";
          return;
        }
        if (wxv::storage::exists(state->path.c_str()))
          wxv::storage::remove(state->path.c_str());

        state->file = SD.open(state->path.c_str(), FILE_WRITE);
        if (!state->file)
        {
          state->error = "Open for write failed.";
          return;
        }
      }

      if (!state || !state->error.isEmpty())
        return;

      if (len > 0)
      {
        const size_t written = state->file.write(data, len);
        if (written != len)
        {
          state->error = "Write failed.";
          state->file.close();
          return;
        }
        state->written += written;
      }

      if (final && state->file)
      {
        state->file.close();
      }
    }
  );

#if WEB_UI_MODE == WEB_UI_FULL
  server.on("/ir", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (!req->hasParam("btn"))
    {
      req->send(400, "text/plain", "missing btn");
      return;
    }

    String btn = req->getParam("btn")->value();
    IRCodes::WxKey key = irKeyForButton(btn);
    if (key == IRCodes::WxKey::Unknown)
    {
      req->send(400, "text/plain", "unknown button");
      return;
    }

    if (!enqueueVirtualIRKey(key))
    {
      req->send(503, "text/plain", "busy");
      return;
    }

    req->send(204);
  });

  server.on("/screen", HTTP_GET, [](AsyncWebServerRequest *req) {
    bool requestedOff = false;
    bool requestedOn = false;
    bool toggled = false;

    if (req->hasParam("state"))
    {
      String state = req->getParam("state")->value();
      state.trim();
      state.toLowerCase();
      if (state == "off" || state == "0" || state == "false")
      {
        requestedOff = true;
      }
      else if (state == "on" || state == "1" || state == "true")
      {
        requestedOn = true;
      }
    }
    else if (req->hasParam("toggle"))
    {
      toggled = true;
    }

    bool before = isScreenOff();
    if (requestedOn)
    {
      setScreenOff(false);
    }
    else if (requestedOff)
    {
      setScreenOff(true);
    }
    else if (toggled)
    {
      toggleScreenPower();
    }

    bool after = isScreenOff();

    JsonDocument doc(wxv::memory::psramJsonAllocator());
    doc["screenOff"] = after;
    doc["state"] = after ? "off" : "on";
    doc["changed"] = (before != after);
    doc["brightness"] = currentPanelBrightness;

    String json;
    serializeJson(doc, json);
    req->send(200, "application/json", json);
  });
#endif

  server.on("/action/quick-restore", HTTP_POST, [](AsyncWebServerRequest *req) {
    g_webPendingQuickRestore = true;
    broadcastAppSettingsUpdate("all");
    req->send(202, "application/json", "{\"ok\":true,\"message\":\"Settings reset queued (Wi-Fi + logs kept).\"}");
  });

  server.on("/action/factory-reset", HTTP_POST, [](AsyncWebServerRequest *req) {
    g_webPendingFactoryReset = true;
    broadcastAppSettingsUpdate("all");
    req->send(202, "application/json", "{\"ok\":true,\"message\":\"Factory reset queued (erasing Wi-Fi + logs).\"}");
  });

  server.on("/action/reboot", HTTP_POST, [](AsyncWebServerRequest *req) {
    scheduleDeferredReboot(150);
    req->send(202, "application/json", "{\"ok\":true,\"message\":\"Reboot queued.\"}");
  });

#if WEB_UI_MODE == WEB_UI_FULL
  server.on("/action/learn-remote", HTTP_POST, [](AsyncWebServerRequest *req) {
    bool ok = startUniversalRemoteLearning();
    if (!ok) {
      req->send(409, "application/json", "{\"ok\":false,\"error\":\"Remote learning unavailable.\"}");
      return;
    }
    req->send(200, "application/json", "{\"ok\":true,\"message\":\"Remote learning started.\"}");
  });

  server.on("/action/clear-learned-remote", HTTP_POST, [](AsyncWebServerRequest *req) {
    bool ok = clearUniversalRemoteLearning();
    if (!ok) {
      req->send(409, "application/json", "{\"ok\":false,\"error\":\"No learned remote to clear.\"}");
      return;
    }
    req->send(200, "application/json", "{\"ok\":true,\"message\":\"Learned remote cleared.\"}");
  });

  server.on("/action/wifi-signal-test", HTTP_POST, [](AsyncWebServerRequest *req) {
    showWiFiSignalTest();
    req->send(200, "application/json", "{\"ok\":true,\"message\":\"WiFi signal test opened on device.\"}");
  });

  server.on("/action/preview-screens", HTTP_POST, [](AsyncWebServerRequest *req) {
    showScenePreviewModal();
    req->send(200, "application/json", "{\"ok\":true,\"message\":\"Preview screens opened on device.\"}");
  });
#endif

#if WEB_UI_MODE == WEB_UI_FULL
  server.on("/settings.json", HTTP_GET, [](AsyncWebServerRequest *req) {
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    doc["wifiSSID"]         = wifiSSID;
    doc["wifiPass"]         = wifiPass;
    unitsToJson(doc["units"].to<JsonObject>());
    doc["dayFormat"]        = dayFormat;
    doc["dataSource"]       = dataSource;
    doc["forecastSrc"]      = dataSource; // legacy field for older clients
    doc["autoRotate"]       = autoRotate;
    doc["autoRotateInterval"] = autoRotateInterval;
    doc["manualScreen"]     = manualScreen;
    doc["returnToDefaultSec"] = returnToDefaultSec;
    doc["theme"]            = theme;
    bool isAmbientMode = autoThemeAmbient;
    bool isScheduledMode = (!isAmbientMode && autoThemeSchedule);
    doc["autoThemeSchedule"]= isScheduledMode; // legacy field
    doc["autoThemeMode"]    = isAmbientMode ? 2 : (isScheduledMode ? 1 : 0);
    doc["dayThemeStart"]    = dayThemeStartMinutes;
    doc["nightThemeStart"]  = nightThemeStartMinutes;
    doc["themeLightThreshold"] = autoThemeLightThreshold;
    doc["brightness"]       = brightness;
    doc["autoBrightness"]   = autoBrightness;
      doc["scrollSpeed"]      = scrollSpeed;
      doc["scrollLevel"]      = scrollLevel;
      doc["splashDuration"]   = splashDurationSec;
      JsonObject forecastUi = doc["forecastUi"].to<JsonObject>();
      forecastUi["linesPerDay"] = forecastLinesPerDay;
      forecastUi["pauseMs"] = forecastPauseMs;
      forecastUi["iconSize"] = forecastIconSize;
      doc["customMsg"]        = customMsg;
      doc["speakerVolume"]    = speakerVolume;
      doc["notificationVolume"] = notificationVolume;
      doc["mp3Volume"]        = mp3Volume;
      doc["alarmVolume"]      = alarmVolume;
      doc["mp3Mode"]          = mp3PlayMode;
      doc["alarmSound"]       = alarmSoundMode;
    // Live sensor snapshot
    float luxNow = getLastRawLux();
    if (!isfinite(luxNow)) {
      luxNow = readBrightnessSensor();
    }
    doc["currentLux"] = luxNow;
    doc["lux"] = luxNow; // alias for status parity
    doc["owmCity"]          = owmCity;
    doc["owmCountryIndex"]  = owmCountryIndex;
    doc["owmCountryCustom"] = owmCountryCustom;
    doc["owmApiKey"]        = owmApiKey;
    doc["wfToken"]          = wfToken;
    doc["wfStationId"]      = wfStationId;
    doc["tempOffset"]       = dispTempOffset(tempOffset);
    doc["humOffset"]        = humOffset;
    doc["lightGain"]        = lightGain;
    doc["envAlertCo2Enabled"] = envAlertCo2Enabled;
    doc["envAlertCo2Threshold"] = envAlertCo2Threshold;
    doc["envAlertTempEnabled"] = envAlertTempEnabled;
    doc["envAlertTempThreshold"] = dispTemp(envAlertTempThresholdC);
    doc["envAlertHumidityEnabled"] = envAlertHumidityEnabled;
    doc["envAlertHumidityLowThreshold"] = envAlertHumidityLowThreshold;
    doc["envAlertHumidityHighThreshold"] = envAlertHumidityHighThreshold;
    doc["ntpServer"]        = ntpServerHost;
    doc["ntpPreset"]        = ntpServerPreset;
    JsonArray alarms = doc["alarms"].to<JsonArray>();
    for (int i = 0; i < 3; ++i)
    {
      JsonObject a = alarms.add<JsonObject>();
      a["enabled"] = alarmEnabled[i];
      a["hour"] = alarmHour[i];
      a["minute"] = alarmMinute[i];
      a["repeat"] = static_cast<uint8_t>(alarmRepeatMode[i]);
      a["weekDay"] = alarmWeeklyDay[i];
    }
    JsonObject noaa = doc["noaa"].to<JsonObject>();
    noaa["enabled"] = noaaAlertsEnabled;
    noaa["source"] = static_cast<uint8_t>(noaaFetchSource);
    noaa["lat"] = noaaLatitude;
    noaa["lon"] = noaaLongitude;
    AsyncResponseStream *res = req->beginResponseStream("application/json");
    serializeJson(doc, *res);
    req->send(res);
  });

  // ---------- POST /settings (chunk-safe) ----------
  server.on("/settings", HTTP_POST,
    [](AsyncWebServerRequest *req) {},   // onRequest
    nullptr,                              // onUpload
    [](AsyncWebServerRequest *req, uint8_t *data, size_t len, size_t index, size_t total) {
      if (index == 0) {
        logWebMemoryCheckpoint("/settings begin");
      }
      if (!appendRequestBodyChunk(req, data, len, index, total, kMaxSettingsBodyBytes)) {
        return;
      }

      if (index + len == total) {
        RequestBodyBuffer *body = requestBodyBuffer(req);
        JsonDocument doc(wxv::memory::psramJsonAllocator());
        DeserializationError err = deserializeJson(doc, body->data, body->length);
        destroyRequestBodyBuffer(req);

        if (err) {
          Serial.printf("[/settings] JSON parse error: %s\n", err.c_str());
          req->send(400, "text/plain", "Invalid JSON");
          return;
        }

        bool dirtyDevice = false;
        bool dirtyDisplay = false;
        bool dirtyWeather = false;
        bool dirtyCalibration = false;
        bool dirtyAlarm = false;
        bool dirtyNoaa = false;
        bool dirtyDateTime = false;
        bool dirtyUnits = false;
        AppSettingsSnapshot snapshots[] = {
          captureAppSettingsSnapshot("device"),
          captureAppSettingsSnapshot("units"),
          captureAppSettingsSnapshot("display"),
          captureAppSettingsSnapshot("wf-tempest"),
          captureAppSettingsSnapshot("forecast-ui"),
          captureAppSettingsSnapshot("calibration"),
          captureAppSettingsSnapshot("alarms"),
          captureAppSettingsSnapshot("noaa"),
          captureAppSettingsSnapshot("location"),
          captureAppSettingsSnapshot("datetime"),
          captureAppSettingsSnapshot("sound")
        };

        // Device
        if (!doc["wifiSSID"].isNull()) {
          wifiSSID = doc["wifiSSID"] | wifiSSID;
          dirtyDevice = true;
        }
        if (!doc["wifiPass"].isNull()) {
          wifiPass = doc["wifiPass"] | wifiPass;
          dirtyDevice = true;
        }
        if (!doc["units"].isNull()) {
          jsonToUnits(doc["units"]);
          dirtyUnits = true;
        }
        fmt24 = units.clock24h ? 1 : 0;   // keep device clock format in sync with Unit card
        if (!doc["dayFormat"].isNull()) {
          dayFormat = doc["dayFormat"] | dayFormat;
          dirtyDevice = true;
        }

        const int previousDataSource = dataSource;
        int newSource = dataSource;
        if (!doc["dataSource"].isNull()) {
          newSource = doc["dataSource"].as<int>();
        } else if (!doc["forecastSrc"].isNull()) {
          newSource = doc["forecastSrc"].as<int>();
        }
        setDataSource(newSource);
        const bool dataSourceChanged = (previousDataSource != dataSource);
        if (!doc["dataSource"].isNull() || !doc["forecastSrc"].isNull()) {
          dirtyDevice = true;
          dirtyWeather = true;
        }
        if (!doc["autoRotate"].isNull()) {
          bool autoRotateValue = (doc["autoRotate"] | autoRotate) != 0;
          setAutoRotateEnabled(autoRotateValue, false);
          dirtyDevice = true;
        }
        if (!doc["autoRotateInterval"].isNull()) {
          int newInterval = constrain((int)(doc["autoRotateInterval"] | autoRotateInterval), 5, 300);
          setAutoRotateInterval(newInterval, false);
          dirtyDevice = true;
        }
        if (!doc["manualScreen"].isNull()) {
          manualScreen = doc["manualScreen"] | manualScreen;
          dirtyDevice = true;
        }

        // Display
        if (!doc["theme"].isNull()) {
          theme = doc["theme"] | theme;
          dirtyDisplay = true;
        }
        int incomingAutoThemeMode = -1;
        if (!doc["autoThemeMode"].isNull()) {
          incomingAutoThemeMode = doc["autoThemeMode"].as<int>();
          if (incomingAutoThemeMode < 0) incomingAutoThemeMode = 0;
          if (incomingAutoThemeMode > 2) incomingAutoThemeMode = 2;
          autoThemeSchedule = (incomingAutoThemeMode == 1);
          autoThemeAmbient = (incomingAutoThemeMode == 2);
          dirtyDisplay = true;
        }
        if (!doc["autoThemeSchedule"].isNull()) {
          JsonVariant v = doc["autoThemeSchedule"];
          bool value = false;
          if (v.is<bool>()) value = v.as<bool>();
          else if (v.is<int>()) value = (v.as<int>() != 0);
          else if (v.is<const char*>()) {
            const char *s = v.as<const char*>();
            value = (strcmp(s, "1")==0 || strcasecmp(s, "true")==0 || strcasecmp(s, "on")==0);
          }
          if (incomingAutoThemeMode < 0) {
            autoThemeSchedule = value;
            autoThemeAmbient = false;
          }
          dirtyDisplay = true;
        }
        // Enforce mutually-exclusive modes
        if (autoThemeAmbient) {
          autoThemeSchedule = false;
        }
        if (!doc["dayThemeStart"].isNull()) {
          dayThemeStartMinutes = normalizeThemeScheduleMinutes(doc["dayThemeStart"].as<int>());
          dirtyDisplay = true;
        }
        if (!doc["nightThemeStart"].isNull()) {
          nightThemeStartMinutes = normalizeThemeScheduleMinutes(doc["nightThemeStart"].as<int>());
          dirtyDisplay = true;
        }
        if (!doc["themeLightThreshold"].isNull()) {
          int thr = doc["themeLightThreshold"].as<int>();
          autoThemeLightThreshold = constrain(thr, 1, 5000);
          dirtyDisplay = true;
        }
        if (!doc["brightness"].isNull()) {
          brightness = constrain((int)(doc["brightness"] | brightness), 1, 100);
          dirtyDisplay = true;
        }
        if (!doc["autoBrightness"].isNull()) {
          JsonVariant v = doc["autoBrightness"];
          if (v.is<bool>()) autoBrightness = v.as<bool>();
          else if (v.is<int>()) autoBrightness = (v.as<int>() != 0);
          else if (v.is<const char*>()) {
            const char* s = v.as<const char*>();
            autoBrightness = (strcmp(s, "1")==0 || strcasecmp(s, "true")==0);
          }
          dirtyDisplay = true;
        }
        if (!doc["returnToDefaultSec"].isNull()) {
          int nextTimeout = constrain((int)(doc["returnToDefaultSec"] | returnToDefaultSec), 0, 3600);
          returnToDefaultSec = nextTimeout;
          dirtyDisplay = true;
        }
          if (!doc["splashDuration"].isNull()) {
            int dur = doc["splashDuration"].as<int>();
            splashDurationSec = constrain(dur, 1, 10);
            dirtyDisplay = true;
          }
          if (!doc["forecastUi"].isNull() && doc["forecastUi"].is<JsonObject>())
          {
            JsonObject f = doc["forecastUi"].as<JsonObject>();
            if (!f["linesPerDay"].isNull())
              forecastLinesPerDay = constrain(f["linesPerDay"].as<int>(), 2, 3);
            if (!f["pauseMs"].isNull())
              forecastPauseMs = constrain(f["pauseMs"].as<int>(), 0, 10000);
            if (!f["iconSize"].isNull())
            {
              int sz = f["iconSize"].as<int>();
              forecastIconSize = (sz == 0) ? 0 : 16;
            }
            dirtyDisplay = true;
          }
        if (!doc["speakerVolume"].isNull() || !doc["buzzerVolume"].isNull()) {
          const int value = !doc["speakerVolume"].isNull()
                                ? doc["speakerVolume"].as<int>()
                                : doc["buzzerVolume"].as<int>();
          speakerVolume = constrain(value, 0, 100);
          dirtyDevice = true;
        }
        if (!doc["mp3Volume"].isNull()) {
          mp3Volume = constrain(doc["mp3Volume"].as<int>(), 0, 100);
          dirtyDevice = true;
        }
        if (!doc["alarmVolume"].isNull()) {
          alarmVolume = constrain(doc["alarmVolume"].as<int>(), 0, 100);
          dirtyDevice = true;
          dirtyAlarm = true;
        }
        if (!doc["notificationVolume"].isNull()) {
          notificationVolume = constrain(doc["notificationVolume"].as<int>(), 0, 100);
          dirtyDevice = true;
        }
        if (!doc["mp3Mode"].isNull()) {
      mp3PlayMode = constrain(doc["mp3Mode"].as<int>(), 0, 3);
          dirtyDevice = true;
        }
        if (!doc["alarmSound"].isNull()) {
          alarmSoundMode = wxv::audio::clampChimeIndex(doc["alarmSound"].as<int>());
          dirtyAlarm = true;
          dirtyDevice = true;
        }
        if (!doc["scrollLevel"].isNull()) {
          scrollLevel = constrain((int)(doc["scrollLevel"] | scrollLevel), 0, 9);
          scrollSpeed = scrollDelays[scrollLevel];
          dirtyDisplay = true;
        }
        if (!doc["customMsg"].isNull()) {
          customMsg = doc["customMsg"] | customMsg;
          dirtyDisplay = true;
        }

        if (!doc["ntpPreset"].isNull())
        {
          int preset = doc["ntpPreset"].as<int>();
          if (preset < 0) preset = 0;
          if (preset > NTP_PRESET_CUSTOM) preset = NTP_PRESET_CUSTOM;
          ntpServerPreset = preset;
          dirtyDateTime = true;
        }

        if (!doc["ntpServer"].isNull())
        {
          String host = doc["ntpServer"].as<String>();
          host.trim();
          if (host.length() == 0)
          {
            host = "pool.ntp.org";
          }

          bool matched = false;
          for (int i = 0; i < NTP_PRESET_COUNT; ++i)
          {
            if (host.equalsIgnoreCase(ntpPresetHost(i)))
            {
              ntpServerPreset = i;
              matched = true;
              break;
            }
          }
          if (!matched)
          {
            ntpServerPreset = NTP_PRESET_CUSTOM;
            host.toCharArray(ntpServerHost, sizeof(ntpServerHost));
          }
          else
          {
            strncpy(ntpServerHost, ntpPresetHost(ntpServerPreset), sizeof(ntpServerHost) - 1);
            ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
          }
          dirtyDateTime = true;
        }

        // Weather
        bool owmSettingsChanged = false;
        if (!doc["owmCity"].isNull()) {
          String updated = doc["owmCity"].as<String>();
          updated.trim();
          if (!updated.equals(owmCity)) {
            owmSettingsChanged = true;
          }
          owmCity = updated;
          dirtyWeather = true;
        }
        if (!doc["owmCountryIndex"].isNull()) {
          int updated = doc["owmCountryIndex"].as<int>();
          if (updated != owmCountryIndex) {
            owmSettingsChanged = true;
          }
          owmCountryIndex = updated;
          dirtyWeather = true;
        }
        if (!doc["owmCountryCustom"].isNull()) {
          String updated = doc["owmCountryCustom"].as<String>();
          updated.trim();
          if (!updated.equals(owmCountryCustom)) {
            owmSettingsChanged = true;
          }
          owmCountryCustom = updated;
          dirtyWeather = true;
        }
        if (!doc["owmApiKey"].isNull()) {
          String updated = doc["owmApiKey"].as<String>();
          updated.trim();
          if (!updated.equals(owmApiKey)) {
            owmSettingsChanged = true;
          }
          owmApiKey = updated;
          dirtyWeather = true;
        }
        bool wfCredsChanged = false;
        if (!doc["wfToken"].isNull()) {
          String prev = wfToken;
          prev.trim();
          String updated = doc["wfToken"].as<String>();
          updated.trim();
          if (!updated.equals(prev)) {
            wfCredsChanged = true;
          }
          wfToken = updated;
          dirtyWeather = true;
        }
        if (!doc["wfStationId"].isNull()) {
          String prev = wfStationId;
          prev.trim();
          String updated = doc["wfStationId"].as<String>();
          updated.trim();
          if (!updated.equals(prev)) {
            wfCredsChanged = true;
          }
          wfStationId = updated;
          dirtyWeather = true;
        }

        // Calibration (robust)
        if (!doc["tempOffset"].isNull()) {
          JsonVariant v = doc["tempOffset"];
          double incoming = 0.0;
          if (v.is<double>() || v.is<float>()) {
            incoming = v.as<double>();
          } else if (v.is<int>() || v.is<long>() || v.is<long long>()) {
            incoming = static_cast<double>(v.as<long long>());
          } else if (v.is<const char*>()) {
            incoming = atof(v.as<const char*>());
          }
          float offsetC = static_cast<float>(tempOffsetToC(incoming));
          tempOffset = constrain(offsetC, wxv::defaults::kTempOffsetMinC, wxv::defaults::kTempOffsetMaxC);
          dirtyCalibration = true;
        }
        if (!doc["humOffset"].isNull()) {
          JsonVariant v = doc["humOffset"];
          humOffset = v.is<int>() ? v.as<int>() : atoi(v.as<const char*>());
          dirtyCalibration = true;
        }
        if (!doc["lightGain"].isNull()) {
          JsonVariant v = doc["lightGain"];
          lightGain = v.is<int>() ? v.as<int>() : atoi(v.as<const char*>());
          dirtyCalibration = true;
        }
        if (!doc["envAlertCo2Threshold"].isNull()) {
          JsonVariant v = doc["envAlertCo2Threshold"];
          envAlertCo2Threshold = v.is<int>() ? v.as<int>() : atoi(v.as<const char*>());
          dirtyCalibration = true;
        }
        if (!doc["envAlertCo2Enabled"].isNull()) {
          envAlertCo2Enabled = doc["envAlertCo2Enabled"].as<bool>();
          dirtyCalibration = true;
        }
        if (!doc["envAlertTempThreshold"].isNull()) {
          JsonVariant v = doc["envAlertTempThreshold"];
          double incoming = 0.0;
          if (v.is<double>() || v.is<float>()) {
            incoming = v.as<double>();
          } else if (v.is<int>() || v.is<long>() || v.is<long long>()) {
            incoming = static_cast<double>(v.as<long long>());
          } else if (v.is<const char*>()) {
            incoming = atof(v.as<const char*>());
          }
          envAlertTempThresholdC = (units.temp == TempUnit::F)
                                     ? static_cast<float>((incoming - 32.0) * 5.0 / 9.0)
                                     : static_cast<float>(incoming);
          dirtyCalibration = true;
        }
        if (!doc["envAlertTempEnabled"].isNull()) {
          envAlertTempEnabled = doc["envAlertTempEnabled"].as<bool>();
          dirtyCalibration = true;
        }
        if (!doc["envAlertHumidityLowThreshold"].isNull()) {
          JsonVariant v = doc["envAlertHumidityLowThreshold"];
          envAlertHumidityLowThreshold = v.is<int>() ? v.as<int>() : atoi(v.as<const char*>());
          dirtyCalibration = true;
        }
        if (!doc["envAlertHumidityHighThreshold"].isNull()) {
          JsonVariant v = doc["envAlertHumidityHighThreshold"];
          envAlertHumidityHighThreshold = v.is<int>() ? v.as<int>() : atoi(v.as<const char*>());
          dirtyCalibration = true;
        }
        if (!doc["envAlertHumidityEnabled"].isNull()) {
          envAlertHumidityEnabled = doc["envAlertHumidityEnabled"].as<bool>();
          dirtyCalibration = true;
        }
        tempOffset = constrain(tempOffset, wxv::defaults::kTempOffsetMinC, wxv::defaults::kTempOffsetMaxC);
        humOffset  = constrain(humOffset, wxv::defaults::kHumOffsetMin, wxv::defaults::kHumOffsetMax);
        lightGain  = constrain(lightGain, wxv::defaults::kLightGainMinPercent, wxv::defaults::kLightGainMaxPercent);
        envAlertCo2Threshold = constrain(envAlertCo2Threshold, 400, 5000);
        envAlertTempThresholdC = constrain(envAlertTempThresholdC, 10.0f, 50.0f);
        envAlertHumidityLowThreshold = constrain(envAlertHumidityLowThreshold, 0, 100);
        envAlertHumidityHighThreshold = constrain(envAlertHumidityHighThreshold, 0, 100);
        if (envAlertHumidityLowThreshold > envAlertHumidityHighThreshold) {
          envAlertHumidityLowThreshold = envAlertHumidityHighThreshold;
        }

        // Alarms
        if (!doc["alarms"].isNull() && doc["alarms"].is<JsonArray>())
        {
          JsonArray arr = doc["alarms"].as<JsonArray>();
          int idx = 0;
          for (JsonObject a : arr)
          {
            if (idx >= 3) break;
            if (!a["enabled"].isNull()) alarmEnabled[idx] = a["enabled"].as<bool>();
            if (!a["hour"].isNull()) alarmHour[idx] = constrain(a["hour"].as<int>(), 0, 23);
            if (!a["minute"].isNull()) alarmMinute[idx] = constrain(a["minute"].as<int>(), 0, 59);
            if (!a["repeat"].isNull())
            {
              int r = a["repeat"].as<int>();
              if (r < ALARM_REPEAT_NONE) r = ALARM_REPEAT_NONE;
              if (r > ALARM_REPEAT_WEEKEND) r = ALARM_REPEAT_NONE;
              alarmRepeatMode[idx] = static_cast<AlarmRepeatMode>(r);
            }
            if (!a["weekDay"].isNull()) alarmWeeklyDay[idx] = constrain(a["weekDay"].as<int>(), 0, 6);
            idx++;
          }
          dirtyAlarm = true;
        }

        // NOAA
        if (!doc["noaa"].isNull() && doc["noaa"].is<JsonObject>())
        {
          JsonObject noaa = doc["noaa"].as<JsonObject>();
          if (!noaa["enabled"].isNull()) noaaAlertsEnabled = noaa["enabled"].as<bool>();
          if (!noaa["source"].isNull())
          {
            int source = noaa["source"].as<int>();
            noaaFetchSource = (source == static_cast<int>(NOAA_FETCH_SOURCE_DIRECT))
                                ? NOAA_FETCH_SOURCE_DIRECT
                                : NOAA_FETCH_SOURCE_RELAY;
          }
          if (!noaa["lat"].isNull()) noaaLatitude = noaa["lat"].as<float>();
          if (!noaa["lon"].isNull()) noaaLongitude = noaa["lon"].as<float>();
          dirtyNoaa = true;
        }

        if (dirtyDateTime) saveDateTimeSettings();
        if (dirtyDevice) saveDeviceSettings();
        if (dirtyDisplay) saveDisplaySettings();
        if (dirtyWeather) saveWeatherSettings();
        if (dirtyCalibration) saveCalibrationSettings();
        if (dirtyAlarm)
        {
          saveAlarmSettings();
          notifyAlarmSettingsChanged();
        }
        if (dirtyNoaa)
        {
          saveNoaaSettings();
          notifyNoaaSettingsChanged();
        }
        if (dirtyUnits) saveUnits();
        if (dataSourceChanged) {
          applyDataSourceRuntimeChange(previousDataSource, dataSource);
        }
        forceAutoThemeSchedule();
        if (autoThemeAmbient)
        {
          float lux = readBrightnessSensor();
          tickAutoThemeAmbient(lux);
        }
        refreshAppRuntimeState(true);
        Serial.println("[/settings] Saved OK");
        req->send(200, "application/json", "{\"ok\":true}");
        logWebMemoryCheckpoint("/settings end");
        broadcastChangedAppSettingsSections(
          snapshots, sizeof(snapshots) / sizeof(snapshots[0]), true);

        if (owmSettingsChanged) {
          requestScrollRebuild();
          reset_Time_and_Date_Display = true;
        }

        if (wfCredsChanged && isDataSourceWeatherFlow()) {
          reset_Time_and_Date_Display = true;
        } else if (isDataSourceOpenMeteo()) {
          reset_Time_and_Date_Display = true;
        }
      }
    }
  );

  // ---------- Timezones / Time ----------
  server.on("/timezones.json", HTTP_GET, [](AsyncWebServerRequest* req){
    static String cachedPayload;
    if (cachedPayload.isEmpty()) {
      JsonDocument doc(wxv::memory::psramJsonAllocator());
      JsonArray arr = doc.to<JsonArray>();
      size_t count = timezoneCount();
      for (size_t i = 0; i < count; ++i) {
        const TimezoneInfo& info = timezoneInfoAt(i);
        JsonObject o = arr.add<JsonObject>();
        o["id"]        = info.id;
        o["city"]      = info.city;
        o["country"]   = info.country;
        o["offset"]    = info.offsetMinutes;
        o["latitude"]  = info.latitude;
        o["longitude"] = info.longitude;
        o["label"]     = timezoneLabelAt(i);
        o["supportsDst"] = timezoneSupportsDst(i);
      }
      serializeJson(doc, cachedPayload);
    }
    AsyncWebServerResponse *res = req->beginResponse(200, "application/json", cachedPayload);
    res->addHeader("Cache-Control", "public, max-age=3600");
    req->send(res);
  });

  server.on("/time.json", HTTP_GET, [](AsyncWebServerRequest* req){
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    doc["epoch"]     = (long)currentEpoch();  // <- RTC
    doc["tzOffset"]  = tzOffset;
    doc["tzStdOffset"] = tzStandardOffset;
      doc["tzName"]    = timezoneIsCustom() ? "" : currentTimezoneId();
      doc["tzAutoDst"] = tzAutoDst;
      doc["tzAutoByLocation"] = tzAutoByLocation;
      int currentIdx = timezoneCurrentIndex();
    bool hasSelection = currentIdx >= 0;
    if (hasSelection)
    {
      doc["tzLabel"] = timezoneLabelAt(static_cast<size_t>(currentIdx));
      doc["tzSupportsDst"] = timezoneSupportsDst(static_cast<size_t>(currentIdx));
    }
    else
    {
      doc["tzLabel"] = "Custom Offset";
      doc["tzSupportsDst"] = false;
    }
    doc["dateFmt"]   = dateFmt;
    doc["ntpServer"] = ntpServerHost;
    doc["ntpPreset"] = ntpServerPreset;
    AsyncResponseStream *res = req->beginResponseStream("application/json");
    serializeJson(doc, *res);
    req->send(res);
  });

  server.on("/time", HTTP_POST,
    [](AsyncWebServerRequest*){}, nullptr,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t index, size_t total){
      if (index == 0) {
        logWebMemoryCheckpoint("/time begin");
      }
      if (!appendRequestBodyChunk(req, data, len, index, total, kMaxTimeBodyBytes)) {
        return;
      }

      if (index + len == total) {
        AppSettingsSnapshot snapshot = captureAppSettingsSnapshot("datetime");
        RequestBodyBuffer *body = requestBodyBuffer(req);
        JsonDocument doc(wxv::memory::psramJsonAllocator());
        if (deserializeJson(doc, body->data, body->length)) {
          destroyRequestBodyBuffer(req);
          req->send(400, "text/plain", "bad json");
          return;
        }
        destroyRequestBodyBuffer(req);

        bool timezoneUpdated = false;
        if (!doc["tzName"].isNull()) {
          String tz = doc["tzName"].as<String>();
          tz.trim();
          if (tz.length() > 0) {
            int idx = timezoneIndexFromId(tz.c_str());
            if (idx < 0) {
              for (size_t i = 0; i < timezoneCount(); ++i) {
                const TimezoneInfo& info = timezoneInfoAt(i);
                if (tz.equalsIgnoreCase(info.city)) {
                  idx = static_cast<int>(i);
                  break;
                }
              }
            }
            if (idx >= 0) {
              selectTimezoneByIndex(idx);
              timezoneUpdated = true;
            }
          }
        }
        if (!timezoneUpdated && !doc["tzOffset"].isNull()) {
          int offset = doc["tzOffset"].as<int>();
          setCustomTimezoneOffset(offset);
          timezoneUpdated = true;
        }

        if (!doc["tzAutoDst"].isNull())
        {
          setTimezoneAutoDst(doc["tzAutoDst"].as<bool>());
        }
        else if (!doc["autoDst"].isNull())
        {
          setTimezoneAutoDst(doc["autoDst"].as<bool>());
        }

        if (!doc["dateFmt"].isNull()) dateFmt = (int)doc["dateFmt"].as<int>();

        if (!doc["ntpPreset"].isNull())
        {
          int preset = doc["ntpPreset"].as<int>();
          if (preset < 0) preset = 0;
          if (preset > NTP_PRESET_CUSTOM) preset = NTP_PRESET_CUSTOM;
          ntpServerPreset = preset;
        }

        if (!doc["ntpServer"].isNull())
        {
          String host = doc["ntpServer"].as<String>();
          host.trim();
          if (host.length() == 0)
          {
            host = "pool.ntp.org";
          }

          bool matched = false;
          for (int i = 0; i < NTP_PRESET_COUNT; ++i)
          {
            if (host.equalsIgnoreCase(ntpPresetHost(i)))
            {
              ntpServerPreset = i;
              matched = true;
              break;
            }
          }
          if (!matched)
          {
            ntpServerPreset = NTP_PRESET_CUSTOM;
            host.toCharArray(ntpServerHost, sizeof(ntpServerHost));
          }
          else
          {
            strncpy(ntpServerHost, ntpPresetHost(ntpServerPreset), sizeof(ntpServerHost) - 1);
            ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
          }
        }

        if (!doc["epoch"].isNull()) { // write RTC
          time_t t = (time_t)doc["epoch"].as<long>();
          rtc.adjust(DateTime(t));
        }

        saveDateTimeSettings();
        refreshAppRuntimeState(true);
        req->send(200, "application/json", "{\"ok\":true}");
        logWebMemoryCheckpoint("/time end");
        broadcastChangedAppSettingsSections(&snapshot, 1, false);
      }
    }
  );

  server.on("/worldtime.json", HTTP_GET, [](AsyncWebServerRequest* req){
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    JsonArray ids = doc["ids"].to<JsonArray>();
    JsonArray selections = doc["selections"].to<JsonArray>();
    size_t count = worldTimeSelectionCount();
    for (size_t i = 0; i < count; ++i) {
      int tzIndex = worldTimeSelectionAt(i);
      if (tzIndex < 0 || tzIndex >= static_cast<int>(timezoneCount())) {
        continue;
      }
      const TimezoneInfo& tz = timezoneInfoAt(static_cast<size_t>(tzIndex));
      ids.add(tz.id);
      JsonObject item = selections.add<JsonObject>();
      item["id"] = tz.id;
      item["index"] = tzIndex;
      item["city"] = tz.city;
      item["label"] = timezoneLabelAt(static_cast<size_t>(tzIndex));
    }
    doc["autoCycle"] = worldTimeAutoCycleEnabled();
    JsonArray customCities = doc["customCities"].to<JsonArray>();
    for (size_t i = 0; i < worldTimeCustomCityCount(); ++i) {
      WorldTimeCustomCity city;
      if (!worldTimeGetCustomCity(i, city)) continue;
      JsonObject c = customCities.add<JsonObject>();
      c["name"] = city.name;
      c["lat"] = city.lat;
      c["lon"] = city.lon;
      c["enabled"] = city.enabled;
      c["tzIndex"] = city.tzIndex;
      if (city.tzIndex >= 0 && city.tzIndex < static_cast<int>(timezoneCount())) {
        c["tzId"] = timezoneInfoAt(static_cast<size_t>(city.tzIndex)).id;
        c["tzLabel"] = timezoneLabelAt(static_cast<size_t>(city.tzIndex));
      }
    }
    doc["count"] = selections.size();
    AsyncResponseStream *res = req->beginResponseStream("application/json");
    serializeJson(doc, *res);
    req->send(res);
  });

  server.on("/worldtime", HTTP_POST,
    [](AsyncWebServerRequest*){}, nullptr,
    [](AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t index, size_t total){
      if (index == 0) {
        logWebMemoryCheckpoint("/worldtime begin");
      }
      if (!appendRequestBodyChunk(req, data, len, index, total, kMaxWorldTimeBodyBytes)) {
        return;
      }

      if (index + len == total) {
        AppSettingsSnapshot snapshot = captureAppSettingsSnapshot("world-time");
        RequestBodyBuffer *body = requestBodyBuffer(req);
        JsonDocument doc(wxv::memory::psramJsonAllocator());
        if (deserializeJson(doc, body->data, body->length)) {
          destroyRequestBodyBuffer(req);
          req->send(400, "text/plain", "bad json");
          return;
        }
        destroyRequestBodyBuffer(req);

        worldTimeClearSelections();
        worldTimeClearCustomCities();
        if (!doc["autoCycle"].isNull()) {
          worldTimeSetAutoCycleEnabled(doc["autoCycle"].as<bool>());
        }

        if (doc["ids"].is<JsonArray>()) {
          JsonArray ids = doc["ids"].as<JsonArray>();
          for (JsonVariant v : ids) {
            if (!v.is<const char*>()) continue;
            const char* tzId = v.as<const char*>();
            int tzIndex = timezoneIndexFromId(tzId);
            if (tzIndex >= 0) {
              worldTimeAddTimezone(tzIndex);
            }
          }
        } else if (doc["indices"].is<JsonArray>()) {
          JsonArray indices = doc["indices"].as<JsonArray>();
          for (JsonVariant v : indices) {
            if (!v.is<int>()) continue;
            int tzIndex = v.as<int>();
            if (tzIndex >= 0 && tzIndex < static_cast<int>(timezoneCount())) {
              worldTimeAddTimezone(tzIndex);
            }
          }
        }

        if (doc["customCities"].is<JsonArray>()) {
          JsonArray custom = doc["customCities"].as<JsonArray>();
          for (JsonObject obj : custom) {
            String name = obj["name"] | "";
            name.trim();
            if (name.length() == 0) continue;
            float lat = obj["lat"] | NAN;
            float lon = obj["lon"] | NAN;
            if (!isfinite(lat) || !isfinite(lon)) continue;
            lat = constrain(lat, -90.0f, 90.0f);
            lon = constrain(lon, -180.0f, 180.0f);
            int tzIndex = -1;
            if (!obj["tzId"].isNull()) {
              tzIndex = timezoneIndexFromId(obj["tzId"].as<const char*>());
            }
            if (tzIndex < 0 && !obj["tzIndex"].isNull()) {
              tzIndex = obj["tzIndex"].as<int>();
            }
            if (tzIndex < 0 || tzIndex >= static_cast<int>(timezoneCount())) continue;
            WorldTimeCustomCity city;
            city.name = name;
            city.lat = lat;
            city.lon = lon;
            city.tzIndex = tzIndex;
            city.enabled = obj["enabled"].isNull() ? true : obj["enabled"].as<bool>();
            worldTimeAddCustomCity(city);
          }
        }

        worldTimeResetView();
        saveWorldTimeSettings();
        refreshAppRuntimeState(true);
        req->send(200, "application/json", "{\"ok\":true}");
        logWebMemoryCheckpoint("/worldtime end");
        broadcastChangedAppSettingsSections(&snapshot, 1, false);
      }
    }
  );

  // ---------- NTP sync ----------
  server.on("/syncntp", HTTP_GET, [](AsyncWebServerRequest* req){
    // Optional override via query param (?server=host)
    if (req->hasParam("server"))
    {
      String host = req->getParam("server")->value();
      setNtpServerFromHostString(host);
      // Persist the latest choice so it survives reboot
      saveDateTimeSettings();
    }

    bool started = queueNtpSyncTask();
    if (started)
    {
      req->send(202, "application/json", "{\"ok\":true,\"queued\":true}");
      return;
    }

    req->send(200, "application/json", g_ntpSyncRunning
                                       ? "{\"ok\":true,\"queued\":false,\"busy\":true}"
                                       : (g_ntpSyncLastOk
                                              ? "{\"ok\":true,\"queued\":false,\"lastResult\":true}"
                                       : "{\"ok\":false,\"queued\":false,\"lastResult\":false}"));
  });
#endif

  server.on("/api/app/state", HTTP_GET, [](AsyncWebServerRequest *req) {
    refreshAppRuntimeState();
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    populateAppStateJson(doc, g_appRuntime);
    sendAppJsonDocument(req, doc);
  });

  server.on("/api/app/dashboard", HTTP_GET, [](AsyncWebServerRequest *req) {
    refreshAppRuntimeState();
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    populateAppDashboardJson(doc, g_appRuntime);
    sendAppJsonDocument(req, doc);
  });

  server.on("/api/app/alerts", HTTP_GET, [](AsyncWebServerRequest *req) {
    refreshAppRuntimeState();
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    populateAppAlertsJson(doc, g_appRuntime);
    sendAppJsonDocument(req, doc);
  });

  server.on("/api/app/lightning", HTTP_GET, [](AsyncWebServerRequest *req) {
    refreshAppRuntimeState();
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    populateAppLightningJson(doc, g_appRuntime);
    sendAppJsonDocument(req, doc);
  });

  server.on("/api/app/device", HTTP_GET, [](AsyncWebServerRequest *req) {
    refreshAppRuntimeState();
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    populateAppDeviceJson(doc, g_appRuntime);
    sendAppJsonDocument(req, doc);
  });

  auto registerAppSettingsGet = [&](const char *path, const char *section) {
    server.on(path, HTTP_GET, [section](AsyncWebServerRequest *req) {
      JsonDocument doc(wxv::memory::psramJsonAllocator());
      populateAppSettingsJson(doc, section);
      sendAppJsonDocument(req, doc);
    });
  };

  auto registerAppSettingsPost = [&](const char *path, const char *section) {
    server.on(path, HTTP_POST,
      [](AsyncWebServerRequest *req) {},
      nullptr,
      [section, path](AsyncWebServerRequest *req, uint8_t *data, size_t len, size_t index, size_t total) {
        if (index == 0) {
          logWebMemoryCheckpoint(path);
        }
        if (!appendRequestBodyChunk(req, data, len, index, total, kMaxSettingsBodyBytes)) {
          return;
        }
        if (index + len != total) {
          return;
        }

        RequestBodyBuffer *body = requestBodyBuffer(req);
        JsonDocument doc(wxv::memory::psramJsonAllocator());
        DeserializationError err = deserializeJson(doc, body->data, body->length);
        destroyRequestBodyBuffer(req);
        if (err || !doc.is<JsonObject>()) {
          req->send(400, "application/json", "{\"ok\":false,\"error\":\"invalid_json\"}");
          return;
        }

        JsonDocument errorDoc(wxv::memory::psramJsonAllocator());
        JsonObject fieldErrors = errorDoc.to<JsonObject>();
        AppSettingsDirtyFlags dirty;
        AppSettingsSnapshot snapshot = captureAppSettingsSnapshot(section);
        const bool deferLocationResolve = (strcmp(section, "location") == 0);
        g_deferLocationResolveInWebRequest = deferLocationResolve;
        applyAppSettingsSection(section, doc.as<JsonObjectConst>(), fieldErrors, dirty);
        g_deferLocationResolveInWebRequest = false;
        if (fieldErrors.size() != 0) {
          sendAppValidationError(req, fieldErrors);
          return;
        }

        persistAppSettingsChanges(dirty);
        refreshAppRuntimeState(true);
        broadcastChangedAppSettingsSections(&snapshot, 1, false);

        JsonDocument resp(wxv::memory::psramJsonAllocator());
        resp["ok"] = true;
        resp["saved"] = true;
        resp["applied"] = true;
        resp["section"] = section;
        JsonObject responseData = resp["data"].to<JsonObject>();
        serializeNamedAppSettingsSection(responseData, section);
        String payload;
        serializeJson(resp, payload);
        req->send(200, "application/json", payload);
        logWebMemoryCheckpoint("settings section end");
      }
    );
  };

  registerAppSettingsGet("/api/app/settings/device", "device");
  registerAppSettingsGet("/api/app/settings/units", "units");
  registerAppSettingsGet("/api/app/settings/display", "display");
  registerAppSettingsGet("/api/app/settings/wf-tempest", "wf-tempest");
  registerAppSettingsGet("/api/app/settings/forecast-ui", "forecast-ui");
  registerAppSettingsGet("/api/app/settings/calibration", "calibration");
  registerAppSettingsGet("/api/app/settings/alarms", "alarms");
  registerAppSettingsGet("/api/app/settings/noaa", "noaa");
  registerAppSettingsGet("/api/app/settings/location", "location");
  registerAppSettingsGet("/api/app/settings/datetime", "datetime");
  registerAppSettingsGet("/api/app/settings/world-time", "world-time");
  registerAppSettingsGet("/api/app/settings/sound", "sound");
  registerAppSettingsGet("/api/app/settings/mqtt", "mqtt");
  registerAppSettingsGet("/api/app/settings/cloud", "cloud");

  server.on("/api/app/settings", HTTP_GET, [](AsyncWebServerRequest *req) {
    JsonDocument doc(wxv::memory::psramJsonAllocator());
    populateAppSettingsJson(doc, nullptr);
    sendAppJsonDocument(req, doc);
  });

  registerAppSettingsPost("/api/app/settings/device", "device");
  registerAppSettingsPost("/api/app/settings/units", "units");
  registerAppSettingsPost("/api/app/settings/display", "display");
  registerAppSettingsPost("/api/app/settings/wf-tempest", "wf-tempest");
  registerAppSettingsPost("/api/app/settings/forecast-ui", "forecast-ui");
  registerAppSettingsPost("/api/app/settings/calibration", "calibration");
  registerAppSettingsPost("/api/app/settings/alarms", "alarms");
  registerAppSettingsPost("/api/app/settings/noaa", "noaa");
  registerAppSettingsPost("/api/app/settings/location", "location");
  registerAppSettingsPost("/api/app/settings/datetime", "datetime");
  registerAppSettingsPost("/api/app/settings/world-time", "world-time");
  registerAppSettingsPost("/api/app/settings/sound", "sound");
  registerAppSettingsPost("/api/app/settings/mqtt", "mqtt");
  registerAppSettingsPost("/api/app/settings/cloud", "cloud");

  server.on("/api/app/remote", HTTP_POST,
    [](AsyncWebServerRequest *req) {},
    nullptr,
    [](AsyncWebServerRequest *req, uint8_t *data, size_t len, size_t index, size_t total) {
      if (!appendRequestBodyChunk(req, data, len, index, total, kMaxAppBodyBytes)) {
        return;
      }
      if (index + len != total) {
        return;
      }

      RequestBodyBuffer *body = requestBodyBuffer(req);
      JsonDocument doc(wxv::memory::psramJsonAllocator());
      DeserializationError err = deserializeJson(doc, body->data, body->length);
      destroyRequestBodyBuffer(req);
      if (err) {
        req->send(400, "text/plain", "Invalid JSON");
        return;
      }

      String button = doc["button"].as<String>();
      button.trim();
      if (button.isEmpty()) {
        req->send(400, "application/json", "{\"ok\":false,\"error\":\"missing button\"}");
        return;
      }
      if (!enqueueAppButton(button)) {
        req->send(503, "application/json", "{\"ok\":false,\"error\":\"busy or invalid button\"}");
        return;
      }

      JsonDocument resp(wxv::memory::psramJsonAllocator());
      resp["ok"] = true;
      resp["button"] = button;
      resp["queued"] = true;
      String payload;
      serializeJson(resp, payload);
      req->send(200, "application/json", payload);
    }
  );

  server.on("/api/app/settings", HTTP_POST,
    [](AsyncWebServerRequest *req) {},
    nullptr,
    [](AsyncWebServerRequest *req, uint8_t *data, size_t len, size_t index, size_t total) {
      if (index == 0) {
        logWebMemoryCheckpoint("/api/app/settings begin");
      }
      if (!appendRequestBodyChunk(req, data, len, index, total, kMaxSettingsBodyBytes)) {
        return;
      }
      if (index + len != total) {
        return;
      }

      RequestBodyBuffer *body = requestBodyBuffer(req);
      JsonDocument doc(wxv::memory::psramJsonAllocator());
      DeserializationError err = deserializeJson(doc, body->data, body->length);
      destroyRequestBodyBuffer(req);
      if (err || !doc.is<JsonObject>()) {
        req->send(400, "application/json", "{\"ok\":false,\"error\":\"invalid_json\"}");
        return;
      }

      JsonDocument errorsDoc(wxv::memory::psramJsonAllocator());
      JsonObject allErrors = errorsDoc.to<JsonObject>();
      AppSettingsDirtyFlags dirty;
      JsonObjectConst root = doc.as<JsonObjectConst>();
      AppSettingsSnapshot snapshots[kAppSettingsSectionCount];
      size_t snapshotCount = 0;
      for (JsonPairConst pair : root) {
        const char *section = pair.key().c_str();
        if (!isKnownAppSettingsSection(section))
          continue;

        bool alreadyCaptured = false;
        for (size_t i = 0; i < snapshotCount; ++i) {
          if (strcmp(snapshots[i].section, section) == 0) {
            alreadyCaptured = true;
            break;
          }
        }
        if (!alreadyCaptured && snapshotCount < kAppSettingsSectionCount)
          snapshots[snapshotCount++] = captureAppSettingsSnapshot(section);

        JsonDocument sectionErrorsDoc(wxv::memory::psramJsonAllocator());
        JsonObject sectionErrors = sectionErrorsDoc.to<JsonObject>();
        applyAppSettingsSection(section, pair.value(), sectionErrors, dirty);
        if (sectionErrors.size() != 0) {
          JsonObject out = allErrors[section].to<JsonObject>();
          for (JsonPair item : sectionErrors)
            out[item.key().c_str()] = item.value().as<const char *>();
        }
      }

      if (allErrors.size() != 0) {
        JsonDocument resp(wxv::memory::psramJsonAllocator());
        resp["ok"] = false;
        resp["error"] = "validation_failed";
        JsonObject out = resp["fieldErrors"].to<JsonObject>();
        for (JsonPair pair : allErrors) {
          JsonObject sectionOut = out[pair.key().c_str()].to<JsonObject>();
          for (JsonPairConst item : pair.value().as<JsonObjectConst>())
            sectionOut[item.key().c_str()] = item.value().as<const char *>();
        }
        String payload;
        serializeJson(resp, payload);
        req->send(400, "application/json", payload);
        return;
      }

      persistAppSettingsChanges(dirty);
      refreshAppRuntimeState(true);
      broadcastChangedAppSettingsSections(snapshots, snapshotCount, true);
      req->send(200, "application/json", "{\"ok\":true,\"saved\":true,\"applied\":true}");
      logWebMemoryCheckpoint("/api/app/settings end");
    }
  );

  server.on("/api/app/action", HTTP_POST,
    [](AsyncWebServerRequest *req) {},
    nullptr,
    [](AsyncWebServerRequest *req, uint8_t *data, size_t len, size_t index, size_t total) {
      if (index == 0) {
        logWebMemoryCheckpoint("/api/app/action begin");
      }
      if (!appendRequestBodyChunk(req, data, len, index, total, kMaxAppBodyBytes)) {
        return;
      }
      if (index + len != total) {
        return;
      }

      RequestBodyBuffer *body = requestBodyBuffer(req);
      JsonDocument doc(wxv::memory::psramJsonAllocator());
      DeserializationError err = deserializeJson(doc, body->data, body->length);
      destroyRequestBodyBuffer(req);
      if (err) {
        req->send(400, "text/plain", "Invalid JSON");
        return;
      }

      String action = doc["action"].as<String>();
      action.trim();
      action.toLowerCase();

      bool ok = false;
      bool queued = false;
      String allSettingsSnapshot = buildAppSettingsJson(nullptr);
      if (action == "sync_ntp") {
        ok = true;
        queued = queueNtpSyncTask();
      } else if (action == "refresh_alerts") {
        NoaaManualFetchResult result = requestNoaaManualFetch();
        ok = (result == NOAA_MANUAL_FETCH_STARTED || result == NOAA_MANUAL_FETCH_BUSY);
        queued = (result == NOAA_MANUAL_FETCH_STARTED);
      } else if (action == "reboot") {
        scheduleDeferredReboot(150);
        ok = true;
        queued = true;
      } else if (action == "reconnect_wifi") {
        wifiMarkManualConnect();
        ok = startBackgroundWifiReconnect(isAccessPointActive());
        queued = ok;
      } else if (action == "save_settings") {
        saveAllSettings();
        saveWorldTimeSettings();
        refreshAppRuntimeState(true);
        ok = true;
      } else if (action == "restore_defaults") {
        g_webPendingQuickRestore = true;
        broadcastAppSettingsUpdate("all");
        ok = true;
        queued = true;
      }

      JsonDocument resp(wxv::memory::psramJsonAllocator());
      resp["ok"] = ok;
      resp["action"] = action;
      resp["queued"] = queued;
      if (!ok) {
        resp["error"] = "unsupported action";
      }
      String payload;
      serializeJson(resp, payload);
      req->send(ok ? 200 : 400, "application/json", payload);
      if (ok && action == "save_settings" && buildAppSettingsJson(nullptr) != allSettingsSnapshot)
        broadcastAppSettingsUpdate("all");
      logWebMemoryCheckpoint("/api/app/action end");
    }
  );

  // ---------- Status / OTA / Reboot ----------
#if WEB_UI_MODE == WEB_UI_FULL
  server.on("/status", HTTP_GET, [](AsyncWebServerRequest *req) {
    String tempDisp = fmtTemp(atof(str_Temp.c_str()), 0);
    String status;
    status.reserve(192 + WiFi.SSID().length() + str_Weather_Conditions.length() + tempDisp.length() + str_Humd.length());
    status = "<html><body><h2>Status</h2>";
    status += "<p>WiFi: " + String(WiFi.SSID()) + "</p>";
    status += "<p>Weather: " + str_Weather_Conditions + " " + tempDisp + "</p>";
    status += "<p>Humidity: " + str_Humd + "%</p>";
    status += "<p>Time: " + String(chr_t_hour) + ":" + String(chr_t_minute) + ":" + String(chr_t_second) + "</p>";
    status += "<p><a href='/ota'>Start OTA</a> | <a href='/reboot'>Reboot</a> | <a href='/'>Settings</a></p></body></html>";
    req->send(200, "text/html", status);
  });
#endif

  server.on("/reboot", HTTP_GET, [](AsyncWebServerRequest *req) {
    scheduleDeferredReboot(150);
    req->send(202, "text/plain", "Reboot queued.");
  });

  server.on("/update", HTTP_POST,
    [](AsyncWebServerRequest *req) {
      bool ok = g_otaUploadStarted && g_otaUploadFinished && !Update.hasError();
      otaInProgress = false;
      if (ok) {
        scheduleDeferredReboot(3000);
        req->send(200, "text/plain", "OK");
      } else {
        const String msg = g_otaLastError.length() ? g_otaLastError : String("OTA update failed.");
        req->send(500, "text/plain", msg);
      }
      g_otaUploadStarted = false;
      g_otaUploadFinished = false;
      g_otaLastError = "";
    },
    [](AsyncWebServerRequest *req, String filename, size_t index, uint8_t *data, size_t len, bool final) {
      if (!index) {
        Serial.printf("OTA Update Start: %s\n", filename.c_str());
        g_otaUploadStarted = true;
        g_otaUploadFinished = false;
        g_otaLastError = "";
        otaInProgress = false;
        WiFi.setSleep(false);

        if (filename.isEmpty()) {
          g_otaLastError = "Missing firmware filename.";
          Serial.println("[OTA] Missing firmware filename.");
          return;
        }

        if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
          g_otaLastError = "Not enough space for firmware.";
          Serial.println("[OTA] Update.begin failed.");
          Update.printError(Serial);
          return;
        }

        otaInProgress = true;
        // Clear the panel first so no previous-screen artifacts remain visible
        // before the OTA status card is drawn.
        if (dma_display) {
          dma_display->fillScreen(0);
          wxv::notify::showNotification(wxv::notify::NotifyId::Upgrading, dma_display->color565(0, 255, 255));
        }
      }

      if (!g_otaLastError.isEmpty()) {
        return;
      }

      if (Update.write(data, len) != len) {
        g_otaLastError = "Firmware write failed.";
        Serial.println("[OTA] Update.write failed.");
        Update.printError(Serial);
        return;
      }

      if (final) {
        if (Update.end(true)) {
          g_otaUploadFinished = true;
          Serial.println("OTA Update Success.");
        }
        else {
          g_otaLastError = "Firmware finalize failed.";
          Serial.println("[OTA] Update.end failed.");
          Update.printError(Serial);
        }
        otaInProgress = false;
      }
    }
  );

  // ---------- 404 ----------
  server.onNotFound([](AsyncWebServerRequest *request) {
    request->send(404, "text/plain", "Not found");
  });

  g_appWs.onEvent([](AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type,
                     void *arg, uint8_t *data, size_t len) {
    (void)server;
    if (type == WS_EVT_CONNECT) {
      if (g_appWs.count() > kMaxAppWsClients) {
        client->close(1008, "too many clients");
        return;
      }
      ++g_activeAppWsClients;
      wxv::cloud::cloudManager().noteLocalAppConnectionState(true);
      client->text(appHelloMessage());
      return;
    }
    if (type == WS_EVT_DISCONNECT) {
      if (g_activeAppWsClients > 0) {
        --g_activeAppWsClients;
      }
      wxv::cloud::cloudManager().noteLocalAppConnectionState(g_activeAppWsClients > 0);
      return;
    }
    if (type == WS_EVT_DATA) {
      AwsFrameInfo *info = reinterpret_cast<AwsFrameInfo *>(arg);
      if (info && info->final && info->index == 0 && info->opcode == WS_TEXT && len == 4 &&
          memcmp(data, "ping", 4) == 0) {
        client->text("{\"type\":\"pong\"}");
      }
    }
  });
  server.addHandler(&g_appWs);

  server.begin();
  webServerRunning = true;
  Serial.println("[Web] Async server started.");
}

#endif




















