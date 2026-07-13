#include "datetimesettings.h"
#include <Preferences.h>
#include <EEPROM.h>
#include <WiFi.h>
#include <cstring>
#include <time.h>
#include <sys/time.h>
#include <cstdlib>
#include <cstdio>
#include <strings.h>
#include <algorithm>
#include <esp_sntp.h>
#include "display.h"
#include "display_runtime.h"
#include "chime_catalog.h"
#include "default_values.h"


int tzOffset = 0;      // Effective offset (minutes)
int tzStandardOffset = 0; // Base offset without DST (minutes)
bool tzAutoDst = false;
bool tzAutoByLocation = true;
static bool s_tzAutoDstPreferred = false;
int fmt24 = wxv::defaults::toStorage(wxv::defaults::kDefaults.timeFormat);
int dateFmt = wxv::defaults::kDefaults.dateFormatStorage;
bool hourlyTimeAnnouncementEnabled = false;
int hourlyAnnouncementSoundMode = 0;
extern RTC_DS3231 rtc;
char tzName[TZ_NAME_MAX] = "UTC";
char ntpServerHost[64] = "";
int ntpServerPreset = wxv::defaults::kDefaults.defaultNtpPreset; // default to pool.ntp.org
static int tzSelectedIndex = -1;

static const char *const kNtpPresetHosts[] = {
    "time.google.com",
    "pool.ntp.org",
    "us.pool.ntp.org"
};

const int NTP_PRESET_COUNT = sizeof(kNtpPresetHosts) / sizeof(kNtpPresetHosts[0]);
const int NTP_PRESET_CUSTOM = NTP_PRESET_COUNT;

static void refreshNtpHostCache();
static void applySystemTimezone();
static void updateTimezoneOffsetInternal(const DateTime* referenceUtc);
static bool getUtcNow(DateTime &out);
static bool applySyncedTimeToRtc(bool emitLog);
static void ensureSntpConfigured(bool restartClient);
static void resetSntpSyncTracking();
static bool waitForNtpSync(uint32_t timeoutMs);

static constexpr uint32_t kNtpSyncTimeoutMs = 15000UL;
static constexpr time_t kMinValidNtpEpoch = 1577836800; // 2020-01-01T00:00:00Z
static volatile bool s_ntpSyncPending = false;
static volatile time_t s_lastNtpSyncEpoch = 0;

struct DateTimeDefaultsInit {
    DateTimeDefaultsInit() {
        strncpy(ntpServerHost, wxv::defaults::kDefaults.ntpServer2, sizeof(ntpServerHost) - 1);
        ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
    }
};
static DateTimeDefaultsInit s_dateTimeDefaultsInit;

