#include <Preferences.h>
#include "config.h"
#include "settings.h"
#include "sensors.h"
#include "units.h"   // <-- add this
#include "display.h"
#include "notifications.h"
#include "default_values.h"
#include "noaa.h"
#include "screen_manager.h"
#include "chime_catalog.h"
#include "datetimesettings.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

// Preferences storage object
Preferences prefs;

// ==== Global settings ====
// --- Device ---
int dayFormat = wxv::defaults::kDefaults.dayFormat;        // 0 = MM/DD, 1 = DD/MM
int dataSource = static_cast<int>(wxv::defaults::toStorage(wxv::defaults::kDefaults.provider)); // 0 = OpenWeather, 1 = WeatherFlow, 2 = None
int autoRotate = wxv::defaults::kDefaults.autoRotate;       // 1 = on, 0 = off
int autoRotateInterval = wxv::defaults::kDefaults.autoRotateIntervalSec; // seconds between screen rotations
int manualScreen = wxv::defaults::kDefaults.manualScreen;     // 0 = Main, 1 = Weather, etc.
String wifiSSID = "";
String wifiPass = "";
bool alarmEnabled[3] = {false, false, false};
int alarmHour[3] = {7, 7, 7};
int alarmMinute[3] = {0, 0, 0};
AlarmRepeatMode alarmRepeatMode[3] = {ALARM_REPEAT_NONE, ALARM_REPEAT_NONE, ALARM_REPEAT_NONE};
int alarmWeeklyDay[3] = {1, 1, 1};
bool alarmOneShotPending[3] = {false, false, false};
bool noaaAlertsEnabled = wxv::defaults::kDefaults.noaaAlertsEnabled;
float noaaLatitude = wxv::defaults::kDefaults.noaaLatitude;
float noaaLongitude = wxv::defaults::kDefaults.noaaLongitude;
DeviceLocationMode deviceLocationMode = DEVICE_LOCATION_MODE_LAT_LON;
String deviceLocationCountry = "";
String deviceLocationCity = "";
String deviceLocationPostalCode = "";
String deviceLocationResolvedName = "";
String deviceLocationParsedLocality = "";
String deviceLocationPostalLabelLocality = "";
String deviceLocationReverseLocality = "";
String deviceLocationResolverSource = "";
String deviceLocationResolverStage = "";
String deviceLocationResolverRawLabel = "";
String deviceLocationResolvedTimezoneId = "";
float deviceLocationResolvedApiElevationM = NAN;
float deviceElevationM = wxv::defaults::kDefaults.deviceElevationM;
bool deviceElevationAuto = true;
NoaaFetchSource noaaFetchSource = wxv::defaults::kDefaults.noaaFetchSource;
bool debugMemoryLogs = false;
static bool s_applyingTimezoneFromDeviceLocation = false;

bool setupComplete = false;
bool initialSetupRequired = false;

// --- Display ---
int theme = wxv::defaults::kDefaults.themeIndex;            // 0 = Day, 1 = Night
bool autoThemeSchedule = wxv::defaults::kDefaults.autoThemeScheduleLegacy;
bool autoThemeAmbient = false;
int autoThemeLightThreshold = wxv::defaults::kDefaults.autoThemeLuxThreshold;
int dayThemeStartMinutes = wxv::defaults::kDefaults.dayThemeStartMinutes;
int nightThemeStartMinutes = wxv::defaults::kDefaults.nightThemeStartMinutes;
int brightness = wxv::defaults::kDefaults.brightness;      // 1???100
int scrollSpeed = 150;    // derived from scrollLevel
int verticalScrollSpeed = 150; // independent vertical scroll speed
int scrollLevel = wxv::defaults::kDefaults.scrollLevel;      // 0 (slow) to 9 (fast)
int verticalScrollLevel = wxv::defaults::kDefaults.scrollLevel;
String customMsg = "";
const int scrollDelays[] = {
    wxv::defaults::kScrollDelays[0], wxv::defaults::kScrollDelays[1], wxv::defaults::kScrollDelays[2],
    wxv::defaults::kScrollDelays[3], wxv::defaults::kScrollDelays[4], wxv::defaults::kScrollDelays[5],
    wxv::defaults::kScrollDelays[6], wxv::defaults::kScrollDelays[7], wxv::defaults::kScrollDelays[8],
    wxv::defaults::kScrollDelays[9]};
bool autoBrightness = wxv::defaults::kDefaults.autoBrightnessEnabled;
bool sceneClockEnabled = wxv::defaults::kDefaults.sceneClockEnabled;
bool systemBusyMessageEnabled = false;
int returnToDefaultSec = wxv::defaults::kDefaults.returnToDefaultSec;
int splashDurationSec = wxv::defaults::kDefaults.splashDurationSec;
bool themeRefreshPending = false;
int speakerVolume = wxv::defaults::kDefaults.speakerVolume;
int notificationVolume = wxv::defaults::kDefaults.notificationVolume;
int mp3Volume = wxv::defaults::kDefaults.mp3Volume;
int alarmVolume = wxv::defaults::kDefaults.alarmVolume;
int mp3PlayMode = 0;
int alarmSoundMode = wxv::defaults::kDefaults.alarmSoundMode; // 0=Tone,1=FurElise,2=SwanLake,3=TurkeyMarch,4=Moonlight
int forecastLinesPerDay = wxv::defaults::kDefaults.forecastLinesPerDay;
int forecastPauseMs = wxv::defaults::kDefaults.forecastPauseMs;
int forecastIconSize = wxv::defaults::kDefaults.forecastIconSize;

static constexpr int MINUTES_PER_DAY = 24 * 60;
int normalizeThemeScheduleMinutes(int value)
{
    if (value < 0)
    {
        value %= MINUTES_PER_DAY;
        if (value < 0)
            value += MINUTES_PER_DAY;
    }
    else if (value >= MINUTES_PER_DAY)
    {
        value %= MINUTES_PER_DAY;
    }
    return value;
}

static int determineScheduledTheme(int currentMinutes)
{
    int dayStart = normalizeThemeScheduleMinutes(dayThemeStartMinutes);
    int nightStart = normalizeThemeScheduleMinutes(nightThemeStartMinutes);

    if (dayStart == nightStart)
    {
        // Same time -> treat as always Day.
        return 0;
    }

    if (dayStart < nightStart)
    {
        return (currentMinutes >= dayStart && currentMinutes < nightStart) ? 0 : 1;
    }
    // Day period wraps past midnight
    return (currentMinutes >= dayStart || currentMinutes < nightStart) ? 0 : 1;
}

static unsigned long s_lastAutoThemeCheck = 0;
static int s_lastAppliedScheduledTheme = -1;
static unsigned long s_lastAmbientThemeCheck = 0;
static int s_lastAppliedAmbientTheme = -1;

// --- Weather ---
String owmCity = "";
String owmApiKey = "";
String wfToken = "";
String wfStationId = "";
int owmCountryIndex = 0;
String owmCountryCustom = "";

// --- MQTT ---
bool mqttEnabled = MQTT_ENABLE;
bool mqttPublishTemp = true;
bool mqttPublishHumidity = true;
bool mqttPublishCO2 = true;
bool mqttPublishPressure = true;
bool mqttPublishLight = true;
String mqttHost = MQTT_HOST;
uint16_t mqttPort = MQTT_PORT;
String mqttUser = MQTT_USER;
String mqttPass = MQTT_PASS;
String mqttDeviceId = MQTT_DEVICE_ID;

// --- Cloud ---
bool cloudEnabled = wxv::defaults::kDefaults.cloudEnabled;
String cloudApiBaseUrl = wxv::defaults::kDefaults.cloudApiBaseUrl;
String cloudRelayUrl = wxv::defaults::kDefaults.cloudRelayUrl;
uint32_t cloudHeartbeatIntervalMs = wxv::defaults::kDefaults.cloudHeartbeatIntervalMs;
uint32_t cloudReconnectInitialMs = wxv::defaults::kDefaults.cloudReconnectInitialMs;
uint32_t cloudReconnectMaxMs = wxv::defaults::kDefaults.cloudReconnectMaxMs;

// --- Calibration ---
float tempOffset = wxv::defaults::kTempOffsetDefaultC;   // degrees C
int humOffset = wxv::defaults::kHumOffsetDefault;    // %
int lightGain = wxv::defaults::kLightGainDefaultPercent;  // %
int envAlertCo2Threshold = 1200;
float envAlertTempThresholdC = 26.5f;
int envAlertHumidityLowThreshold = 30;
int envAlertHumidityHighThreshold = 60;
bool envAlertCo2Enabled = wxv::defaults::kDefaults.envAlertCo2Enabled;
bool envAlertTempEnabled = wxv::defaults::kDefaults.envAlertTempEnabled;
bool envAlertHumidityEnabled = wxv::defaults::kDefaults.envAlertHumidityEnabled;

static void applyNoaaBuildDefaults()
{
#if !WXV_ENABLE_NOAA_ALERTS
    noaaAlertsEnabled = false;
#endif
}

