#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <RTClib.h>
#include "datetimesettings.h"
#include "noaa.h"
#include "units.h"   // <-- include here so others can use UnitPrefs & formatters

extern RTC_DS3231 rtc;

extern const int scrollDelays[10];

enum AlarmRepeatMode : uint8_t {
    ALARM_REPEAT_NONE = 0,
    ALARM_REPEAT_DAILY = 1,
    ALARM_REPEAT_WEEKLY = 2,
    ALARM_REPEAT_WEEKDAY = 3,
    ALARM_REPEAT_WEEKEND = 4
};

enum DataSourceType : uint8_t {
    DATA_SOURCE_OWM = 0,
    DATA_SOURCE_WEATHERFLOW = 1,
    DATA_SOURCE_NONE = 2,
    DATA_SOURCE_OPEN_METEO = 3
};

enum DeviceLocationMode : uint8_t {
    DEVICE_LOCATION_MODE_CITY = 0,
    DEVICE_LOCATION_MODE_ZIP = 1,
    DEVICE_LOCATION_MODE_LAT_LON = 2
};

// --- Device ---
extern int dayFormat;        // 0 = MM/DD/YYYY, 1 = DD/MM/YYYY
extern int dataSource;       // see DataSourceType
extern int autoRotate;       // 1=on, 0=off
extern int autoRotateInterval;  // seconds between auto rotations
extern int manualScreen;     // 0=Main,1=Weather,2=Forecast,3=Calib
extern String wifiSSID;
extern String wifiPass;
extern bool alarmEnabled[3];
extern int alarmHour[3];
extern int alarmMinute[3];
extern AlarmRepeatMode alarmRepeatMode[3];
extern int alarmWeeklyDay[3];
extern bool alarmOneShotPending[3];
extern bool noaaAlertsEnabled;
extern float noaaLatitude;
extern float noaaLongitude;
extern DeviceLocationMode deviceLocationMode;
extern String deviceLocationCountry;
extern String deviceLocationCity;
extern String deviceLocationPostalCode;
extern String deviceLocationResolvedName;
extern String deviceLocationParsedLocality;
extern String deviceLocationPostalLabelLocality;
extern String deviceLocationReverseLocality;
extern String deviceLocationResolverSource;
extern String deviceLocationResolverStage;
extern String deviceLocationResolverRawLabel;
extern float deviceElevationM;
extern bool deviceElevationAuto;
extern NoaaFetchSource noaaFetchSource;
extern bool debugMemoryLogs;

extern bool setupComplete;       // true once onboarding finished
extern bool initialSetupRequired; // true when device needs first-time setup

// --- Display ---
extern int theme;            // 0 = Day, 1 = Night
extern bool autoThemeSchedule;   // legacy scheduled mode flag
extern bool autoThemeAmbient;    // true when light-sensor driven theme is enabled
extern int autoThemeLightThreshold; // lux threshold for ambient switching
extern int dayThemeStartMinutes;
extern int nightThemeStartMinutes;
static constexpr int LIGHT_GAIN_MIN = 1;
static constexpr int LIGHT_GAIN_MAX = 300;
int normalizeThemeScheduleMinutes(int value);
extern int brightness;       // 1 - 100
extern int scrollSpeed;      // derived from level
extern int verticalScrollSpeed; // independent speed for vertical marquees
extern String customMsg;
extern int scrollLevel;      // <-- fixed name (was scrollingLevel)
extern int verticalScrollLevel;
extern bool autoBrightness;
extern bool sceneClockEnabled;
extern bool systemBusyMessageEnabled;
extern int returnToDefaultSec; // 0 disables auto-return to the default screen
extern int splashDurationSec; // minimum splash display time
extern bool themeRefreshPending;
// --- Forecast UI (WeatherFlow) ---
extern int forecastLinesPerDay;   // 2 or 3
extern int forecastPauseMs;       // pause at header per block
extern int forecastIconSize;      // 0=off, 16=16x16 icons