static const TimezoneInfo kTimezones[] = {
    {"Pacific/Honolulu",        "Honolulu",        "USA",        -600, DstRule::None,         21.3069f,  -157.8583f},
    {"America/Anchorage",       "Anchorage",       "USA",        -540, DstRule::NorthAmerica, 61.2181f,  -149.9003f},
    {"America/Los_Angeles",     "Los Angeles",     "USA",        -480, DstRule::NorthAmerica, 34.0522f,  -118.2437f},
    {"America/Phoenix",         "Phoenix",         "USA",        -420, DstRule::None,         33.4484f,  -112.0740f},
    {"America/Denver",          "Denver",          "USA",        -420, DstRule::NorthAmerica, 39.7392f,  -104.9903f},
    {"America/Chicago",         "Chicago",         "USA",        -360, DstRule::NorthAmerica, 41.8781f,   -87.6298f},
    {"America/Regina",          "Regina",          "Canada",     -360, DstRule::None,         50.4452f,  -104.6189f},
    {"America/Mexico_City",     "Mexico City",     "Mexico",     -360, DstRule::None,         19.4326f,   -99.1332f},
    {"America/New_York",        "New York",        "USA",        -300, DstRule::NorthAmerica, 40.7128f,   -74.0060f},
    {"America/Cancun",          "Cancun",          "Mexico",     -300, DstRule::None,         21.1619f,   -86.8515f},
    {"America/Halifax",         "Halifax",         "Canada",     -240, DstRule::NorthAmerica, 44.6488f,   -63.5752f},
    {"America/Puerto_Rico",     "San Juan",        "Puerto Rico",-240, DstRule::None,         18.4655f,   -66.1057f},
    {"America/St_Johns",        "St. John's",      "Canada",     -210, DstRule::Newfoundland, 47.5615f,   -52.7126f},
    {"America/Los_Angeles_GG",  "Garden Grove",    "USA",        -480, DstRule::NorthAmerica, 33.7743f,  -117.9379f},
    {"America/Sao_Paulo",       "Sao Paulo",       "Brazil",     -180, DstRule::None,        -23.5505f,   -46.6333f},
    {"Atlantic/Azores",         "Azores",          "Portugal",    -60, DstRule::Azores,       37.7412f,   -25.6756f},
    {"UTC",                     "UTC",             "-",             0, DstRule::None,          51.4769f,     0.0005f},
    {"Europe/London",           "London",          "United Kingdom", 0, DstRule::Europe,       51.5074f,    -0.1278f},
    {"Europe/Berlin",           "Berlin",          "Germany",      60, DstRule::Europe,       52.5200f,    13.4050f},
    {"Europe/Athens",           "Athens",          "Greece",      120, DstRule::Europe,       37.9838f,    23.7275f},
    {"Europe/Moscow",           "Moscow",          "Russia",      180, DstRule::None,         55.7558f,    37.6173f},
    {"Asia/Dubai",              "Dubai",           "UAE",         240, DstRule::None,         25.2048f,    55.2708f},
    {"Asia/Karachi",            "Karachi",         "Pakistan",    300, DstRule::None,         24.8607f,    67.0011f},
    {"Asia/Kolkata",            "Mumbai/Delhi",    "India",       330, DstRule::None,         19.0760f,    72.8777f},
    {"Asia/Dhaka",              "Dhaka",           "Bangladesh",  360, DstRule::None,         23.8103f,    90.4125f},
    {"Asia/Bangkok",            "Bangkok",         "Thailand",    420, DstRule::None,         13.7563f,   100.5018f},
    {"Asia/Ho_Chi_Minh",        "Hanoi",           "Vietnam",     420, DstRule::None,         21.0278f,   105.8342f},
    {"Asia/Ho_Chi_Minh_SGN",    "Saigon",          "Vietnam",     420, DstRule::None,         10.8231f,   106.6297f},
    {"Asia/Ho_Chi_Minh_HUE",    "Hue",             "Vietnam",     420, DstRule::None,         16.4637f,   107.5909f},
    {"Asia/Hong_Kong",          "Hong Kong",       "China",       480, DstRule::None,         22.3193f,   114.1694f},
    {"Asia/Tokyo",              "Tokyo",           "Japan",       540, DstRule::None,         35.6762f,   139.6503f},
    {"Australia/Adelaide",      "Adelaide",        "Australia",   570, DstRule::Australia,   -34.9285f,   138.6007f},
    {"Australia/Sydney",        "Sydney",          "Australia",   600, DstRule::Australia,   -33.8688f,   151.2093f},
    {"Pacific/Noumea",          "Noumea",          "New Caledonia", 660, DstRule::None,      -22.2558f,   166.4505f},
    {"Pacific/Auckland",        "Auckland",        "New Zealand", 720, DstRule::NewZealand,  -36.8509f,   174.7645f}
};

static const size_t kTimezoneCount = sizeof(kTimezones) / sizeof(kTimezones[0]);
static const char *const kTimezoneLabels[kTimezoneCount] = {
    "Honolulu, USA (UTC-10:00)",
    "Anchorage, USA (UTC-09:00)",
    "Los Angeles, USA (UTC-08:00)",
    "Phoenix, USA (UTC-07:00)",
    "Denver, USA (UTC-07:00)",
    "Chicago, USA (UTC-06:00)",
    "Regina, Canada (UTC-06:00)",
    "Mexico City, Mexico (UTC-06:00)",
    "New York, USA (UTC-05:00)",
    "Cancun, Mexico (UTC-05:00)",
    "Halifax, Canada (UTC-04:00)",
    "San Juan, Puerto Rico (UTC-04:00)",
    "St. John's, Canada (UTC-03:30)",
    "Garden Grove, USA (UTC-08:00)",
    "Sao Paulo, Brazil (UTC-03:00)",
    "Azores, Portugal (UTC-01:00)",
    "UTC, - (UTC+00:00)",
    "London, United Kingdom (UTC+00:00)",
    "Berlin, Germany (UTC+01:00)",
    "Athens, Greece (UTC+02:00)",
    "Moscow, Russia (UTC+03:00)",
    "Dubai, UAE (UTC+04:00)",
    "Karachi, Pakistan (UTC+05:00)",
    "Mumbai/Delhi, India (UTC+05:30)",
    "Dhaka, Bangladesh (UTC+06:00)",
    "Bangkok, Thailand (UTC+07:00)",
    "Hanoi, Vietnam (UTC+07:00)",
    "Saigon, Vietnam (UTC+07:00)",
    "Hue, Vietnam (UTC+07:00)",
    "Hong Kong, China (UTC+08:00)",
    "Tokyo, Japan (UTC+09:00)",
    "Adelaide, Australia (UTC+09:30)",
    "Sydney, Australia (UTC+10:00)",
    "Noumea, New Caledonia (UTC+11:00)",
    "Auckland, New Zealand (UTC+12:00)"
};