namespace
{
constexpr const char *kPrefsKeyOwmCountryCustom = "owmCtryCust";
constexpr const char *kPrefsKeyDeviceElevationM = "devElevM";
constexpr const char *kPrefsKeyDeviceLocationMode = "locMode";
constexpr const char *kPrefsKeyDeviceLocationCountry = "locCountry";
constexpr const char *kPrefsKeyDeviceLocationCity = "locCity";
constexpr const char *kPrefsKeyDeviceLocationPostal = "locPostal";
constexpr const char *kPrefsKeyDeviceLocationResolved = "locResolved";
constexpr const char *kPrefsKeyDeviceLocationParsed = "locParsed";
constexpr const char *kPrefsKeyDeviceLocationPostalLabel = "locPostLbl";
constexpr const char *kPrefsKeyDeviceLocationReverse = "locReverse";
constexpr const char *kPrefsKeyDeviceLocationResolverSource = "locSrc";
constexpr const char *kPrefsKeyDeviceLocationResolverStage = "locStage";
constexpr const char *kPrefsKeyDeviceLocationResolverRaw = "locRaw";
constexpr float kStandardSeaLevelPressureHpa = 1013.25f;
constexpr float kMinElevationPressureHpa = 300.0f;
constexpr float kMaxElevationPressureHpa = 1100.0f;
constexpr float kMinDeviceElevationM = -500.0f;
constexpr float kMaxDeviceElevationM = 9000.0f;
constexpr const char *kGeoUserAgent = "WxVision-Upgrade/1.0";
constexpr uint16_t kGeoHttpTimeoutMs = 12000U;
constexpr const char *kNominatimSearchSuffix = "&format=jsonv2&limit=1&addressdetails=1&namedetails=1&accept-language=en";
constexpr float kEarthRadiusKm = 6371.0f;

String trimCopy(const String &input)
{
    String out = input;
    out.trim();
    return out;
}

String normalizeLocationToken(const String &input)
{
    String out = trimCopy(input);
    if (out.isEmpty())
        return out;

    String normalized;
    normalized.reserve(out.length() + 4);
    char prev = '\0';
    for (size_t i = 0; i < out.length(); ++i)
    {
        const char c = out[i];
        if (c == '_' || c == ',')
        {
            if (!normalized.endsWith(" "))
                normalized += ' ';
            prev = c;
            continue;
        }

        const bool insertSpace =
            i > 0 &&
            c >= 'A' && c <= 'Z' &&
            prev >= 'a' && prev <= 'z' &&
            !normalized.endsWith(" ");
        if (insertSpace)
            normalized += ' ';

        if (c == ' ' && normalized.endsWith(" "))
        {
            prev = c;
            continue;
        }

        normalized += c;
        prev = c;
    }

    normalized.trim();
    return normalized;
}

String normalizePostalToken(const String &input)
{
    String out = trimCopy(input);
    out.toUpperCase();

    String normalized;
    normalized.reserve(out.length());
    for (size_t i = 0; i < out.length(); ++i)
    {
        const char c = out[i];
        if ((c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || c == ' ')
        {
            normalized += c;
        }
    }

    normalized.trim();
    return normalized;
}

String titleCaseLocationName(const String &input)
{
    String out = trimCopy(input);
    if (out.isEmpty())
        return out;

    bool makeUpper = true;
    for (size_t i = 0; i < out.length(); ++i)
    {
        char c = out[i];
        if (isalpha(static_cast<unsigned char>(c)))
        {
            out.setCharAt(i, makeUpper ? static_cast<char>(toupper(c)) : static_cast<char>(tolower(c)));
            makeUpper = false;
        }
        else
        {
            makeUpper = (c == ' ' || c == '-' || c == '/' || c == '(');
        }
    }
    return out;
}

String upperCountryCode(const String &input)
{
    String out = trimCopy(input);
    out.toUpperCase();
    return out;
}

String normalizeCountryForGeocoding(const String &input)
{
    String out = trimCopy(input);
    if (out.isEmpty())
        return out;

    const int openParen = out.lastIndexOf('(');
    const int closeParen = out.lastIndexOf(')');
    if (openParen >= 0 && closeParen > openParen)
    {
        String parenCode = trimCopy(out.substring(openParen + 1, closeParen));
        if (parenCode.length() == 2)
        {
            parenCode.toUpperCase();
            return parenCode;
        }
    }

    String folded = upperCountryCode(out);
    folded.replace(".", "");
    folded.replace(",", "");

    if (folded == "UNITED STATES" || folded == "UNITED STATES OF AMERICA" || folded == "USA" || folded == "US")
        return "US";
    if (folded == "UNITED KINGDOM" || folded == "GREAT BRITAIN" || folded == "BRITAIN" || folded == "GB" || folded == "UK")
        return "GB";
    if (folded == "VIETNAM" || folded == "VIET NAM" || folded == "VN")
        return "VN";
    if (folded == "JAPAN" || folded == "JP")
        return "JP";
    if (folded == "GERMANY" || folded == "DE")
        return "DE";
    if (folded == "INDIA" || folded == "IN")
        return "IN";
    if (folded == "FRANCE" || folded == "FR")
        return "FR";
    if (folded == "CANADA" || folded == "CA")
        return "CA";
    if (folded == "AUSTRALIA" || folded == "AU")
        return "AU";
    if (folded == "BRAZIL" || folded == "BRASIL" || folded == "BR")
        return "BR";

    return out;
}

String buildResolvedLocationLabel(const String &placeName, const String &countryCode)
{
    String place = titleCaseLocationName(placeName);
    String cc = upperCountryCode(countryCode);
    if (place.isEmpty())
        return cc;
    if (cc.isEmpty())
        return place;
    return place + ", " + cc;
}

String extractDisplayNameLocality(const String &displayName)
{
    String value = trimCopy(displayName);
    if (value.isEmpty())
        return "";

    const int firstComma = value.indexOf(',');
    if (firstComma < 0)
        return value;

    const int secondComma = value.indexOf(',', firstComma + 1);
    String segment = (secondComma > firstComma)
                         ? value.substring(firstComma + 1, secondComma)
                         : value.substring(firstComma + 1);
    segment.trim();
    return segment;
}

bool resolvedLabelLooksLikePostal(const String &resolvedLabel, const String &postal)
{
    const String label = upperCountryCode(resolvedLabel);
    const String normalizedPostal = normalizePostalToken(postal);
    if (label.isEmpty() || normalizedPostal.isEmpty())
        return false;

    if (label == normalizedPostal)
        return true;
    if (label.startsWith(normalizedPostal + ","))
        return true;
    return false;
}

bool localityLooksLikePostal(const String &locality, const String &postal)
{
    const String normalizedLocality = normalizePostalToken(locality);
    const String normalizedPostal = normalizePostalToken(postal);
    if (normalizedLocality.isEmpty() || normalizedPostal.isEmpty())
        return false;
    return normalizedLocality == normalizedPostal;
}

String extractPlaceNameFromAddressObject(JsonObjectConst address)
{
    if (address.isNull())
        return "";

    const char *value = address["city"] | nullptr;
    if (value != nullptr && strlen(value) > 0)
        return String(value);
    value = address["town"] | nullptr;
    if (value != nullptr && strlen(value) > 0)
        return String(value);
    value = address["village"] | nullptr;
    if (value != nullptr && strlen(value) > 0)
        return String(value);
    value = address["municipality"] | nullptr;
    if (value != nullptr && strlen(value) > 0)
        return String(value);
    value = address["hamlet"] | nullptr;
    if (value != nullptr && strlen(value) > 0)
        return String(value);
    value = address["suburb"] | nullptr;
    if (value != nullptr && strlen(value) > 0)
        return String(value);
    value = address["borough"] | nullptr;
    if (value != nullptr && strlen(value) > 0)
        return String(value);
    value = address["county"] | nullptr;
    if (value != nullptr && strlen(value) > 0)
        return String(value);
    value = address["state"] | nullptr;
    if (value != nullptr && strlen(value) > 0)
        return String(value);
    return "";
}

String extractCountryCodeFromAddressObject(JsonObjectConst address)
{
    if (address.isNull())
        return "";
    const char *countryCode = address["country_code"] | nullptr;
    return (countryCode != nullptr) ? String(countryCode) : "";
}

const char *getJsonStringOrNull(JsonObjectConst obj, const char *key)
{
    if (obj.isNull())
        return nullptr;
    JsonVariantConst value = obj[key];
    if (value.isNull() || !value.is<const char *>())
        return nullptr;
    const char *text = value.as<const char *>();
    return (text != nullptr && text[0] != '\0') ? text : nullptr;
}

String getInternationalName(JsonObjectConst item)
{
    JsonObjectConst namedetails = item["namedetails"].as<JsonObjectConst>();
    const char *en = getJsonStringOrNull(namedetails, "name:en");
    if (en != nullptr)
        return String(en);
    const char *intl = getJsonStringOrNull(namedetails, "name:int");
    if (intl != nullptr)
        return String(intl);
    return "";
}

String buildResolvedLocationNameFromItem(JsonObjectConst item, const String &fallbackLocality)
{
    String locality = getInternationalName(item);
    JsonObjectConst address = item["address"].as<JsonObjectConst>();
    if (locality.isEmpty())
    {
        locality = extractPlaceNameFromAddressObject(address);
    }
    if (locality.isEmpty())
    {
        locality = trimCopy(fallbackLocality);
    }

    const char *countryCode = getJsonStringOrNull(address, "country_code");
    const char *country = getJsonStringOrNull(address, "country");
    if (!locality.isEmpty())
    {
        if (countryCode != nullptr)
            return buildResolvedLocationLabel(locality, String(countryCode));
        if (country != nullptr)
            return titleCaseLocationName(locality) + ", " + String(country);
        return titleCaseLocationName(locality);
    }

    const char *displayName = getJsonStringOrNull(item, "display_name");
    return (displayName != nullptr) ? trimCopy(String(displayName)) : "";
}

String buildResolvedLocationFallback(DeviceLocationMode mode,
                                     const String &city,
                                     const String &postal,
                                     const String &country,
                                     float lat,
                                     float lon)
{
    String resolved;
    if (mode == DEVICE_LOCATION_MODE_CITY)
    {
        resolved = buildResolvedLocationLabel(normalizeLocationToken(city), country);
    }
    else if (mode == DEVICE_LOCATION_MODE_ZIP)
    {
        const String normalizedCity = normalizeLocationToken(city);
        if (!normalizedCity.isEmpty() &&
            !localityLooksLikePostal(normalizedCity, postal))
        {
            resolved = buildResolvedLocationLabel(normalizedCity, country);
        }
        else
        {
            resolved = buildResolvedLocationLabel(normalizePostalToken(postal), country);
        }
    }
    else if (isfinite(lat) && isfinite(lon))
    {
        resolved = String(lat, 4) + ", " + String(lon, 4);
    }

    resolved.trim();
    return resolved;
}

String urlEncodeComponent(const String &input)
{
    String out;
    out.reserve(input.length() * 3);
    static const char *hex = "0123456789ABCDEF";
    for (size_t i = 0; i < input.length(); ++i)
    {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if ((c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~')
        {
            out += static_cast<char>(c);
        }
        else if (c == ' ')
        {
            out += "%20";
        }
        else
        {
            out += '%';
            out += hex[(c >> 4) & 0x0F];
            out += hex[c & 0x0F];
        }
    }
    return out;
}

bool parseLocationResponse(const String &body, float &latOut, float &lonOut, String &resolvedOut, const String &fallbackLocality)
{
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);
    if (err || !doc.is<JsonArray>())
        return false;

    JsonArray arr = doc.as<JsonArray>();
    if (arr.isNull() || arr.size() == 0)
        return false;

    JsonObject first = arr[0].as<JsonObject>();
    if (first.isNull())
        return false;

    const char *latText = first["lat"] | nullptr;
    const char *lonText = first["lon"] | nullptr;
    if (latText == nullptr || lonText == nullptr)
        return false;

    const float lat = String(latText).toFloat();
    const float lon = String(lonText).toFloat();
    if (!isfinite(lat) || !isfinite(lon) ||
        lat < -90.0f || lat > 90.0f ||
        lon < -180.0f || lon > 180.0f)
    {
        return false;
    }

    latOut = lat;
    lonOut = lon;
    JsonObjectConst address = first["address"].as<JsonObjectConst>();
    String placeName = getInternationalName(first);
    if (placeName.isEmpty())
        placeName = extractPlaceNameFromAddressObject(address);
    if (placeName.isEmpty())
        placeName = trimCopy(fallbackLocality);

    resolvedOut = buildResolvedLocationNameFromItem(first, fallbackLocality);
    const char *displayName = getJsonStringOrNull(first, "display_name");
    deviceLocationResolverRawLabel = (displayName != nullptr) ? String(displayName) : "";
    resolvedOut.trim();
    deviceLocationParsedLocality = placeName;
    Serial.printf("[Location] Parsed locality='%s' country='%s'\n",
                  placeName.c_str(),
                  extractCountryCodeFromAddressObject(address).c_str());
    return true;
}

bool parseOpenMeteoLocationResponse(const String &body, float &latOut, float &lonOut, String &resolvedOut)
{
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);
    if (err || !doc.is<JsonObject>())
    {
        Serial.printf("[Location] Open-Meteo JSON parse failed: %s\n", err.c_str());
        return false;
    }

    JsonArray results = doc["results"].as<JsonArray>();
    if (results.isNull() || results.size() == 0)
        return false;

    JsonObject first = results[0].as<JsonObject>();
    if (first.isNull())
        return false;

    const float lat = first["latitude"] | NAN;
    const float lon = first["longitude"] | NAN;
    if (!isfinite(lat) || !isfinite(lon) ||
        lat < -90.0f || lat > 90.0f ||
        lon < -180.0f || lon > 180.0f)
    {
        return false;
    }

    latOut = lat;
    lonOut = lon;
    const float elevation = first["elevation"] | NAN;
    deviceLocationResolvedApiElevationM = isfinite(elevation) ? elevation : NAN;
    const char *name = first["name"] | nullptr;
    const char *countryCode = first["country_code"] | nullptr;
    deviceLocationParsedLocality = (name != nullptr) ? String(name) : "";
    deviceLocationResolverRawLabel = deviceLocationParsedLocality;
    resolvedOut = buildResolvedLocationLabel((name != nullptr) ? String(name) : "",
                                             (countryCode != nullptr) ? String(countryCode) : "");
    return true;
}

bool parseZippopotamPostalResponse(const String &body,
                                   const String &postal,
                                   float &latOut,
                                   float &lonOut,
                                   String &resolvedOut)
{
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);
    if (err || !doc.is<JsonObject>())
        return false;

    JsonArray places = doc["places"].as<JsonArray>();
    if (places.isNull() || places.size() == 0)
        return false;

    JsonObject first = places[0].as<JsonObject>();
    if (first.isNull())
        return false;

    const char *latText = first["latitude"] | nullptr;
    const char *lonText = first["longitude"] | nullptr;
    if (latText == nullptr || lonText == nullptr)
        return false;

    const float lat = String(latText).toFloat();
    const float lon = String(lonText).toFloat();
    if (!isfinite(lat) || !isfinite(lon) ||
        lat < -90.0f || lat > 90.0f ||
        lon < -180.0f || lon > 180.0f)
    {
        return false;
    }

    latOut = lat;
    lonOut = lon;

    const char *placeName = first["place name"] | nullptr;
    const char *countryCode = doc["country abbreviation"] | nullptr;
    deviceLocationParsedLocality = (placeName != nullptr) ? String(placeName) : "";
    deviceLocationPostalLabelLocality = deviceLocationParsedLocality;
    deviceLocationResolverRawLabel = deviceLocationParsedLocality;
    resolvedOut = buildResolvedLocationLabel(deviceLocationParsedLocality,
                                             (countryCode != nullptr) ? String(countryCode) : "");
    if (resolvedLabelLooksLikePostal(resolvedOut, postal))
        return false;
    return !resolvedOut.isEmpty();
}

bool httpGetLocationJson(const String &url, String &bodyOut)
{
    HTTPClient http;
    http.setTimeout(kGeoHttpTimeoutMs);
    http.setUserAgent(kGeoUserAgent);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

    if (url.startsWith("https://"))
    {
        WiFiClientSecure client;
        client.setInsecure();
        if (!http.begin(client, url))
            return false;

        http.addHeader("Accept", "application/json");
        const int code = http.GET();
        if (code != HTTP_CODE_OK)
        {
            Serial.printf("[Location] HTTP %d for %s\n", code, url.c_str());
            http.end();
            return false;
        }

        bodyOut = http.getString();
        Serial.printf("[Location] HTTP 200 (%u bytes)\n", static_cast<unsigned>(bodyOut.length()));
        http.end();
        return bodyOut.length() > 0;
    }

    WiFiClient client;
    if (!http.begin(client, url))
        return false;

    http.addHeader("Accept", "application/json");
    const int code = http.GET();
    if (code != HTTP_CODE_OK)
    {
        Serial.printf("[Location] HTTP %d for %s\n", code, url.c_str());
        http.end();
        return false;
    }

    bodyOut = http.getString();
    Serial.printf("[Location] HTTP 200 (%u bytes)\n", static_cast<unsigned>(bodyOut.length()));
    http.end();
    return bodyOut.length() > 0;
}

bool lookupTimezoneIdFromCoordinates(float lat,
                                     float lon,
                                     String &timezoneIdOut,
                                     int &utcOffsetSecondsOut)
{
    timezoneIdOut = "";
    utcOffsetSecondsOut = 0;

    if (!isfinite(lat) || !isfinite(lon) ||
        lat < -90.0f || lat > 90.0f ||
        lon < -180.0f || lon > 180.0f)
    {
        return false;
    }

    const String url =
        "https://api.open-meteo.com/v1/forecast?latitude=" + String(lat, 6) +
        "&longitude=" + String(lon, 6) +
        "&current=temperature_2m&timezone=auto";

    String body;
    if (!httpGetLocationJson(url, body))
        return false;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);
    if (err || !doc.is<JsonObject>())
        return false;