// --- Weather ---
extern String owmCity;
extern String owmApiKey;
extern int owmCountryIndex;
extern String owmCountryCustom;
extern String wfToken;
extern String wfStationId;

// --- MQTT ---
extern bool mqttEnabled;
extern bool mqttPublishTemp;
extern bool mqttPublishHumidity;
extern bool mqttPublishCO2;
extern bool mqttPublishPressure;
extern bool mqttPublishLight;
extern String mqttHost;
extern uint16_t mqttPort;
extern String mqttUser;
extern String mqttPass;
extern String mqttDeviceId;

// --- Cloud ---
extern bool cloudEnabled;
extern String cloudApiBaseUrl;
extern String cloudRelayUrl;
extern uint32_t cloudHeartbeatIntervalMs;
extern uint32_t cloudReconnectInitialMs;
extern uint32_t cloudReconnectMaxMs;

// --- Calibration ---
extern float tempOffset;   // degrees C
extern int humOffset;    // %
extern int lightGain;    // %
extern int envAlertCo2Threshold;
extern float envAlertTempThresholdC;
extern int envAlertHumidityLowThreshold;
extern int envAlertHumidityHighThreshold;
extern bool envAlertCo2Enabled;
extern bool envAlertTempEnabled;
extern bool envAlertHumidityEnabled;
extern int speakerVolume;  // 0-100
extern int notificationVolume; // 0-100
extern int mp3Volume;      // 0-100
extern int alarmVolume;    // 0-100
extern int mp3PlayMode;    // 0 = Continue, 1 = Repeat 1, 2 = All, 3 = Shuffle
extern int alarmSoundMode; // index into the shared /audio/chimes catalog

void loadSettings();
void saveDeviceSettings();
void saveDisplaySettings();
void saveCalibrationSettings();
void saveAllSettings();
void saveWeatherSettings();
void saveAlarmSettings();
void saveNoaaSettings();
float calculateElevationFromPressureHpa(float pressureHpa);
bool tryAutoSetDeviceElevationFromPressure();
bool deviceLocationCoordinatesValid();
bool resolveDeviceLocationCoordinates(bool persist = true);
bool refineDeviceLocationResolvedNameFromPostal(String &resolvedName);
bool resolvePostalLocationLikeWebUi(const String &postal,
                                    const String &country,
                                    float &latOut,
                                    float &lonOut,
                                    String &cityOut,
                                    String &resolvedOut);
bool resolveWorldTimeLocation(DeviceLocationMode mode,
                              const String &country,
                              const String &city,
                              const String &postal,
                              float &latOut,
                              float &lonOut,
                              String &resolvedNameOut,
                              int &tzIndexOut);
String deviceLocationDisplayResolvedName();
bool refreshDeviceLocationZipDisplayName();
void serviceDeviceLocationZipRefresh(bool wifiConnected);
bool applyTimezoneFromDeviceLocationCoordinates();
const char *deviceLocationModeLabel(DeviceLocationMode mode);
void saveMqttSettings();
void saveCloudSettings();

// --- UI helpers ---
void toggleDayFormat(int dir);
void toggleDataSource(int dir);
void setDataSource(int source);
bool isDataSourceOwm();
bool isDataSourceWeatherFlow();
bool isDataSourceOpenMeteo();
bool isDataSourceForecastModel();
bool isDataSourceNone();
void toggleAutoRotate(int dir);
void setAutoRotateEnabled(bool enabled, bool persist = true);
void setAutoRotateInterval(int seconds, bool persist = true);

void markSetupComplete(bool complete=true);

void toggleTheme(int dir);
void adjustBrightness(int dir);
void adjustScrollSpeed(int dir);
void adjustVerticalScrollSpeed(int dir);

void adjustTempOffset(int dir);
void adjustHumOffset(int dir);
void adjustLightGain(int dir);

void tickAutoThemeSchedule();
void tickAutoThemeAmbient(float lux, bool persist = true, bool force = false);
void forceAutoThemeSchedule();