static bool isLeapYear(int year)
{
    if ((year % 4) != 0)
        return false;
    if ((year % 100) != 0)
        return true;
    return (year % 400) == 0;
}

static int daysInMonth(int year, int month)
{
    static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int days = kDays[(month - 1) % 12];
    if (month == 2 && isLeapYear(year))
        days = 29;
    return days;
}

int daysInMonthForYearMonth(int year, int month)
{
    if (month < 1)
        month = 1;
    if (month > 12)
        month = 12;
    return daysInMonth(year, month);
}

static int nthWeekdayOfMonth(int year, int month, int weekday, int nth)
{
    DateTime firstDay(year, month, 1, 0, 0, 0);
    int firstDow = firstDay.dayOfTheWeek(); // 0=Sunday
    int delta = (weekday - firstDow + 7) % 7;
    int day = 1 + delta + 7 * (nth - 1);
    int dim = daysInMonth(year, month);
    if (day > dim)
        day -= 7;
    return day;
}

static int lastWeekdayOfMonth(int year, int month, int weekday)
{
    int dim = daysInMonth(year, month);
    DateTime lastDate(year, month, dim, 0, 0, 0);
    int lastDow = lastDate.dayOfTheWeek();
    int delta = (lastDow - weekday + 7) % 7;
    return dim - delta;
}

static void computeDstLocalRange(const TimezoneInfo& tz, int year, DateTime& startLocal, DateTime& endLocal)
{
    switch (tz.dstRule)
    {
    case DstRule::NorthAmerica:
    case DstRule::Newfoundland:
    {
        int startDay = nthWeekdayOfMonth(year, 3, 0, 2);  // second Sunday March
        int endDay = nthWeekdayOfMonth(year, 11, 0, 1);   // first Sunday November
        startLocal = DateTime(year, 3, startDay, 2, 0, 0);
        endLocal = DateTime(year, 11, endDay, 2, 0, 0);
        break;
    }
    case DstRule::Europe:
    {
        int startDay = lastWeekdayOfMonth(year, 3, 0);    // last Sunday March
        int endDay = lastWeekdayOfMonth(year, 10, 0);     // last Sunday October
        startLocal = DateTime(year, 3, startDay, 2, 0, 0);
        endLocal = DateTime(year, 10, endDay, 3, 0, 0);
        break;
    }
    case DstRule::Azores:
    {
        int startDay = lastWeekdayOfMonth(year, 3, 0);
        int endDay = lastWeekdayOfMonth(year, 10, 0);
        startLocal = DateTime(year, 3, startDay, 0, 0, 0);
        endLocal = DateTime(year, 10, endDay, 1, 0, 0);
        break;
    }
    case DstRule::Australia:
    {
        int startDay = nthWeekdayOfMonth(year, 10, 0, 1); // first Sunday October
        int endDay = nthWeekdayOfMonth(year, 4, 0, 1);    // first Sunday April
        startLocal = DateTime(year, 10, startDay, 2, 0, 0);
        endLocal = DateTime(year, 4, endDay, 3, 0, 0);
        break;
    }
    case DstRule::NewZealand:
    {
        int startDay = lastWeekdayOfMonth(year, 9, 0);    // last Sunday September
        int endDay = nthWeekdayOfMonth(year, 4, 0, 1);    // first Sunday April
        startLocal = DateTime(year, 9, startDay, 2, 0, 0);
        endLocal = DateTime(year, 4, endDay, 3, 0, 0);
        break;
    }
    case DstRule::None:
    default:
        startLocal = endLocal = DateTime(2000, 1, 1, 0, 0, 0);
        break;
    }
}

static void computeDstUtcRange(const TimezoneInfo& tz, int year, DateTime& startUtc, DateTime& endUtc)
{
    DateTime startLocal, endLocal;
    computeDstLocalRange(tz, year, startLocal, endLocal);

    if (tz.dstRule == DstRule::None)
    {
        startUtc = endUtc = DateTime(2000, 1, 1, 0, 0, 0);
        return;
    }

    int64_t startEpoch = static_cast<int64_t>(startLocal.unixtime()) - static_cast<int64_t>(tz.offsetMinutes) * 60;
    int64_t endEpoch = static_cast<int64_t>(endLocal.unixtime()) - static_cast<int64_t>(tz.offsetMinutes + 60) * 60;

    if (startEpoch < 0)
        startEpoch = 0;
    if (endEpoch < 0)
        endEpoch = 0;

    startUtc = DateTime(static_cast<uint32_t>(startEpoch));
    endUtc = DateTime(static_cast<uint32_t>(endEpoch));
}