    const char *timezone = doc["timezone"] | nullptr;
    if (timezone == nullptr || timezone[0] == '\0')
        return false;

    timezoneIdOut = String(timezone);
    utcOffsetSecondsOut = doc["utc_offset_seconds"] | 0;
    return true;
}

float greatCircleDistanceKm(float latA, float lonA, float latB, float lonB);

bool getCurrentUtcForTimezoneMatch(DateTime &utcOut)
{
    const time_t nowEpoch = time(nullptr);
    if (nowEpoch >= 1577836800)
    {
        utcOut = DateTime(static_cast<uint32_t>(nowEpoch));
        return true;
    }
    return false;
}

int bestTimezoneIndexForLocation(float lat,
                                 float lon,
                                 const String &timezoneId,
                                 int utcOffsetSeconds)
{
    const int exactIndex = timezoneIndexFromId(timezoneId.c_str());
    if (exactIndex >= 0)
        return exactIndex;

    int bestIndex = -1;
    float bestDistanceKm = INFINITY;

    DateTime utcNow;
    const bool haveUtcNow = getCurrentUtcForTimezoneMatch(utcNow);
    const bool haveOffset = (utcOffsetSeconds % 60) == 0;
    const int targetOffsetMinutes = utcOffsetSeconds / 60;

    if (haveUtcNow && haveOffset)
    {
        for (size_t i = 0; i < timezoneCount(); ++i)
        {
            const TimezoneInfo &tz = timezoneInfoAt(i);
            if (!isfinite(tz.latitude) || !isfinite(tz.longitude))
                continue;
            if (timezoneOffsetForUtcAtIndex(static_cast<int>(i), utcNow) != targetOffsetMinutes)
                continue;

            const float distanceKm = greatCircleDistanceKm(lat, lon, tz.latitude, tz.longitude);
            if (distanceKm < bestDistanceKm)
            {
                bestDistanceKm = distanceKm;
                bestIndex = static_cast<int>(i);
            }
        }
        if (bestIndex >= 0)
            return bestIndex;
    }

    if (haveOffset)
    {
        for (size_t i = 0; i < timezoneCount(); ++i)
        {
            const TimezoneInfo &tz = timezoneInfoAt(i);
            if (!isfinite(tz.latitude) || !isfinite(tz.longitude))
                continue;
            if (tz.offsetMinutes != targetOffsetMinutes)
                continue;

            const float distanceKm = greatCircleDistanceKm(lat, lon, tz.latitude, tz.longitude);
            if (distanceKm < bestDistanceKm)
            {
                bestDistanceKm = distanceKm;
                bestIndex = static_cast<int>(i);
            }
        }
        if (bestIndex >= 0)
            return bestIndex;
    }

    bestIndex = -1;
    bestDistanceKm = INFINITY;
    for (size_t i = 0; i < timezoneCount(); ++i)
    {
        const TimezoneInfo &tz = timezoneInfoAt(i);
        if (!isfinite(tz.latitude) || !isfinite(tz.longitude))
            continue;

        const float distanceKm = greatCircleDistanceKm(lat, lon, tz.latitude, tz.longitude);
        if (distanceKm < bestDistanceKm)
        {
            bestDistanceKm = distanceKm;
            bestIndex = static_cast<int>(i);
        }
    }

    return bestIndex;
}

String firstLocationSegment(const String &value)
{
    String text = trimCopy(value);
    const int comma = text.indexOf(',');
    if (comma >= 0)
        text = text.substring(0, comma);
    text.trim();
    return text;
}

int timezoneIndexForDeviceLocationLabel()
{
    String candidateCity = trimCopy(deviceLocationCity);
    if (candidateCity.isEmpty())
        candidateCity = trimCopy(deviceLocationPostalLabelLocality);
    if (candidateCity.isEmpty())
        candidateCity = trimCopy(deviceLocationParsedLocality);
    if (candidateCity.isEmpty())
        candidateCity = trimCopy(deviceLocationReverseLocality);
    if (candidateCity.isEmpty())
        candidateCity = firstLocationSegment(deviceLocationResolvedName);

    candidateCity = normalizeLocationToken(candidateCity);
    const String candidateCountry = normalizeCountryForGeocoding(deviceLocationCountry);
    if (candidateCity.isEmpty())
        return -1;

    for (size_t i = 0; i < timezoneCount(); ++i)
    {
        const TimezoneInfo &tz = timezoneInfoAt(i);
        const String tzCity = normalizeLocationToken(String(tz.city));
        const String tzCountry = normalizeCountryForGeocoding(String(tz.country));
        if (!candidateCity.equalsIgnoreCase(tzCity))
            continue;
        if (!candidateCountry.isEmpty() && !tzCountry.isEmpty() &&
            !candidateCountry.equalsIgnoreCase(tzCountry))
            continue;
        return static_cast<int>(i);
    }

    return -1;
}

static int timezoneIndexForWorldTimeCity(const String &cityInput, const String &countryInput)
{
    String candidateCity = normalizeLocationToken(cityInput);
    const String candidateCountry = normalizeCountryForGeocoding(countryInput);
    if (candidateCity.isEmpty())
        return -1;

    for (size_t i = 0; i < timezoneCount(); ++i)
    {
        const TimezoneInfo &tz = timezoneInfoAt(i);
        const String tzCity = normalizeLocationToken(String(tz.city));
        const String tzCountry = normalizeCountryForGeocoding(String(tz.country));
        if (!candidateCity.equalsIgnoreCase(tzCity))
            continue;
        if (!candidateCountry.isEmpty() && !tzCountry.isEmpty() &&
            !candidateCountry.equalsIgnoreCase(tzCountry))
            continue;
        return static_cast<int>(i);
    }

    return -1;
}

bool geocodePostalLocationZippopotam(String postal, String country, float &latOut, float &lonOut, String &resolvedOut)
{
    postal = normalizePostalToken(postal);
    country = normalizeCountryForGeocoding(country);
    if (postal.isEmpty() || country.length() != 2)
    {
        deviceLocationResolverStage = "zippopotam-skip";
        return false;
    }

    String cc = country;
    cc.toLowerCase();
    deviceLocationResolverSource = "zippopotam-postal";
    deviceLocationResolverStage = "zippopotam-request";
    // Use plain HTTP here to match the browser behavior more reliably on-device
    // and avoid TLS allocation failures that can force a poorer postal fallback.
    const String url = "http://api.zippopotam.us/" + urlEncodeComponent(cc) + "/" + urlEncodeComponent(postal);
    String body;
    if (!httpGetLocationJson(url, body))
    {
        deviceLocationResolverStage = "zippopotam-http-fail";
        return false;
    }
    if (!parseZippopotamPostalResponse(body, postal, latOut, lonOut, resolvedOut))
    {
        deviceLocationResolverStage = "zippopotam-parse-fail";
        return false;
    }
    deviceLocationResolverStage = "zippopotam-ok";
    return true;
}

bool geocodeCityLocationOpenMeteo(String city, String country, float &latOut, float &lonOut, String &resolvedOut)
{
    city = normalizeLocationToken(city);
    country = trimCopy(country);
    if (city.isEmpty())
        return false;

    String url = "https://geocoding-api.open-meteo.com/v1/search?count=1&language=en&format=json&name=" +
                 urlEncodeComponent(city);
    if (!country.isEmpty() && country.length() == 2)
    {
        String cc = country;
        cc.toUpperCase();
        url += "&countryCode=" + urlEncodeComponent(cc);
    }

    String body;
    if (httpGetLocationJson(url, body) && parseOpenMeteoLocationResponse(body, latOut, lonOut, resolvedOut))
        return true;

    if (!country.isEmpty())
    {
        const String fallbackQuery = city + ", " + country;
        url = "https://geocoding-api.open-meteo.com/v1/search?count=1&language=en&format=json&name=" +
              urlEncodeComponent(fallbackQuery);
        if (httpGetLocationJson(url, body) && parseOpenMeteoLocationResponse(body, latOut, lonOut, resolvedOut))
            return true;
    }

    return false;
}

bool geocodePostalLocationOpenMeteo(String postal, String country, float &latOut, float &lonOut, String &resolvedOut)
{
    postal = normalizePostalToken(postal);
    country = trimCopy(country);
    if (postal.isEmpty())
        return false;

    String url = "https://geocoding-api.open-meteo.com/v1/search?count=1&language=en&format=json&name=" +
                 urlEncodeComponent(postal);
    if (!country.isEmpty() && country.length() == 2)
    {
        String cc = country;
        cc.toUpperCase();
        url += "&countryCode=" + urlEncodeComponent(cc);
    }

    String body;
    if (httpGetLocationJson(url, body) && parseOpenMeteoLocationResponse(body, latOut, lonOut, resolvedOut))
        return true;

    if (!country.isEmpty())
    {
        const String fallbackQuery = postal + ", " + country;
        url = "https://geocoding-api.open-meteo.com/v1/search?count=1&language=en&format=json&name=" +
              urlEncodeComponent(fallbackQuery);
        if (httpGetLocationJson(url, body) && parseOpenMeteoLocationResponse(body, latOut, lonOut, resolvedOut))
            return true;
    }

    return false;
}

bool lookupPostalResolvedLabelOpenMeteo(String postal, String country, String &resolvedOut)
{
    float lat = NAN;
    float lon = NAN;
    String openMeteoResolved;
    if (!geocodePostalLocationOpenMeteo(postal, country, lat, lon, openMeteoResolved))
        return false;

    if (resolvedLabelLooksLikePostal(openMeteoResolved, postal))
        return false;

    resolvedOut = trimCopy(openMeteoResolved);
    deviceLocationPostalLabelLocality = deviceLocationParsedLocality;
    deviceLocationResolverSource = "open-meteo-postal-label";
    return !resolvedOut.isEmpty();
}