static bool isDstActiveUtc(const TimezoneInfo& tz, const DateTime& utc)
{
    if (tz.dstRule == DstRule::None)
        return false;

    DateTime startUtc, endUtc;
    computeDstUtcRange(tz, utc.year(), startUtc, endUtc);

    uint32_t current = utc.unixtime();
    uint32_t startEpoch = startUtc.unixtime();
    uint32_t endEpoch = endUtc.unixtime();

    if (startEpoch <= endEpoch)
        return current >= startEpoch && current < endEpoch;
    return current >= startEpoch || current < endEpoch;
}

static bool isDstActiveLocal(const TimezoneInfo& tz, const DateTime& local)
{
    if (tz.dstRule == DstRule::None)
        return false;

    DateTime startUtc, endUtc;
    computeDstUtcRange(tz, local.year(), startUtc, endUtc);

    TimeSpan stdOffset(tz.offsetMinutes * 60);
    TimeSpan dstOffset((tz.offsetMinutes + 60) * 60);

    DateTime startLocal = startUtc + stdOffset;
    DateTime endLocal = endUtc + dstOffset;

    if (startLocal.unixtime() <= endLocal.unixtime())
        return local >= startLocal && local < endLocal;
    return local >= startLocal || local < endLocal;
}

size_t timezoneCount()
{
    return kTimezoneCount;
}

const TimezoneInfo& timezoneInfoAt(size_t index)
{
    if (index >= kTimezoneCount)
        return kTimezones[0];
    return kTimezones[index];
}

const char* timezoneLabelAt(size_t index)
{
    if (index >= kTimezoneCount)
        return "";
    return kTimezoneLabels[index];
}

int timezoneIndexFromId(const char* id)
{
    if (!id || !id[0])
        return -1;
    for (size_t i = 0; i < kTimezoneCount; ++i)
    {
        if (strcasecmp(kTimezones[i].id, id) == 0)
            return static_cast<int>(i);
    }
    return -1;
}

int timezoneCurrentIndex()
{
    return tzSelectedIndex;
}

bool timezoneSupportsDst(size_t index)
{
    if (index >= kTimezoneCount)
        return false;
    return kTimezones[index].dstRule != DstRule::None;
}

bool timezoneIsCustom()
{
    return tzSelectedIndex < 0;
}

const char* currentTimezoneId()
{
    return timezoneIsCustom() ? "" : tzName;
}

static void setTimezoneInternal(int index)
{
    if (index < 0 || index >= static_cast<int>(kTimezoneCount))
    {
        tzSelectedIndex = -1;
        tzName[0] = '\0';
        return;
    }
    tzSelectedIndex = index;
    strncpy(tzName, kTimezones[index].id, TZ_NAME_MAX - 1);
    tzName[TZ_NAME_MAX - 1] = '\0';
    tzStandardOffset = kTimezones[index].offsetMinutes;
}

void selectTimezoneByIndex(int index)
{
    if (index < 0 || index >= static_cast<int>(kTimezoneCount))
        return;

    setTimezoneInternal(index);
    tzAutoDst = timezoneSupportsDst(index) ? s_tzAutoDstPreferred : false;

    updateTimezoneOffsetInternal(nullptr);
}

void setCustomTimezoneOffset(int offsetMinutes)
{
    offsetMinutes = std::max(-720, std::min(840, offsetMinutes));
    tzSelectedIndex = -1;
    tzStandardOffset = offsetMinutes;
    tzAutoDst = false;
    tzName[0] = '\0';
    updateTimezoneOffsetInternal(nullptr);
}

void setTimezoneAutoDst(bool enable)
{
    s_tzAutoDstPreferred = enable;

    if (tzSelectedIndex < 0)
        enable = false;
    else if (!timezoneSupportsDst(static_cast<size_t>(tzSelectedIndex)))
        enable = false;

    if (tzAutoDst == enable)
        return;
    tzAutoDst = enable;
    updateTimezoneOffsetInternal(nullptr);
}

void setTimezoneAutoByLocation(bool enable)
{
    tzAutoByLocation = enable;
}

int timezoneOffsetForUtc(const DateTime& utc)
{
    int offset = tzStandardOffset;
    if (tzAutoDst && tzSelectedIndex >= 0)
    {
        const TimezoneInfo& info = kTimezones[tzSelectedIndex];
        if (isDstActiveUtc(info, utc))
            offset += 60;
    }
    return offset;
}

int timezoneOffsetForUtcAtIndex(int index, const DateTime& utc)
{
    if (index < 0 || index >= static_cast<int>(kTimezoneCount))
        return 0;

    const TimezoneInfo &info = kTimezones[index];
    int offset = info.offsetMinutes;
    if (info.dstRule != DstRule::None && isDstActiveUtc(info, utc))
    {
        offset += 60;
    }
    return offset;
}

int timezoneOffsetForLocal(const DateTime& local)
{
    int offset = tzStandardOffset;
    if (tzAutoDst && tzSelectedIndex >= 0)
    {
        const TimezoneInfo& info = kTimezones[tzSelectedIndex];
        if (isDstActiveLocal(info, local))
            offset += 60;
    }
    return offset;
}

static void applySystemTimezone()
{
    char tzEnv[16];
    if (tzOffset == 0)
    {
        strcpy(tzEnv, "UTC0");
    }
    else
    {
        int absMinutes = std::abs(tzOffset);
        int hours = absMinutes / 60;
        int minutes = absMinutes % 60;
        char sign = (tzOffset >= 0) ? '-' : '+';
        if (minutes == 0)
        {
            snprintf(tzEnv, sizeof(tzEnv), "UTC%c%02d", sign, hours);
        }
        else
        {
            snprintf(tzEnv, sizeof(tzEnv), "UTC%c%02d:%02d", sign, hours, minutes);
        }
    }
    setenv("TZ", tzEnv, 1);
    tzset();
}

static bool getUtcNow(DateTime &out)
{
    if (rtcReady)
    {
        out = rtc.now();
        return true;
    }

    time_t now = time(nullptr);
    if (now > 0)
    {
        out = DateTime(static_cast<uint32_t>(now));
        return true;
    }
    return false;
}

void updateTimezoneOffset()
{
    updateTimezoneOffsetInternal(nullptr);
}

void updateTimezoneOffsetWithUtc(const DateTime& utc)
{
    updateTimezoneOffsetInternal(&utc);
}

static void updateTimezoneOffsetInternal(const DateTime* referenceUtc)
{
    bool forceApply = (referenceUtc != nullptr);
    DateTime utc;
    if (referenceUtc)
    {
        utc = *referenceUtc;
    }
    else
    {
        if (!getUtcNow(utc))
        {
            tzOffset = tzStandardOffset;
            applySystemTimezone();
            return;
        }
    }

    int newOffset = tzStandardOffset;
    if (tzAutoDst && tzSelectedIndex >= 0)
    {
        const TimezoneInfo& info = kTimezones[tzSelectedIndex];
        if (isDstActiveUtc(info, utc))
            newOffset += 60;
    }

    bool offsetChanged = (tzOffset != newOffset);
    tzOffset = newOffset;
    if (offsetChanged || forceApply)
    {
        applySystemTimezone();
    }
}

const char *ntpPresetHost(int index)
{
    if (index >= 0 && index < NTP_PRESET_COUNT)
    {
        return kNtpPresetHosts[index];
    }
    if (index == NTP_PRESET_CUSTOM)
    {
        return ntpServerHost;
    }
    return "";
}

void setNtpServerFromHostString(const String& rawHost)
{
    String host = rawHost;
    host.trim();
    if (host.isEmpty())
    {
        host = "pool.ntp.org";
    }

    bool matched = false;
    for (int i = 0; i < NTP_PRESET_COUNT; ++i)
    {
        if (host.equalsIgnoreCase(kNtpPresetHosts[i]))
        {
            ntpServerPreset = i;
            matched = true;
            break;
        }
    }

    if (matched)
    {
        strncpy(ntpServerHost, kNtpPresetHosts[ntpServerPreset], sizeof(ntpServerHost) - 1);
        ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
    }
    else
    {
        ntpServerPreset = NTP_PRESET_CUSTOM;
        host.toCharArray(ntpServerHost, sizeof(ntpServerHost));
        ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
    }

    refreshNtpHostCache();
}

bool getLocalDateTime(DateTime &out)
{
    DateTime utc;
    if (getUtcNow(utc))
    {
        updateTimezoneOffsetWithUtc(utc);
        out = utcToLocal(utc, tzOffset);
        return true;
    }

    struct tm timeinfo{};
    if (!getLocalTime(&timeinfo))
    {
        return false;
    }

    DateTime local(timeinfo.tm_year + 1900,
                   timeinfo.tm_mon + 1,
                   timeinfo.tm_mday,
                   timeinfo.tm_hour,
                   timeinfo.tm_min,
                   timeinfo.tm_sec);

    int offset = timezoneOffsetForLocal(local);
    DateTime derivedUtc = localToUtc(local, offset);
    updateTimezoneOffsetWithUtc(derivedUtc);
    out = utcToLocal(derivedUtc, tzOffset);
    return true;
}

void setSystemTimeFromDateTime(const DateTime &dt)
{
    struct timeval tv;
    tv.tv_sec = dt.unixtime();
    tv.tv_usec = 0;
    settimeofday(&tv, nullptr);
}