bool geocodeCityLocation(String city, String country, float &latOut, float &lonOut, String &resolvedOut)
{
    city = normalizeLocationToken(city);
    country.trim();
    if (city.isEmpty())
        return false;

    String url = "https://nominatim.openstreetmap.org/search?city=" +
                 urlEncodeComponent(city);
    if (!country.isEmpty())
    {
        if (country.length() == 2)
        {
            String cc = country;
            cc.toLowerCase();
            url += "&countrycodes=" + urlEncodeComponent(cc);
        }
        else
        {
            url += "&country=" + urlEncodeComponent(country);
        }
    }
    url += kNominatimSearchSuffix;

    String body;
    if (httpGetLocationJson(url, body) && parseLocationResponse(body, latOut, lonOut, resolvedOut, city))
    {
        deviceLocationResolverSource = "nominatim-city-structured";
        return true;
    }

    String fallbackText = city;
    if (!country.isEmpty())
        fallbackText += ", " + country;
    url = "https://nominatim.openstreetmap.org/search?q=" +
          urlEncodeComponent(fallbackText) + kNominatimSearchSuffix;
    if (httpGetLocationJson(url, body) && parseLocationResponse(body, latOut, lonOut, resolvedOut, city))
    {
        deviceLocationResolverSource = "nominatim-city-q-country";
        return true;
    }

    url = "https://nominatim.openstreetmap.org/search?q=" +
          urlEncodeComponent(city) + kNominatimSearchSuffix;
    if (httpGetLocationJson(url, body) && parseLocationResponse(body, latOut, lonOut, resolvedOut, city))
    {
        deviceLocationResolverSource = "nominatim-city-q";
        return true;
    }

    // Fallback provider: Open-Meteo geocoding is more tolerant of fuzzy city inputs.
    const bool ok = geocodeCityLocationOpenMeteo(city, country, latOut, lonOut, resolvedOut);
    if (ok)
        deviceLocationResolverSource = "open-meteo-city";
    return ok;
}

bool geocodePostalLocation(String postal, String country, float &latOut, float &lonOut, String &resolvedOut)
{
    postal = normalizePostalToken(postal);
    country.trim();
    if (postal.isEmpty())
        return false;

    if (geocodePostalLocationZippopotam(postal, country, latOut, lonOut, resolvedOut))
        return true;

    String url = "https://nominatim.openstreetmap.org/search?postalcode=" +
                 urlEncodeComponent(postal);
    if (!country.isEmpty())
    {
        if (country.length() == 2)
        {
            String cc = country;
            cc.toLowerCase();
            url += "&countrycodes=" + urlEncodeComponent(cc);
        }
        else
        {
            url += "&country=" + urlEncodeComponent(country);
        }
    }
    url += kNominatimSearchSuffix;

    String body;
    if (httpGetLocationJson(url, body) && parseLocationResponse(body, latOut, lonOut, resolvedOut, ""))
    {
        deviceLocationResolverSource = "nominatim-postal-structured";
        return true;
    }

    String fallbackText = postal;
    if (!country.isEmpty())
        fallbackText += ", " + country;
    url = "https://nominatim.openstreetmap.org/search?q=" +
          urlEncodeComponent(fallbackText) + kNominatimSearchSuffix;
    if (httpGetLocationJson(url, body) && parseLocationResponse(body, latOut, lonOut, resolvedOut, ""))
    {
        deviceLocationResolverSource = "nominatim-postal-q-country";
        return true;
    }

    url = "https://nominatim.openstreetmap.org/search?q=" +
          urlEncodeComponent(postal) + kNominatimSearchSuffix;
    if (httpGetLocationJson(url, body) && parseLocationResponse(body, latOut, lonOut, resolvedOut, ""))
    {
        deviceLocationResolverSource = "nominatim-postal-q";
        return true;
    }

    // Fallback provider for postal code lookups.
    const bool ok = geocodePostalLocationOpenMeteo(postal, country, latOut, lonOut, resolvedOut);
    if (ok)
        deviceLocationResolverSource = "open-meteo-postal";
    return ok;
}

bool lookupPostalResolvedLabel(String postal, String country, String &resolvedOut)
{
    postal = normalizePostalToken(postal);
    country = trimCopy(country);
    if (postal.isEmpty())
        return false;

    String url = "https://nominatim.openstreetmap.org/search?postalcode=" + urlEncodeComponent(postal);
    if (!country.isEmpty())
    {
        if (country.length() == 2)
        {
            String cc = country;
            cc.toLowerCase();
            url += "&countrycodes=" + urlEncodeComponent(cc);
        }
        else
        {
            url += "&country=" + urlEncodeComponent(country);
        }
    }
    url += kNominatimSearchSuffix;

    String body;
    if (!httpGetLocationJson(url, body))
        return false;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);
    if (err || !doc.is<JsonArray>())
        return false;

    JsonArray arr = doc.as<JsonArray>();
    if (arr.isNull() || arr.size() == 0)
        return false;

    JsonObjectConst item = arr[0].as<JsonObjectConst>();
    if (item.isNull())
        return false;

    JsonObjectConst address = item["address"].as<JsonObjectConst>();
    String placeName = extractPlaceNameFromAddressObject(address);
    if (placeName.isEmpty())
    {
        const char *displayName = item["display_name"] | nullptr;
        if (displayName != nullptr)
            placeName = extractDisplayNameLocality(String(displayName));
    }

    resolvedOut = buildResolvedLocationLabel(placeName, extractCountryCodeFromAddressObject(address));
    resolvedOut.trim();
    if (resolvedOut.isEmpty())
        return false;

    deviceLocationPostalLabelLocality = placeName;
    deviceLocationResolverRawLabel = resolvedOut;
    Serial.printf("[Location] Postal label locality='%s'\n", placeName.c_str());
    return true;
}

bool reverseGeocodeLocation(float lat, float lon, String &resolvedOut)
{
    if (!isfinite(lat) || !isfinite(lon) ||
        lat < -90.0f || lat > 90.0f ||
        lon < -180.0f || lon > 180.0f)
    {
        return false;
    }

    String body;
    String url = "https://nominatim.openstreetmap.org/reverse?lat=" +
                 String(lat, 6) + "&lon=" + String(lon, 6) +
                 "&zoom=12&format=jsonv2&addressdetails=1&namedetails=1&accept-language=en";
    if (!httpGetLocationJson(url, body))
        return false;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);
    if (err || !doc.is<JsonObject>())
        return false;

    JsonObjectConst address = doc["address"].as<JsonObjectConst>();
    String placeName = extractPlaceNameFromAddressObject(address);
    resolvedOut = buildResolvedLocationLabel(placeName, extractCountryCodeFromAddressObject(address));
    if (resolvedOut.isEmpty())
    {
        const char *displayName = doc["display_name"] | nullptr;
        if (displayName != nullptr)
            resolvedOut = trimCopy(String(displayName));
    }
    deviceLocationReverseLocality = placeName;
    deviceLocationResolverRawLabel = resolvedOut;
    Serial.printf("[Location] Reverse locality='%s' country='%s'\n",
                  placeName.c_str(),
                  extractCountryCodeFromAddressObject(address).c_str());
    return !resolvedOut.isEmpty();
}

float degreesToRadians(float degrees)
{
    return degrees * 0.01745329251994329577f;
}

float greatCircleDistanceKm(float latA, float lonA, float latB, float lonB)
{
    const float dLat = degreesToRadians(latB - latA);
    const float dLon = degreesToRadians(lonB - lonA);
    const float radLatA = degreesToRadians(latA);
    const float radLatB = degreesToRadians(latB);
    const float sinHalfLat = sinf(dLat * 0.5f);
    const float sinHalfLon = sinf(dLon * 0.5f);
    const float a = sinHalfLat * sinHalfLat +
                    cosf(radLatA) * cosf(radLatB) * sinHalfLon * sinHalfLon;
    const float c = 2.0f * atan2f(sqrtf(a), sqrtf(fmaxf(0.0f, 1.0f - a)));
    return kEarthRadiusKm * c;
}
}

float calculateElevationFromPressureHpa(float pressureHpa)
{
    if (!isfinite(pressureHpa) ||
        pressureHpa < kMinElevationPressureHpa ||
        pressureHpa > kMaxElevationPressureHpa)
    {
        return NAN;
    }

    const float elevation = 44330.0f * (1.0f - powf(pressureHpa / kStandardSeaLevelPressureHpa, 0.19029495f));
    return constrain(elevation, kMinDeviceElevationM, kMaxDeviceElevationM);
}

bool tryAutoSetDeviceElevationFromPressure()
{
    if (!deviceElevationAuto || !bmp280Ready)
    {
        return false;
    }

    const float calculated = calculateElevationFromPressureHpa(bmp280_pressure);
    if (!isfinite(calculated))
    {
        return false;
    }

    deviceElevationM = calculated;
    saveNoaaSettings();
    return true;
}

bool deviceLocationCoordinatesValid()
{
    return isfinite(noaaLatitude) && isfinite(noaaLongitude) &&
           noaaLatitude >= -90.0f && noaaLatitude <= 90.0f &&
           noaaLongitude >= -180.0f && noaaLongitude <= 180.0f &&
           !(fabs(noaaLatitude) < 0.001f && fabs(noaaLongitude) < 0.001f);
}

bool resolvePostalLocationLikeWebUi(const String &postalInput,
                                    const String &countryInput,
                                    float &latOut,
                                    float &lonOut,
                                    String &cityOut,
                                    String &resolvedOut)
{
    String postal = normalizePostalToken(postalInput);
    String country = normalizeCountryForGeocoding(countryInput);
    cityOut = "";
    resolvedOut = "";

    if (postal.isEmpty())
        return false;

    if (country == "US")
    {
        const String url = "http://api.zippopotam.us/us/" + urlEncodeComponent(postal);
        String body;
        if (httpGetLocationJson(url, body))
        {
            auto extractQuotedField = [&](const char *fieldName) -> String
            {
                const String needle = "\"" + String(fieldName) + "\": \"";
                const int start = body.indexOf(needle);
                if (start < 0)
                    return "";
                const int valueStart = start + needle.length();
                const int valueEnd = body.indexOf('"', valueStart);
                if (valueEnd < 0)
                    return "";
                return body.substring(valueStart, valueEnd);
            };

            const String placeName = trimCopy(extractQuotedField("place name"));
            const String latText = extractQuotedField("latitude");
            const String lonText = extractQuotedField("longitude");
            if (!placeName.isEmpty() && !latText.isEmpty() && !lonText.isEmpty())
            {
                cityOut = placeName;
                if (!localityLooksLikePostal(cityOut, postal))
                {
                    char *latEnd = nullptr;
                    char *lonEnd = nullptr;
                    const char *latPtr = latText.c_str();
                    const char *lonPtr = lonText.c_str();
                    const float parsedLat = strtof(latPtr, &latEnd);
                    const float parsedLon = strtof(lonPtr, &lonEnd);
                    const bool validLat = (latEnd != latPtr) && isfinite(parsedLat) && parsedLat >= -90.0f && parsedLat <= 90.0f;
                    const bool validLon = (lonEnd != lonPtr) && isfinite(parsedLon) && parsedLon >= -180.0f && parsedLon <= 180.0f;
                    if (!validLat || !validLon)
                        return false;
                    latOut = parsedLat;
                    lonOut = parsedLon;
                    resolvedOut = buildResolvedLocationLabel(cityOut, country);
                    deviceLocationParsedLocality = cityOut;
                    deviceLocationPostalLabelLocality = cityOut;
                    deviceLocationResolverRawLabel = cityOut;
                    deviceLocationResolverSource = "webui-like-zippopotam";
                    deviceLocationResolverStage = "webui-like-zip";
                    return true;
                }
            }
        }
    }

    String openMeteoUrl = "https://geocoding-api.open-meteo.com/v1/search?count=1&language=en&format=json&name=" +
                          urlEncodeComponent(postal);
    if (!country.isEmpty() && country.length() == 2)
    {
        String cc = country;
        cc.toUpperCase();
        openMeteoUrl += "&countryCode=" + urlEncodeComponent(cc);
    }
    String body;
    if (httpGetLocationJson(openMeteoUrl, body))
    {
        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, body);
        JsonArray results = doc["results"].as<JsonArray>();
        JsonObject first = (!err && !results.isNull() && results.size() > 0)
                               ? results[0].as<JsonObject>()
                               : JsonObject();
        const char *name = first.isNull() ? nullptr : (first["name"] | nullptr);
        const char *countryCode = first.isNull() ? nullptr : (first["country_code"] | nullptr);
        const float parsedLat = first.isNull() ? NAN : static_cast<float>(first["latitude"] | NAN);
        const float parsedLon = first.isNull() ? NAN : static_cast<float>(first["longitude"] | NAN);
        if (name != nullptr &&
            isfinite(parsedLat) && isfinite(parsedLon))
        {
            cityOut = trimCopy(String(name));
            String cc = (countryCode != nullptr && countryCode[0] != '\0') ? String(countryCode) : country;
            if (!cityOut.isEmpty() &&
                !localityLooksLikePostal(cityOut, postal))
            {
                latOut = parsedLat;
                lonOut = parsedLon;
                resolvedOut = buildResolvedLocationLabel(cityOut, cc);
                deviceLocationParsedLocality = cityOut;
                deviceLocationPostalLabelLocality = cityOut;
                    deviceLocationResolverRawLabel = cityOut;
                    deviceLocationResolverSource = "webui-like-openmeteo";
                    deviceLocationResolverStage = "webui-like-zip";
                    const float elevation = first["elevation"] | NAN;
                    if (isfinite(elevation))
                    {
                        deviceLocationResolvedApiElevationM = constrain(elevation, kMinDeviceElevationM, kMaxDeviceElevationM);
                        deviceElevationM = deviceLocationResolvedApiElevationM;
                        deviceElevationAuto = false;
                    }
                return true;
            }
        }
    }
    return false;
}

String deviceLocationDisplayResolvedName()
{
    if (deviceLocationMode == DEVICE_LOCATION_MODE_ZIP)
    {
        String city = trimCopy(deviceLocationCity);
        if (city.isEmpty())
            city = trimCopy(deviceLocationPostalLabelLocality);
        if (city.isEmpty())
            city = trimCopy(deviceLocationParsedLocality);
        if (city.isEmpty())
            city = trimCopy(deviceLocationReverseLocality);

        if (!city.isEmpty() &&
            !localityLooksLikePostal(city, deviceLocationPostalCode))
        {
            return buildResolvedLocationLabel(city, deviceLocationCountry);
        }
    }

    return trimCopy(deviceLocationResolvedName);
}

bool refreshDeviceLocationZipDisplayName()
{
    if (deviceLocationMode != DEVICE_LOCATION_MODE_ZIP ||
        WiFi.status() != WL_CONNECTED)
    {
        return false;
    }

    const String currentDisplay = deviceLocationDisplayResolvedName();
    const bool needsRefresh =
        deviceLocationCity.isEmpty() ||
        currentDisplay.isEmpty() ||
        resolvedLabelLooksLikePostal(currentDisplay, deviceLocationPostalCode) ||
        localityLooksLikePostal(deviceLocationCity, deviceLocationPostalCode);
    if (!needsRefresh)
        return false;

    float zipLat = noaaLatitude;
    float zipLon = noaaLongitude;
    String zipCity;
    String zipResolved;
    if (!resolvePostalLocationLikeWebUi(deviceLocationPostalCode,
                                        deviceLocationCountry,
                                        zipLat,
                                        zipLon,
                                        zipCity,
                                        zipResolved))
    {
        return false;
    }

    noaaLatitude = zipLat;
    noaaLongitude = zipLon;
    deviceLocationCity = trimCopy(zipCity);
    deviceLocationResolvedName = trimCopy(zipResolved);
    if (!deviceLocationCity.isEmpty())
    {
        deviceLocationParsedLocality = deviceLocationCity;
        deviceLocationPostalLabelLocality = deviceLocationCity;
    }
    saveNoaaSettings();
    Serial.printf("[Location] ZIP display refreshed: city='%s' resolved='%s'\n",
                  deviceLocationCity.c_str(),
                  deviceLocationResolvedName.c_str());
    return true;
}

bool applyTimezoneFromDeviceLocationCoordinates()
{
    if (s_applyingTimezoneFromDeviceLocation || timezoneCount() == 0)
        return false;

    s_applyingTimezoneFromDeviceLocation = true;

    const int labelMatchIndex = timezoneIndexForDeviceLocationLabel();
    if (labelMatchIndex >= 0)
    {
        selectTimezoneByIndex(labelMatchIndex);
        setTimezoneAutoDst(timezoneSupportsDst(static_cast<size_t>(labelMatchIndex)));
        saveDateTimeSettings();
        s_applyingTimezoneFromDeviceLocation = false;
        return true;
    }

    const bool canResolveFromDeviceLocation =
        deviceLocationMode != DEVICE_LOCATION_MODE_LAT_LON &&
        WiFi.status() == WL_CONNECTED;
    const bool haveStoredDeviceLocationCoords = deviceLocationCoordinatesValid();

    // Auto mode should use the resolved Device Location data already stored
    // on the device. Only fall back to a fresh City/ZIP resolve when those
    // coordinates are missing.
    if (!haveStoredDeviceLocationCoords && canResolveFromDeviceLocation)
    {
        if (!resolveDeviceLocationCoordinates(false))
        {
            s_applyingTimezoneFromDeviceLocation = false;
            return false;
        }
    }
    else if (!deviceLocationCoordinatesValid())
    {
        s_applyingTimezoneFromDeviceLocation = false;
        return false;
    }

    const bool wifiReady = (WiFi.status() == WL_CONNECTED);
    String timezoneId;
    int utcOffsetSeconds = 0;
    if (wifiReady && lookupTimezoneIdFromCoordinates(noaaLatitude, noaaLongitude, timezoneId, utcOffsetSeconds))
    {
        deviceLocationResolvedTimezoneId = timezoneId;
        const int matchedIndex = bestTimezoneIndexForLocation(noaaLatitude,
                                                              noaaLongitude,
                                                              timezoneId,
                                                              utcOffsetSeconds);
        if (matchedIndex >= 0)
        {
            selectTimezoneByIndex(matchedIndex);
            setTimezoneAutoDst(timezoneSupportsDst(static_cast<size_t>(matchedIndex)));
            saveDateTimeSettings();
            s_applyingTimezoneFromDeviceLocation = false;
            return true;
        }
    }

    const int bestIndex = bestTimezoneIndexForLocation(noaaLatitude, noaaLongitude, "", 0);
    if (bestIndex < 0)
    {
        s_applyingTimezoneFromDeviceLocation = false;
        return false;
    }

    selectTimezoneByIndex(bestIndex);
    setTimezoneAutoDst(timezoneSupportsDst(static_cast<size_t>(bestIndex)));
    saveDateTimeSettings();
    s_applyingTimezoneFromDeviceLocation = false;
    return true;
}

bool resolveWorldTimeLocation(DeviceLocationMode mode,
                              const String &countryInput,
                              const String &cityInput,
                              const String &postalInput,
                              float &latOut,
                              float &lonOut,
                              String &resolvedNameOut,
                              int &tzIndexOut)
{
    latOut = NAN;
    lonOut = NAN;
    resolvedNameOut = "";
    tzIndexOut = -1;

    String country = normalizeCountryForGeocoding(countryInput);
    bool ok = false;

    if (mode == DEVICE_LOCATION_MODE_CITY)
    {
        const int directTzIndex = timezoneIndexForWorldTimeCity(cityInput, country);
        if (directTzIndex >= 0)
        {
            const TimezoneInfo &tz = timezoneInfoAt(static_cast<size_t>(directTzIndex));
            latOut = tz.latitude;
            lonOut = tz.longitude;
            resolvedNameOut = buildResolvedLocationLabel(String(tz.city), normalizeCountryForGeocoding(String(tz.country)));
            tzIndexOut = directTzIndex;
            return true;
        }

        ok = geocodeCityLocation(cityInput, country, latOut, lonOut, resolvedNameOut);
    }
    else if (mode == DEVICE_LOCATION_MODE_ZIP)
    {
        String postalCity;
        if (resolvePostalLocationLikeWebUi(postalInput, country, latOut, lonOut, postalCity, resolvedNameOut))
            ok = true;
        else
            ok = geocodePostalLocation(postalInput, country, latOut, lonOut, resolvedNameOut);
    }
    else
    {
        if (isfinite(latOut) && isfinite(lonOut))
            ok = reverseGeocodeLocation(latOut, lonOut, resolvedNameOut);
    }

    if (!ok || !isfinite(latOut) || !isfinite(lonOut))
        return false;

    String timezoneId;
    int utcOffsetSeconds = 0;
    if (lookupTimezoneIdFromCoordinates(latOut, lonOut, timezoneId, utcOffsetSeconds))
    {
        const int matchedIndex = bestTimezoneIndexForLocation(latOut,
                                                              lonOut,
                                                              timezoneId,
                                                              utcOffsetSeconds);
        if (matchedIndex >= 0)
        {
            tzIndexOut = matchedIndex;
            return true;
        }
    }

    tzIndexOut = bestTimezoneIndexForLocation(latOut, lonOut, "", 0);

    return tzIndexOut >= 0;
}

void serviceDeviceLocationZipRefresh(bool wifiConnected)
{
    static unsigned long s_nextZipRefreshAttemptMs = 0;
    static bool s_zipRefreshSatisfied = false;

    if (deviceLocationMode != DEVICE_LOCATION_MODE_ZIP)
    {
        s_zipRefreshSatisfied = false;
        s_nextZipRefreshAttemptMs = 0;
        return;
    }

    const String currentDisplay = deviceLocationDisplayResolvedName();
    const bool alreadyResolved =
        !deviceLocationCity.isEmpty() &&
        !localityLooksLikePostal(deviceLocationCity, deviceLocationPostalCode) &&
        !currentDisplay.isEmpty() &&
        !resolvedLabelLooksLikePostal(currentDisplay, deviceLocationPostalCode);

    if (alreadyResolved)
    {
        s_zipRefreshSatisfied = true;
        return;
    }

    if (!wifiConnected)
    {
        s_zipRefreshSatisfied = false;
        return;
    }

    const unsigned long now = millis();
    if (s_zipRefreshSatisfied || (s_nextZipRefreshAttemptMs != 0 && now < s_nextZipRefreshAttemptMs))
        return;

    if (refreshDeviceLocationZipDisplayName())
    {
        s_zipRefreshSatisfied = true;
        s_nextZipRefreshAttemptMs = now + 60000UL;
        return;
    }

    s_nextZipRefreshAttemptMs = now + 15000UL;
}

bool refineDeviceLocationResolvedNameFromPostal(String &resolvedName)
{
    resolvedName = trimCopy(resolvedName);
    if (deviceLocationPostalCode.isEmpty())
        return !resolvedName.isEmpty();

    if ((resolvedName.isEmpty() ||
         resolvedLabelLooksLikePostal(resolvedName, deviceLocationPostalCode)) &&
        WiFi.status() == WL_CONNECTED)
    {
        String postalResolved;
        float postalLat = NAN;
        float postalLon = NAN;
        if (geocodePostalLocationZippopotam(deviceLocationPostalCode,
                                            deviceLocationCountry,
                                            postalLat,
                                            postalLon,
                                            postalResolved) &&
            !postalResolved.isEmpty())
        {
            resolvedName = postalResolved;
            deviceLocationResolverSource = "zippopotam-postal-label";
            deviceLocationResolverStage = "postal-zippopotam-label";
        }
        if ((resolvedName.isEmpty() ||
             resolvedLabelLooksLikePostal(resolvedName, deviceLocationPostalCode)) &&
            lookupPostalResolvedLabelOpenMeteo(deviceLocationPostalCode, deviceLocationCountry, postalResolved) &&
            !postalResolved.isEmpty())
        {
            resolvedName = postalResolved;
            deviceLocationResolverSource = "open-meteo-postal-label";
            deviceLocationResolverStage = "postal-openmeteo-label";
        }
        if ((resolvedName.isEmpty() ||
             resolvedLabelLooksLikePostal(resolvedName, deviceLocationPostalCode)) &&
            lookupPostalResolvedLabel(deviceLocationPostalCode, deviceLocationCountry, postalResolved) &&
            !postalResolved.isEmpty())
        {
            resolvedName = postalResolved;
            deviceLocationResolverSource = "nominatim-postal-label";
            deviceLocationResolverStage = "postal-nominatim-label";
        }
        if ((resolvedName.isEmpty() ||
             resolvedLabelLooksLikePostal(resolvedName, deviceLocationPostalCode)))
        {
            String reverseResolved;
            if (reverseGeocodeLocation(noaaLatitude, noaaLongitude, reverseResolved) &&
                !reverseResolved.isEmpty())
            {
                resolvedName = reverseResolved;
                deviceLocationResolverSource = "nominatim-reverse";
                deviceLocationResolverStage = "postal-reverse-label";
            }
        }
    }

    if (resolvedName.isEmpty() ||
        resolvedLabelLooksLikePostal(resolvedName, deviceLocationPostalCode))
    {
        String localityHint = trimCopy(deviceLocationPostalLabelLocality);
        if (localityHint.isEmpty() || localityLooksLikePostal(localityHint, deviceLocationPostalCode))
            localityHint = trimCopy(deviceLocationReverseLocality);
        if (localityHint.isEmpty() || localityLooksLikePostal(localityHint, deviceLocationPostalCode))
            localityHint = trimCopy(deviceLocationParsedLocality);

        if (!localityHint.isEmpty() &&
            !localityLooksLikePostal(localityHint, deviceLocationPostalCode))
        {
            resolvedName = buildResolvedLocationLabel(localityHint, deviceLocationCountry);
            if (deviceLocationResolverSource.isEmpty())
                deviceLocationResolverSource = "postal-locality-hint";
            if (deviceLocationResolverStage.isEmpty())
                deviceLocationResolverStage = "postal-locality-hint";
        }
    }

    if (deviceLocationCity.isEmpty())
    {
        if (!deviceLocationPostalLabelLocality.isEmpty())
            deviceLocationCity = deviceLocationPostalLabelLocality;
        else if (!deviceLocationParsedLocality.isEmpty())
            deviceLocationCity = deviceLocationParsedLocality;
        else if (!deviceLocationReverseLocality.isEmpty())
            deviceLocationCity = deviceLocationReverseLocality;
    }

    if ((resolvedName.isEmpty() ||
         resolvedLabelLooksLikePostal(resolvedName, deviceLocationPostalCode)) &&
        !deviceLocationCity.isEmpty() &&
        !localityLooksLikePostal(deviceLocationCity, deviceLocationPostalCode))
    {
        resolvedName = buildResolvedLocationLabel(deviceLocationCity, deviceLocationCountry);
        if (deviceLocationResolverSource.isEmpty())
            deviceLocationResolverSource = "postal-city-fallback";
        if (deviceLocationResolverStage.isEmpty())
            deviceLocationResolverStage = "postal-city-fallback";
    }

    return !resolvedName.isEmpty();
}