DateTime utcToLocal(const DateTime &utc, int offsetMinutes)
{
    int32_t offsetSeconds = static_cast<int32_t>(offsetMinutes) * 60;
    TimeSpan offsetSpan(offsetSeconds);
    return utc + offsetSpan;
}

DateTime utcToLocal(const DateTime &utc)
{
    updateTimezoneOffsetWithUtc(utc);
    return utcToLocal(utc, tzOffset);
}

DateTime localToUtc(const DateTime &local, int offsetMinutes)
{
    int32_t offsetSeconds = static_cast<int32_t>(offsetMinutes) * 60;
    TimeSpan offsetSpan(offsetSeconds);
    return local - offsetSpan;
}

DateTime localToUtc(const DateTime &local)
{
    int offset = timezoneOffsetForLocal(local);
    return localToUtc(local, offset);
}
#define EEPROM_ADDR_DT 0x00

void loadDateTimeSettings()
{
    Preferences prefs;
    prefs.begin("visionwx", true);

    int storedOffset = prefs.getInt("tz_offset", 0);
    int storedStd = prefs.getInt("tz_std", storedOffset);
    dateFmt = prefs.getInt("date_fmt", wxv::defaults::kDefaults.dateFormatStorage);
    fmt24 = prefs.getInt("time_24h", wxv::defaults::toStorage(wxv::defaults::kDefaults.timeFormat));
    hourlyTimeAnnouncementEnabled = prefs.getBool("hourAnnounce", false);
    hourlyAnnouncementSoundMode = prefs.getInt("hourAnnSound", 0);
    bool storedAutoDst = prefs.getBool("tz_dst_auto", false);
    // Auto is the default for new/factory-reset devices. If the user has
    // explicitly selected Manual, Preferences still returns the saved false.
    bool storedAutoByLocation = prefs.getBool("tz_loc_auto", true);
    ntpServerPreset = prefs.getInt("ntp_preset", -1);
    String savedHost = prefs.getString("ntp_host", wxv::defaults::kDefaults.ntpServer2);
    String storedName = prefs.getString("tz_name", "");
    prefs.end();

    savedHost.trim();
    if (savedHost.isEmpty())
    {
        savedHost = "pool.ntp.org";
    }

    storedName.trim();

    tzOffset = storedOffset;
    tzStandardOffset = storedStd;
    tzSelectedIndex = -1;
    tzName[0] = '\0';

    if (storedName.length() > 0)
    {
        int idx = timezoneIndexFromId(storedName.c_str());
        if (idx >= 0)
        {
            setTimezoneInternal(idx);
        }
    }

    if (tzSelectedIndex < 0)
    {
        for (size_t i = 0; i < kTimezoneCount; ++i)
        {
            if (kTimezones[i].offsetMinutes == storedStd)
            {
                setTimezoneInternal(static_cast<int>(i));
                break;
            }
        }
    }

    if (tzSelectedIndex < 0)
    {
        tzStandardOffset = storedStd;
    }

    s_tzAutoDstPreferred = storedAutoDst;
    tzAutoByLocation = storedAutoByLocation;
    if (tzSelectedIndex < 0)
    {
        tzAutoDst = false;
    }
    else
    {
        tzAutoDst = s_tzAutoDstPreferred && timezoneSupportsDst(static_cast<size_t>(tzSelectedIndex));
    }

    if (ntpServerPreset < 0 || ntpServerPreset > NTP_PRESET_CUSTOM)
    {
        ntpServerPreset = NTP_PRESET_CUSTOM;
        for (int i = 0; i < NTP_PRESET_COUNT; ++i)
        {
            if (savedHost.equalsIgnoreCase(kNtpPresetHosts[i]))
            {
                ntpServerPreset = i;
                break;
            }
        }
    }

    if (ntpServerPreset >= 0 && ntpServerPreset < NTP_PRESET_COUNT)
    {
        strncpy(ntpServerHost, kNtpPresetHosts[ntpServerPreset], sizeof(ntpServerHost) - 1);
        ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
    }
    else
    {
        ntpServerPreset = NTP_PRESET_CUSTOM;
        savedHost.toCharArray(ntpServerHost, sizeof(ntpServerHost));
    }

    if (ntpServerPreset == NTP_PRESET_CUSTOM)
    {
        for (int i = 0; i < NTP_PRESET_COUNT; ++i)
        {
            if (savedHost.equalsIgnoreCase(kNtpPresetHosts[i]))
            {
                ntpServerPreset = i;
                strncpy(ntpServerHost, kNtpPresetHosts[i], sizeof(ntpServerHost) - 1);
                ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
                break;
            }
        }
    }

    hourlyAnnouncementSoundMode = constrain(hourlyAnnouncementSoundMode, 0, static_cast<int>(wxv::audio::chimeCount()));

    refreshNtpHostCache();
    applySystemTimezone();
    updateTimezoneOffset();
}