const char *deviceLocationModeLabel(DeviceLocationMode mode)
{
    switch (mode)
    {
    case DEVICE_LOCATION_MODE_CITY:
        return "City";
    case DEVICE_LOCATION_MODE_ZIP:
        return "ZIP";
    case DEVICE_LOCATION_MODE_LAT_LON:
    default:
        return "Lat/Lon";
    }
}

bool resolveDeviceLocationCoordinates(bool persist)
{
    deviceLocationCountry = normalizeCountryForGeocoding(deviceLocationCountry);
    deviceLocationCity = trimCopy(deviceLocationCity);
    deviceLocationPostalCode = trimCopy(deviceLocationPostalCode);
    deviceLocationResolvedName = trimCopy(deviceLocationResolvedName);
    if (deviceLocationMode == DEVICE_LOCATION_MODE_ZIP)
    {
        deviceLocationCity = "";
        deviceLocationResolvedName = "";
    }
    deviceLocationParsedLocality = "";
    deviceLocationPostalLabelLocality = "";
    deviceLocationReverseLocality = "";
    deviceLocationResolverSource = "";
    deviceLocationResolverStage = "start";
    deviceLocationResolverRawLabel = "";
    deviceLocationResolvedApiElevationM = NAN;

    if (deviceLocationMode == DEVICE_LOCATION_MODE_LAT_LON)
    {
        if (!deviceLocationCoordinatesValid())
            return false;
        String resolvedName;
        if (WiFi.status() == WL_CONNECTED)
        {
            reverseGeocodeLocation(noaaLatitude, noaaLongitude, resolvedName);
            deviceLocationResolverSource = "reverse-latlon";
        }
        deviceLocationResolvedName = resolvedName;
        if (deviceLocationResolvedName.isEmpty())
        {
            deviceLocationResolverStage = "latlon-fallback";
            deviceLocationResolvedName = buildResolvedLocationFallback(deviceLocationMode,
                                                                      deviceLocationCity,
                                                                      deviceLocationPostalCode,
                                                                      deviceLocationCountry,
                                                                      noaaLatitude,
                                                                      noaaLongitude);
        }
        if (persist)
            saveNoaaSettings();
        if (tzAutoByLocation)
            applyTimezoneFromDeviceLocationCoordinates();
        return true;
    }

    if (WiFi.status() != WL_CONNECTED)
    {
        Serial.println("[Location] Cannot resolve city/ZIP without WiFi");
        return false;
    }

    float lat = 0.0f;
    float lon = 0.0f;
    String resolvedName;
    bool ok = false;

    if (deviceLocationMode == DEVICE_LOCATION_MODE_CITY)
        ok = geocodeCityLocation(deviceLocationCity, deviceLocationCountry, lat, lon, resolvedName);
    else if (deviceLocationMode == DEVICE_LOCATION_MODE_ZIP)
        ok = geocodePostalLocation(deviceLocationPostalCode, deviceLocationCountry, lat, lon, resolvedName);

    if (!ok)
    {
        Serial.printf("[Location] Failed to resolve %s mode\n", deviceLocationModeLabel(deviceLocationMode));
        return false;
    }

    noaaLatitude = lat;
    noaaLongitude = lon;
    if (isfinite(deviceLocationResolvedApiElevationM))
    {
        deviceElevationM = constrain(deviceLocationResolvedApiElevationM, kMinDeviceElevationM, kMaxDeviceElevationM);
        deviceElevationAuto = false;
    }
    deviceLocationResolvedName = resolvedName;
    deviceLocationResolverStage = "forward-ok";
    if (deviceLocationMode == DEVICE_LOCATION_MODE_ZIP)
    {
        String forwardLocality = trimCopy(deviceLocationPostalLabelLocality);
        if (forwardLocality.isEmpty() || localityLooksLikePostal(forwardLocality, deviceLocationPostalCode))
            forwardLocality = trimCopy(deviceLocationParsedLocality);
        if (!forwardLocality.isEmpty() &&
            !localityLooksLikePostal(forwardLocality, deviceLocationPostalCode))
        {
            deviceLocationCity = forwardLocality;
            deviceLocationResolvedName = buildResolvedLocationLabel(deviceLocationCity, deviceLocationCountry);
            deviceLocationResolverStage = "forward-locality";
        }
        refineDeviceLocationResolvedNameFromPostal(deviceLocationResolvedName);
    }
    if (deviceLocationResolvedName.isEmpty())
    {
        deviceLocationResolverStage = "final-fallback";
        deviceLocationResolvedName = buildResolvedLocationFallback(deviceLocationMode,
                                                                  deviceLocationCity,
                                                                  deviceLocationPostalCode,
                                                                  deviceLocationCountry,
                                                                  noaaLatitude,
                                                                  noaaLongitude);
    }
    if (persist)
        saveNoaaSettings();
    if (tzAutoByLocation)
        applyTimezoneFromDeviceLocationCoordinates();

    Serial.printf("[Location] %s -> %.4f, %.4f (%s)\n",
                  deviceLocationModeLabel(deviceLocationMode),
                  noaaLatitude,
                  noaaLongitude,
                  deviceLocationResolvedName.c_str());
    return true;
}