void saveDateTimeSettings()
{
    Preferences prefs;
    prefs.begin("visionwx", false);

    updateTimezoneOffset();

    prefs.putInt("tz_offset", tzOffset);
    prefs.putInt("tz_std", tzStandardOffset);
    prefs.putBool("tz_dst_auto", s_tzAutoDstPreferred);
    prefs.putBool("tz_loc_auto", tzAutoByLocation);
    prefs.putString("tz_name", timezoneIsCustom() ? "" : tzName);
    prefs.putInt("date_fmt", dateFmt);
    prefs.putInt("time_24h", fmt24);
    prefs.putBool("hourAnnounce", hourlyTimeAnnouncementEnabled);
    prefs.putInt("hourAnnSound", constrain(hourlyAnnouncementSoundMode, 0, static_cast<int>(wxv::audio::chimeCount())));

    refreshNtpHostCache();
    const char *toStore = (ntpServerPreset >= 0 && ntpServerPreset < NTP_PRESET_COUNT)
                              ? kNtpPresetHosts[ntpServerPreset]
                              : ntpServerHost;
    prefs.putString("ntp_host", toStore);
    prefs.putInt("ntp_preset", ntpServerPreset);
    prefs.end();

    if (ntpServerPreset >= 0 && ntpServerPreset < NTP_PRESET_COUNT)
    {
        strncpy(ntpServerHost, toStore, sizeof(ntpServerHost) - 1);
        ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
    }
}


void saveDateTimeToEEPROM(const DateTime& dt) {
    EEPROM.write(EEPROM_ADDR_DT + 0, (dt.year() >> 8) & 0xFF);
    EEPROM.write(EEPROM_ADDR_DT + 1, dt.year() & 0xFF);
    EEPROM.write(EEPROM_ADDR_DT + 2, dt.month());
    EEPROM.write(EEPROM_ADDR_DT + 3, dt.day());
    EEPROM.write(EEPROM_ADDR_DT + 4, dt.hour());
    EEPROM.write(EEPROM_ADDR_DT + 5, dt.minute());
    EEPROM.write(EEPROM_ADDR_DT + 6, dt.second());
    EEPROM.commit();
}

DateTime loadDateTimeFromEEPROM() {
    int year = (EEPROM.read(EEPROM_ADDR_DT + 0) << 8) | EEPROM.read(EEPROM_ADDR_DT + 1);
    int month = EEPROM.read(EEPROM_ADDR_DT + 2);
    int day = EEPROM.read(EEPROM_ADDR_DT + 3);
    int hour = EEPROM.read(EEPROM_ADDR_DT + 4);
    int minute = EEPROM.read(EEPROM_ADDR_DT + 5);
    int second = EEPROM.read(EEPROM_ADDR_DT + 6);
    return DateTime(year, month, day, hour, minute, second);
}

// Utility: Apply TZ offset to struct tm (if you want)
void applyTimeZoneOffset(struct tm& tminfo, int offsetMins) {
    time_t t = mktime(&tminfo);
    t += offsetMins * 60;
    tminfo = *localtime(&t);
}

// Optional: Clamp values to legal range
void clampDateTimeFields(int& year, int& month, int& day, int& hour, int& min, int& sec) {
    if (year < 2020) year = 2020;
    if (year > 2099) year = 2099;
    if (month < 1) month = 1;
    if (month > 12) month = 12;
    int maxDay = daysInMonthForYearMonth(year, month);
    if (day < 1) day = 1;
    if (day > maxDay) day = maxDay;
    if (hour < 0) hour = 0;
    if (hour > 23) hour = 23;
    if (min < 0) min = 0;
    if (min > 59) min = 59;
    if (sec < 0) sec = 0;
    if (sec > 59) sec = 59;
}

static void refreshNtpHostCache()
{
    if (ntpServerPreset >= 0 && ntpServerPreset < NTP_PRESET_COUNT)
    {
        const char *presetHost = kNtpPresetHosts[ntpServerPreset];
        strncpy(ntpServerHost, presetHost, sizeof(ntpServerHost) - 1);
        ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
    }
    else
    {
        ntpServerPreset = NTP_PRESET_CUSTOM;
        if (strlen(ntpServerHost) == 0)
        {
            strncpy(ntpServerHost, "pool.ntp.org", sizeof(ntpServerHost) - 1);
            ntpServerHost[sizeof(ntpServerHost) - 1] = '\0';
        }
    }
}

static bool isValidNtpEpoch(time_t epoch)
{
    return epoch >= kMinValidNtpEpoch;
}

static void onNtpTimeSync(struct timeval *tv)
{
    if (!tv)
        return;

    s_lastNtpSyncEpoch = tv->tv_sec;
    s_ntpSyncPending = true;
}

static void resetSntpSyncTracking()
{
    s_ntpSyncPending = false;
    if (esp_sntp_enabled())
    {
        sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
    }
}

static void ensureSntpConfigured(bool restartClient)
{
    refreshNtpHostCache();
    resetSntpSyncTracking();

    sntp_set_time_sync_notification_cb(onNtpTimeSync);
    sntp_set_sync_mode(SNTP_SYNC_MODE_IMMED);
    sntp_set_sync_interval(std::max<uint32_t>(15000UL, wxv::defaults::kDefaults.ntpSyncIntervalMs));
    esp_sntp_setservername(0, ntpServerHost);
    esp_sntp_setservername(1, "time.google.com");
    esp_sntp_setservername(2, "time.nist.gov");

    if (esp_sntp_enabled())
    {
        if (restartClient)
            sntp_restart();
        return;
    }

    esp_sntp_init();
}

static bool applySyncedTimeToRtc(bool emitLog)
{
    time_t nowUtc = time(nullptr);
    if (!isValidNtpEpoch(nowUtc))
        return false;

    DateTime newUtc(static_cast<uint32_t>(nowUtc));
    updateTimezoneOffsetWithUtc(newUtc);
    applySystemTimezone();

    bool rtcOk = rtcReady;
    if (!rtcOk)
    {
        rtcOk = rtc.begin();
        rtcReady = rtcOk;
    }

    if (rtcOk)
    {
        rtc.adjust(newUtc);
    }
    else if (emitLog)
    {
        Serial.println("[NTP] RTC not detected; using system clock only");
    }

    if (emitLog)
    {
        DateTime localTime = utcToLocal(newUtc, tzOffset);
        Serial.printf("[NTP] Time set (local): %04d-%02d-%02d %02d:%02d:%02d\n",
                      localTime.year(), localTime.month(), localTime.day(),
                      localTime.hour(), localTime.minute(), localTime.second());
        Serial.printf("[NTP] Stored UTC: %04d-%02d-%02d %02d:%02d:%02d\n",
                      newUtc.year(), newUtc.month(), newUtc.day(),
                      newUtc.hour(), newUtc.minute(), newUtc.second());
    }

    reset_Time_and_Date_Display = true;
    return true;
}

static bool waitForNtpSync(uint32_t timeoutMs)
{
    uint32_t startMs = millis();
    while (static_cast<uint32_t>(millis() - startMs) < timeoutMs)
    {
        if (s_ntpSyncPending)
        {
            servicePendingTimeSync();
            return isValidNtpEpoch(time(nullptr));
        }

        if (esp_sntp_enabled())
        {
            sntp_sync_status_t syncStatus = sntp_get_sync_status();
            if (syncStatus == SNTP_SYNC_STATUS_COMPLETED)
            {
                return applySyncedTimeToRtc(false);
            }
            if (syncStatus == SNTP_SYNC_STATUS_IN_PROGRESS && isValidNtpEpoch(time(nullptr)))
            {
                return applySyncedTimeToRtc(false);
            }
        }

        delay(200);
    }
    return false;
}

bool syncTimeFromNTP() {
    if (WiFi.status() != WL_CONNECTED)
    {
        Serial.println("[NTP] Sync skipped (WiFi not connected)");
        return false;
    }

    Serial.println("Syncing time from NTP...");

    restartAutomaticTimeSync();
    if (!waitForNtpSync(kNtpSyncTimeoutMs))
    {
        Serial.println("[NTP] Sync timed out");
        applySystemTimezone();
        return false;
    }

    servicePendingTimeSync();
    if (!isValidNtpEpoch(time(nullptr)))
    {
        Serial.println("[NTP] Sync failed to produce a valid clock");
        applySystemTimezone();
        return false;
    }

    return applySyncedTimeToRtc(true);
}

void restartAutomaticTimeSync()
{
    if (WiFi.status() != WL_CONNECTED)
        return;

    ensureSntpConfigured(true);
    Serial.printf("[NTP] SNTP configured: primary=%s interval=%lu ms\n",
                  ntpServerHost,
                  static_cast<unsigned long>(sntp_get_sync_interval()));
}

void servicePendingTimeSync()
{
    if (!s_ntpSyncPending)
        return;

    s_ntpSyncPending = false;
    if (!applySyncedTimeToRtc(true))
    {
        Serial.printf("[NTP] Ignoring invalid sync epoch: %ld\n", static_cast<long>(s_lastNtpSyncEpoch));
    }
}