void loadSettings() {
    prefs.begin("visionwx", true);

    // Device
    wifiSSID     = prefs.getString("wifiSSID", "");
    wifiPass     = prefs.getString("wifiPass", "");
    dayFormat    = prefs.getInt("dayFmt", wxv::defaults::kDefaults.dayFormat);
    int storedSource = prefs.getInt("forecast", static_cast<int>(wxv::defaults::toStorage(wxv::defaults::kDefaults.provider)));
    setDataSource(storedSource);
    autoRotate   = prefs.getInt("autoRotate", wxv::defaults::kDefaults.autoRotate);
    autoRotateInterval = prefs.getInt("autoRotInt", wxv::defaults::kDefaults.autoRotateIntervalSec);
    autoRotateInterval = constrain(autoRotateInterval, 5, 300);
    manualScreen = prefs.getInt("manualScreen", wxv::defaults::kDefaults.manualScreen);
    noaaAlertsEnabled = prefs.getBool("noaaEnabled", wxv::defaults::kDefaults.noaaAlertsEnabled);
    noaaLatitude = prefs.getFloat("noaaLat", wxv::defaults::kDefaults.noaaLatitude);
    noaaLongitude = prefs.getFloat("noaaLon", wxv::defaults::kDefaults.noaaLongitude);
    deviceLocationMode = static_cast<DeviceLocationMode>(prefs.getUChar(kPrefsKeyDeviceLocationMode, DEVICE_LOCATION_MODE_LAT_LON));
    if (deviceLocationMode != DEVICE_LOCATION_MODE_CITY &&
        deviceLocationMode != DEVICE_LOCATION_MODE_ZIP &&
        deviceLocationMode != DEVICE_LOCATION_MODE_LAT_LON)
    {
        deviceLocationMode = DEVICE_LOCATION_MODE_LAT_LON;
    }
    deviceLocationCountry = prefs.getString(kPrefsKeyDeviceLocationCountry, "");
    deviceLocationCity = prefs.getString(kPrefsKeyDeviceLocationCity, "");
    deviceLocationPostalCode = prefs.getString(kPrefsKeyDeviceLocationPostal, "");
    deviceLocationResolvedName = prefs.getString(kPrefsKeyDeviceLocationResolved, "");
    deviceLocationParsedLocality = prefs.getString(kPrefsKeyDeviceLocationParsed, "");
    deviceLocationPostalLabelLocality = prefs.getString(kPrefsKeyDeviceLocationPostalLabel, "");
    deviceLocationReverseLocality = prefs.getString(kPrefsKeyDeviceLocationReverse, "");
    deviceLocationResolverSource = prefs.getString(kPrefsKeyDeviceLocationResolverSource, "");
    deviceLocationResolverStage = prefs.getString(kPrefsKeyDeviceLocationResolverStage, "");
    deviceLocationResolverRawLabel = prefs.getString(kPrefsKeyDeviceLocationResolverRaw, "");
    deviceElevationAuto = !prefs.isKey(kPrefsKeyDeviceElevationM);
    deviceElevationM = prefs.getFloat(kPrefsKeyDeviceElevationM, wxv::defaults::kDefaults.deviceElevationM);
    deviceElevationM = constrain(deviceElevationM, kMinDeviceElevationM, kMaxDeviceElevationM);
    noaaFetchSource = static_cast<NoaaFetchSource>(prefs.getUChar("noaaSource", static_cast<uint8_t>(wxv::defaults::kDefaults.noaaFetchSource)));
    if (noaaFetchSource != NOAA_FETCH_SOURCE_RELAY && noaaFetchSource != NOAA_FETCH_SOURCE_DIRECT)
        noaaFetchSource = wxv::defaults::kDefaults.noaaFetchSource;
    debugMemoryLogs = prefs.getBool("memDbg", false);
    applyNoaaBuildDefaults();
    for (int i = 0; i < 3; ++i)
    {
        String idx = String(i);
        alarmEnabled[i] = prefs.getBool(("alarmEnabled" + idx).c_str(), false);
        alarmHour[i] = constrain(prefs.getInt(("alarmHour" + idx).c_str(), 7), 0, 23);
        alarmMinute[i] = constrain(prefs.getInt(("alarmMinute" + idx).c_str(), 0), 0, 59);
        alarmRepeatMode[i] = static_cast<AlarmRepeatMode>(prefs.getUChar(("alarmRepeat" + idx).c_str(), ALARM_REPEAT_NONE));
        if (alarmRepeatMode[i] > ALARM_REPEAT_WEEKEND)
            alarmRepeatMode[i] = ALARM_REPEAT_NONE;
        alarmWeeklyDay[i] = constrain(prefs.getInt(("alarmWeekDay" + idx).c_str(), 1), 0, 6);
        alarmOneShotPending[i] = prefs.getBool(("alarmOneShot" + idx).c_str(), false);
    }

    bool setupFlagExists = prefs.isKey("setupReady");
    setupComplete = setupFlagExists ? prefs.getBool("setupReady", false)
                                    : !wifiSSID.isEmpty();
    initialSetupRequired = !setupComplete;

    // Display
    theme        = prefs.getInt("theme", wxv::defaults::kDefaults.themeIndex);
    theme        = constrain(theme, 0, 1);
    int storedAutoThemeMode = prefs.getInt("autoThemeMode", -1);
    bool legacyAutoTheme = prefs.getBool("autoThemeSched", wxv::defaults::kDefaults.autoThemeScheduleLegacy);
    autoThemeSchedule = (storedAutoThemeMode == 1) || (storedAutoThemeMode < 0 && legacyAutoTheme);
    autoThemeAmbient = (storedAutoThemeMode == 2);
    autoThemeLightThreshold = prefs.getInt("autoThemeLux", wxv::defaults::kDefaults.autoThemeLuxThreshold);
    autoThemeLightThreshold = constrain(autoThemeLightThreshold, 1, 5000);
    dayThemeStartMinutes = normalizeThemeScheduleMinutes(prefs.getInt("dayThemeStart", wxv::defaults::kDefaults.dayThemeStartMinutes));
    nightThemeStartMinutes = normalizeThemeScheduleMinutes(prefs.getInt("nightThemeStart", wxv::defaults::kDefaults.nightThemeStartMinutes));
    brightness   = prefs.getInt("brightness", wxv::defaults::kDefaults.brightness);
    scrollLevel  = prefs.getInt("scrollLevel", wxv::defaults::kDefaults.scrollLevel); // default to 7 (fast)
    scrollLevel  = constrain(scrollLevel, 0, 9);
    scrollSpeed  = scrollDelays[scrollLevel];
    verticalScrollLevel = prefs.getInt("vScrollLevel", scrollLevel);
    verticalScrollLevel = constrain(verticalScrollLevel, 0, 9);
    verticalScrollSpeed = scrollDelays[verticalScrollLevel];
    customMsg    = prefs.getString("customMsg", "");
    autoBrightness = prefs.getBool("autoBrightness", wxv::defaults::kDefaults.autoBrightnessEnabled);
    sceneClockEnabled = prefs.getBool("sceneClock", wxv::defaults::kDefaults.sceneClockEnabled);
    systemBusyMessageEnabled = prefs.getBool("busyMsg", false);
    returnToDefaultSec = prefs.getInt("returnDefSec", wxv::defaults::kDefaults.returnToDefaultSec);
    returnToDefaultSec = constrain(returnToDefaultSec, 0, 3600);
    splashDurationSec = prefs.getInt("splashDur", wxv::defaults::kDefaults.splashDurationSec);
    splashDurationSec = constrain(splashDurationSec, 1, 10);
    const int storedSpeakerVolume = prefs.isKey("speakerVol")
                                        ? prefs.getInt("speakerVol", wxv::defaults::kDefaults.speakerVolume)
                                        : prefs.getInt("buzzVol", wxv::defaults::kDefaults.speakerVolume);
    speakerVolume = constrain(storedSpeakerVolume, 0, 100);
    const int storedNotificationVolume = prefs.isKey("notifVol")
                                             ? prefs.getInt("notifVol", wxv::defaults::kDefaults.notificationVolume)
                                             : prefs.getInt("mp3Vol", wxv::defaults::kDefaults.notificationVolume);
    notificationVolume = constrain(storedNotificationVolume, 0, 100);
    mp3Volume = constrain(prefs.getInt("mp3Vol", wxv::defaults::kDefaults.mp3Volume), 0, 100);
    alarmVolume = constrain(prefs.isKey("alarmVol")
                                ? prefs.getInt("alarmVol", wxv::defaults::kDefaults.alarmVolume)
                                : notificationVolume,
                            0, 100);
    mp3PlayMode = constrain(prefs.getInt("mp3Mode", 0), 0, 3);
    alarmSoundMode = wxv::audio::clampChimeIndex(prefs.getInt("alarmSound", wxv::defaults::kDefaults.alarmSoundMode));
    forecastLinesPerDay = constrain(prefs.getInt("fcLines", wxv::defaults::kDefaults.forecastLinesPerDay), 2, 3);
    forecastPauseMs = constrain(prefs.getInt("fcPause", wxv::defaults::kDefaults.forecastPauseMs), 0, 10000);
    forecastIconSize = prefs.getInt("fcIcon", wxv::defaults::kDefaults.forecastIconSize);
    if (forecastIconSize != 0 && forecastIconSize != 16)
        forecastIconSize = 16;

    // Weather
    owmCity      = prefs.getString("owmCity", "");
    owmApiKey    = prefs.getString("owmApiKey", "");
    owmCountryIndex = prefs.getInt("owmCountryIndex", 0);
    owmCountryCustom = prefs.getString(kPrefsKeyOwmCountryCustom, "");
    wfToken      = prefs.getString("wfToken", "");
    wfStationId  = prefs.getString("wfStationId", "");

    // MQTT
    mqttEnabled = prefs.getBool("mqttEnabled", MQTT_ENABLE);
    mqttPublishTemp = prefs.getBool("mqttPubTemp", true);
    mqttPublishHumidity = prefs.getBool("mqttPubHum", true);
    mqttPublishCO2 = prefs.getBool("mqttPubCO2", true);
    mqttPublishPressure = prefs.getBool("mqttPubPres", true);
    mqttPublishLight = prefs.getBool("mqttPubLight", true);
    mqttHost = prefs.getString("mqttHost", MQTT_HOST);
    mqttPort = static_cast<uint16_t>(constrain(prefs.getUInt("mqttPort", MQTT_PORT), 1U, 65535U));
    mqttUser = prefs.getString("mqttUser", MQTT_USER);
    mqttPass = prefs.getString("mqttPass", MQTT_PASS);
    mqttDeviceId = prefs.getString("mqttDevId", MQTT_DEVICE_ID);
    mqttDeviceId.trim();
    if (mqttDeviceId.isEmpty())
        mqttDeviceId = MQTT_DEVICE_ID;

    // Cloud
    cloudEnabled = prefs.getBool("cloudEnabled", wxv::defaults::kDefaults.cloudEnabled);
    cloudApiBaseUrl = prefs.getString("cloudApiBase", wxv::defaults::kDefaults.cloudApiBaseUrl);
    cloudRelayUrl = prefs.getString("cloudRelayUrl", wxv::defaults::kDefaults.cloudRelayUrl);
    cloudHeartbeatIntervalMs = constrain(
        prefs.getUInt("cloudHbMs", wxv::defaults::kDefaults.cloudHeartbeatIntervalMs),
        10000U, 300000U);
    cloudReconnectInitialMs = constrain(
        prefs.getUInt("cloudRcInit", wxv::defaults::kDefaults.cloudReconnectInitialMs),
        1000U, 120000U);
    cloudReconnectMaxMs = constrain(
        prefs.getUInt("cloudRcMax", wxv::defaults::kDefaults.cloudReconnectMaxMs),
        cloudReconnectInitialMs, 600000U);
    cloudApiBaseUrl.trim();
    cloudRelayUrl.trim();
    if (cloudApiBaseUrl.isEmpty())
        cloudApiBaseUrl = wxv::defaults::kDefaults.cloudApiBaseUrl;
    if (cloudRelayUrl.isEmpty())
        cloudRelayUrl = wxv::defaults::kDefaults.cloudRelayUrl;

    // Calibration
    if (prefs.isKey("tempOffsetF")) {
        tempOffset = prefs.getFloat("tempOffsetF", wxv::defaults::kTempOffsetDefaultC);
    } else {
        tempOffset = static_cast<float>(prefs.getInt("tempOffset", static_cast<int>(wxv::defaults::kTempOffsetDefaultC)));
    }
    tempOffset = constrain(tempOffset, wxv::defaults::kTempOffsetMinC, wxv::defaults::kTempOffsetMaxC);
    humOffset    = prefs.getInt("humOffset", wxv::defaults::kHumOffsetDefault);
    lightGain    = constrain(prefs.getInt("lightGain", wxv::defaults::kLightGainDefaultPercent), wxv::defaults::kLightGainMinPercent, wxv::defaults::kLightGainMaxPercent);
    envAlertCo2Threshold = constrain(prefs.getInt("envCo2Thr", 1200), 400, 5000);
    envAlertTempThresholdC = static_cast<float>(prefs.getInt("envTempThr", 265)) / 10.0f;
    envAlertTempThresholdC = constrain(envAlertTempThresholdC, 10.0f, 50.0f);
    envAlertHumidityLowThreshold = constrain(prefs.getInt("envHumLow", 30), 0, 100);
    envAlertHumidityHighThreshold = constrain(prefs.getInt("envHumHigh", 60), 0, 100);
    envAlertCo2Enabled = prefs.getBool("envCo2En", wxv::defaults::kDefaults.envAlertCo2Enabled);
    envAlertTempEnabled = prefs.getBool("envTempEn", wxv::defaults::kDefaults.envAlertTempEnabled);
    envAlertHumidityEnabled = prefs.getBool("envHumEn", wxv::defaults::kDefaults.envAlertHumidityEnabled);
    if (envAlertHumidityLowThreshold > envAlertHumidityHighThreshold)
        envAlertHumidityLowThreshold = envAlertHumidityHighThreshold;

    loadDateTimeSettings();

    prefs.end();

    if (tzAutoByLocation && deviceLocationCoordinatesValid())
        applyTimezoneFromDeviceLocationCoordinates();

    // Load unit preferences from Units module
    loadUnits();
    applyUnitPreferences();
}

void saveDeviceSettings() {
    prefs.begin("visionwx", false);
    prefs.putString("wifiSSID", wifiSSID);
    prefs.putString("wifiPass", wifiPass);
    prefs.putInt("dayFmt", dayFormat);
    prefs.putInt("forecast", dataSource);
    prefs.putInt("autoRotate", autoRotate);
    prefs.putInt("autoRotInt", autoRotateInterval);
    prefs.putInt("manualScreen", manualScreen);
    prefs.putBool("memDbg", debugMemoryLogs);
    prefs.putInt("speakerVol", constrain(speakerVolume, 0, 100));
    if (prefs.isKey("buzzVol")) {
        prefs.remove("buzzVol");
    }
    prefs.putInt("notifVol", constrain(notificationVolume, 0, 100));
    prefs.putInt("mp3Vol", constrain(mp3Volume, 0, 100));
    prefs.putInt("alarmVol", constrain(alarmVolume, 0, 100));
    prefs.putInt("mp3Mode", constrain(mp3PlayMode, 0, 3));
    prefs.putInt("alarmSound", wxv::audio::clampChimeIndex(alarmSoundMode));
    prefs.end();
    // Units are saved via saveUnits() (see saveAllSettings())
}

void saveDisplaySettings() {
    Preferences prefs;
    if (prefs.begin("visionwx", false)) {
        prefs.putInt("theme", theme);
        int autoThemeMode = autoThemeAmbient ? 2 : (autoThemeSchedule ? 1 : 0);
        prefs.putInt("autoThemeMode", autoThemeMode);
        prefs.putBool("autoThemeSched", autoThemeSchedule);
        prefs.putInt("autoThemeLux", autoThemeLightThreshold);
        prefs.putInt("dayThemeStart", normalizeThemeScheduleMinutes(dayThemeStartMinutes));
        prefs.putInt("nightThemeStart", normalizeThemeScheduleMinutes(nightThemeStartMinutes));
        prefs.putBool("autoBrightness", autoBrightness);
        prefs.putBool("sceneClock", sceneClockEnabled);
        prefs.putBool("busyMsg", systemBusyMessageEnabled);
        prefs.putInt("brightness", brightness);
        prefs.putInt("scrollLevel", scrollLevel);  // persist level only
        prefs.putInt("vScrollLevel", verticalScrollLevel);
        prefs.putString("customMsg", customMsg);
        returnToDefaultSec = constrain(returnToDefaultSec, 0, 3600);
        prefs.putInt("returnDefSec", returnToDefaultSec);
        splashDurationSec = constrain(splashDurationSec, 1, 10);
        prefs.putInt("splashDur", splashDurationSec);
        prefs.putInt("fcLines", constrain(forecastLinesPerDay, 2, 3));
        prefs.putInt("fcPause", constrain(forecastPauseMs, 0, 10000));
        prefs.putInt("fcIcon", (forecastIconSize == 0) ? 0 : 16);
        prefs.end();
        Serial.printf("[Prefs] Saved: theme=%d, autoThemeMode=%d, luxThr=%d, dayStart=%d, nightStart=%d, auto=%d, bright=%d, scrollLevel=%d vScrollLevel=%d\n",
            theme, autoThemeMode, autoThemeLightThreshold, dayThemeStartMinutes, nightThemeStartMinutes, autoBrightness, brightness, scrollLevel, verticalScrollLevel);
    } else {
        Serial.println("[Prefs] Failed to open namespace 'display'");
    }
}

void saveWeatherSettings() {
    prefs.begin("visionwx", false);
    prefs.putInt("forecast", dataSource);
    prefs.putString("owmCity", owmCity);
    prefs.putString("owmApiKey", owmApiKey);
    prefs.putInt("owmCountryIndex", owmCountryIndex);
    prefs.putString(kPrefsKeyOwmCountryCustom, owmCountryCustom);
    prefs.putString("wfToken", wfToken);
    prefs.putString("wfStationId", wfStationId);
    prefs.end();
}

void saveCalibrationSettings() {
    prefs.begin("visionwx", false);
    prefs.putFloat("tempOffsetF", tempOffset);
    if (prefs.isKey("tempOffset")) {
        prefs.remove("tempOffset");
    }
    prefs.putInt("humOffset", humOffset);
    lightGain = constrain(lightGain, wxv::defaults::kLightGainMinPercent, wxv::defaults::kLightGainMaxPercent);
    prefs.putInt("lightGain", lightGain);
    envAlertCo2Threshold = constrain(envAlertCo2Threshold, 400, 5000);
    envAlertTempThresholdC = constrain(envAlertTempThresholdC, 10.0f, 50.0f);
    envAlertHumidityLowThreshold = constrain(envAlertHumidityLowThreshold, 0, 100);
    envAlertHumidityHighThreshold = constrain(envAlertHumidityHighThreshold, 0, 100);
    if (envAlertHumidityLowThreshold > envAlertHumidityHighThreshold)
        envAlertHumidityLowThreshold = envAlertHumidityHighThreshold;
    prefs.putInt("envCo2Thr", envAlertCo2Threshold);
    prefs.putInt("envTempThr", static_cast<int>(lroundf(envAlertTempThresholdC * 10.0f)));
    prefs.putInt("envHumLow", envAlertHumidityLowThreshold);
    prefs.putInt("envHumHigh", envAlertHumidityHighThreshold);
    prefs.putBool("envCo2En", envAlertCo2Enabled);
    prefs.putBool("envTempEn", envAlertTempEnabled);
    prefs.putBool("envHumEn", envAlertHumidityEnabled);
    prefs.end();
}

void saveAlarmSettings() {
    prefs.begin("visionwx", false);
    for (int i = 0; i < 3; ++i)
    {
        prefs.putBool(("alarmEnabled" + String(i)).c_str(), alarmEnabled[i]);
        prefs.putInt(("alarmHour" + String(i)).c_str(), constrain(alarmHour[i], 0, 23));
        prefs.putInt(("alarmMinute" + String(i)).c_str(), constrain(alarmMinute[i], 0, 59));
        prefs.putUChar(("alarmRepeat" + String(i)).c_str(), static_cast<uint8_t>(alarmRepeatMode[i]));
        prefs.putInt(("alarmWeekDay" + String(i)).c_str(), constrain(alarmWeeklyDay[i], 0, 6));
        prefs.putBool(("alarmOneShot" + String(i)).c_str(), alarmOneShotPending[i]);
    }
    prefs.putInt("alarmSound", wxv::audio::clampChimeIndex(alarmSoundMode));
    prefs.end();
}

void saveNoaaSettings() {
    prefs.begin("visionwx", false);
    applyNoaaBuildDefaults();
    prefs.putBool("noaaEnabled", noaaAlertsEnabled);
    prefs.putFloat("noaaLat", noaaLatitude);
    prefs.putFloat("noaaLon", noaaLongitude);
    prefs.putUChar(kPrefsKeyDeviceLocationMode, static_cast<uint8_t>(deviceLocationMode));
    prefs.putString(kPrefsKeyDeviceLocationCountry, deviceLocationCountry);
    prefs.putString(kPrefsKeyDeviceLocationCity, deviceLocationCity);
    prefs.putString(kPrefsKeyDeviceLocationPostal, deviceLocationPostalCode);
    prefs.putString(kPrefsKeyDeviceLocationResolved, deviceLocationResolvedName);
    prefs.putString(kPrefsKeyDeviceLocationParsed, deviceLocationParsedLocality);
    prefs.putString(kPrefsKeyDeviceLocationPostalLabel, deviceLocationPostalLabelLocality);
    prefs.putString(kPrefsKeyDeviceLocationReverse, deviceLocationReverseLocality);
    prefs.putString(kPrefsKeyDeviceLocationResolverSource, deviceLocationResolverSource);
    prefs.putString(kPrefsKeyDeviceLocationResolverStage, deviceLocationResolverStage);
    prefs.putString(kPrefsKeyDeviceLocationResolverRaw, deviceLocationResolverRawLabel);
    prefs.putFloat(kPrefsKeyDeviceElevationM, deviceElevationM);
    prefs.putUChar("noaaSource", static_cast<uint8_t>(noaaFetchSource));
    prefs.end();
}

void saveMqttSettings() {
    prefs.begin("visionwx", false);
    prefs.putBool("mqttEnabled", mqttEnabled);
    prefs.putBool("mqttPubTemp", mqttPublishTemp);
    prefs.putBool("mqttPubHum", mqttPublishHumidity);
    prefs.putBool("mqttPubCO2", mqttPublishCO2);
    prefs.putBool("mqttPubPres", mqttPublishPressure);
    prefs.putBool("mqttPubLight", mqttPublishLight);
    prefs.putString("mqttHost", mqttHost);
    prefs.putUInt("mqttPort", constrain(static_cast<unsigned int>(mqttPort), 1U, 65535U));
    prefs.putString("mqttUser", mqttUser);
    prefs.putString("mqttPass", mqttPass);
    prefs.putString("mqttDevId", mqttDeviceId);
    prefs.end();
}

void saveCloudSettings() {
    prefs.begin("visionwx", false);
    prefs.putBool("cloudEnabled", cloudEnabled);
    prefs.putString("cloudApiBase", cloudApiBaseUrl);
    prefs.putString("cloudRelayUrl", cloudRelayUrl);
    prefs.putUInt("cloudHbMs", constrain(cloudHeartbeatIntervalMs, 10000U, 300000U));
    prefs.putUInt("cloudRcInit", constrain(cloudReconnectInitialMs, 1000U, 120000U));
    prefs.putUInt("cloudRcMax", constrain(cloudReconnectMaxMs, cloudReconnectInitialMs, 600000U));
    prefs.end();
}

void saveAllSettings() {
    saveDeviceSettings();
    saveDisplaySettings();
    saveWeatherSettings();
    saveCalibrationSettings();
    saveAlarmSettings();
    saveNoaaSettings();
    saveMqttSettings();
    saveCloudSettings();
    saveDateTimeSettings();
    // Persist unit preferences too
    saveUnits();
}

// --- Toggles ---
void toggleDayFormat(int dir) {
    dayFormat = (dayFormat + dir + 2) % 2;
}

void setDataSource(int source) {
    if (source < DATA_SOURCE_OWM || source > DATA_SOURCE_OPEN_METEO) {
        source = DATA_SOURCE_OWM;
    }
    dataSource = source;
}

bool isDataSourceOwm() {
    return dataSource == DATA_SOURCE_OWM;
}

bool isDataSourceWeatherFlow() {
    return dataSource == DATA_SOURCE_WEATHERFLOW;
}

bool isDataSourceOpenMeteo() {
    return dataSource == DATA_SOURCE_OPEN_METEO;
}

bool isDataSourceForecastModel() {
    return dataSource == DATA_SOURCE_WEATHERFLOW || dataSource == DATA_SOURCE_OPEN_METEO;
}

bool isDataSourceNone() {
    return dataSource == DATA_SOURCE_NONE;
}

void toggleDataSource(int dir) {
    if (dir == 0) return;
    int next = dataSource + (dir > 0 ? 1 : -1);
    if (next > DATA_SOURCE_OPEN_METEO) {
        next = DATA_SOURCE_OWM;
    } else if (next < DATA_SOURCE_OWM) {
        next = DATA_SOURCE_OPEN_METEO;
    }
    setDataSource(next);
}

void setAutoRotateEnabled(bool enabled, bool persist) {
    autoRotate = enabled ? 1 : 0;
    if (persist) {
        saveDeviceSettings();
    }
}

void setAutoRotateInterval(int seconds, bool persist) {
    autoRotateInterval = constrain(seconds, 5, 300);
    if (persist) {
        saveDeviceSettings();
    }
}

void markSetupComplete(bool complete) {
    setupComplete = complete;
    initialSetupRequired = !complete;

    Preferences local;
    if (local.begin("visionwx", false)) {
        local.putBool("setupReady", setupComplete);
        local.end();
    }
}

void toggleAutoRotate(int dir) {
    setAutoRotateEnabled(((autoRotate + dir + 2) % 2) == 1);
}

void toggleTheme(int dir) {
    int previous = theme;
    theme = (theme + dir + 2) % 2;
    if (theme != previous) {
        saveDisplaySettings();
        themeRefreshPending = true;
    }
}

void adjustBrightness(int dir) {
    brightness += dir * 5;
    brightness = constrain(brightness, 1, 100);
}

void adjustTempOffset(int dir) {
    float step = (units.temp == TempUnit::F) ? (5.0f / 9.0f * wxv::defaults::kTempOffsetStepC) : wxv::defaults::kTempOffsetStepC;
    tempOffset = constrain(tempOffset + dir * step, wxv::defaults::kTempOffsetMinC, wxv::defaults::kTempOffsetMaxC);
}

void adjustHumOffset(int dir) {
    humOffset = constrain(humOffset + dir * wxv::defaults::kHumOffsetStep, wxv::defaults::kHumOffsetMin, wxv::defaults::kHumOffsetMax);
}

void adjustLightGain(int dir) {
    lightGain += dir * wxv::defaults::kLightGainStepPercent;
    lightGain = constrain(lightGain, wxv::defaults::kLightGainMinPercent, wxv::defaults::kLightGainMaxPercent);
    float lux = readBrightnessSensor();
    setDisplayBrightnessFromLux(lux);
}

void adjustScrollSpeed(int dir) {
    scrollLevel += dir;
    if (scrollLevel < 0) scrollLevel = 0;
    if (scrollLevel > 9) scrollLevel = 9;
    scrollSpeed = scrollDelays[scrollLevel];
}

void adjustVerticalScrollSpeed(int dir) {
    verticalScrollLevel += dir;
    if (verticalScrollLevel < 0) verticalScrollLevel = 0;
    if (verticalScrollLevel > 9) verticalScrollLevel = 9;
    verticalScrollSpeed = scrollDelays[verticalScrollLevel];
}

void tickAutoThemeSchedule()
{
    if (!autoThemeSchedule)
    {
        s_lastAppliedScheduledTheme = -1;
        return;
    }

    unsigned long nowMs = millis();
    if (s_lastAppliedScheduledTheme != -1 && (nowMs - s_lastAutoThemeCheck) < 15000)
    {
        return;
    }
    s_lastAutoThemeCheck = nowMs;

    DateTime localNow;
    if (!getLocalDateTime(localNow))
    {
        return;
    }
    int minutes = normalizeThemeScheduleMinutes(localNow.hour() * 60 + localNow.minute());
    int desiredTheme = determineScheduledTheme(minutes);
    if (desiredTheme != theme)
    {
        theme = desiredTheme;
        themeRefreshPending = true;
        saveDisplaySettings();
    }
    s_lastAppliedScheduledTheme = desiredTheme;
}

void tickAutoThemeAmbient(float lux, bool persist, bool force)
{
    if (!autoThemeAmbient)
    {
        s_lastAppliedAmbientTheme = -1;
        return;
    }

    unsigned long nowMs = millis();
    if (!force && s_lastAppliedAmbientTheme != -1 && (nowMs - s_lastAmbientThemeCheck) < 5000)
    {
        return;
    }
    s_lastAmbientThemeCheck = nowMs;

    if (isnan(lux) || lux < 0.0f)
    {
        Serial.println("[ThemeAmbient] lux invalid; skipping");
        return;
    }

    int desiredTheme = (lux < autoThemeLightThreshold) ? 1 : 0;
    if (desiredTheme != theme)
    {
        theme = desiredTheme;
        themeRefreshPending = true;
        if (persist)
        {
            saveDisplaySettings();
        }
    }
    s_lastAppliedAmbientTheme = desiredTheme;
}

void forceAutoThemeSchedule()
{
    s_lastAutoThemeCheck = 0;
    s_lastAppliedScheduledTheme = -1;
    tickAutoThemeSchedule();
}

