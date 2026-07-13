#include <Arduino.h>
#include "audio_announcer.h"
#include "mp3_player.h"
#include "menu.h"
#include "display.h"
#include <vector>
#include <math.h>
#include <Preferences.h>
#include "settings.h"
#include "system.h"
#include "utils.h"
#include "WiFi.h"
#include "keyboard.h"
#include "InfoModal.h"
#include "datetimesettings.h"
#include "ir_codes.h"
#include "SPIFFS.h"
#include "units.h"
#include "sensors.h"
#include "weather_countries.h"
#include "tempest.h"
#include "alarm.h"
#include "noaa.h"
#include "wifisettings.h"
#include "config.h"
#include "worldtime.h"
#include "notifications.h"
#include "app_state.h"
#include "ui_theme.h"
#include <cstring>
//#include <esp_partition.h>
#include <esp_ota_ops.h>

MenuStack menuStack;
bool menuActive = false;

void (*pendingModalFn)() = nullptr;
unsigned long pendingModalTime = 0;

// Display modal state helpers
bool preserveDisplayModeTemp = false;
int cachedDisplayModeTemp = 0;
int autoThemeModeTemp = 0;

extern void connectToWiFi();
extern ScreenMode currentScreen;
// extern const int SCREEN_COUNT;
void handleScreenSwitch(int dir);
static AppState &app = appState();
#define wifiSSID app.wifiSSID
#define wifiPass app.wifiPass
#define owmCity app.owmCity
#define owmApiKey app.owmApiKey
#define wfToken app.wfToken
#define wfStationId app.wfStationId
#define humOffset app.humOffset
#define owmCountryIndex app.owmCountryIndex
#define owmCountryCustom app.owmCountryCustom
#define tempOffset app.tempOffset
#define lightGain app.lightGain
#define dayFormat app.dayFormat
#define dataSource app.dataSource
#define autoRotate app.autoRotate
#define autoRotateInterval app.autoRotateInterval
#define manualScreen app.manualScreen
#define units app.units
#define theme app.theme
#define brightness app.brightness
#define scrollSpeed app.scrollSpeed
#define verticalScrollSpeed app.verticalScrollSpeed
#define scrollLevel app.scrollLevel
#define verticalScrollLevel app.verticalScrollLevel
#define autoBrightness app.autoBrightness
#define customMsg app.customMsg
#define fmt24 app.fmt24
#define dateFmt app.dateFmt
#define deviceHostname app.deviceHostname

namespace
{
void playMenuUiSound(const char *key)
{
    wxv::announce::playUiSound(key);
}
}

InfoModal sysInfoModal("Sys Info");
InfoModal wifiInfoModal("WiFi Info");
InfoModal dateModal("Date/Time");
InfoModal mainMenuModal("Main Menu");
InfoModal deviceModal("Device");
InfoModal dataSourceModal("Data Source");
InfoModal displayModal("Display");
InfoModal soundModal("Sound");
InfoModal weatherModal("OW Map");
InfoModal tempestModal("WF Tempest");
InfoModal calibrationModal("Calibration");
InfoModal systemModal("System");
InfoModal audioAnnouncementsModal("Audio Announce");
InfoModal scenePreviewModal("Preview Scr");
InfoModal setupPromptModal("Welcome");
InfoModal wifiSettingsModal("WiFi Setting");
InfoModal unitSettingsModal("Units");
InfoModal alarmModal("Alarm");
InfoModal mqttModal("MQTT");
InfoModal noaaModal("Alerts");
InfoModal locationModal("Location");
InfoModal worldTimeModal("World Time");
InfoModal manageTzModal("Manage TZ");
InfoModal addWorldCityModal("Add World City");
InfoModal customWorldCityModal("Custom City");

int alarmSlotSelection = 0;
int alarmSlotShown = 0;

char wifiSSIDBuf[33]; // max SSID length + 1
char wifiPassBuf[65];

// --- Menu State ---
MenuLevel currentMenuLevel = MENU_MAIN;
int currentMenuIndex = 0;
unsigned long lastMenuActivity = 0;

int menuScroll = 0;
const int visibleLines = 4;
// int scrollOffset = 0;
int wifiMenuScroll = 0;
const int wifiVisibleLines = 3;

bool wifiSelecting = false;
static bool s_suppressNextMenuOkTone = false;
static unsigned long s_menuOkGuardUntilMs = 0;
static bool wifiSelectReturnToSettings = false;
StringList foundSSIDs;
int selectedWifiIdx = 0;
String scannedSSIDs[16];
String scannedSSIDLabels[16];
int scannedSSIDsRSSI[16];
int wifiScanCount = 0;
int wifiSelectIndex = 0;
bool wifiSelectNeedsScan = false;
static int wifiHScrollIndex = -1;
static int wifiHScrollOffset = 0;
static unsigned long wifiHScrollLast = 0;
static unsigned long s_onboardingWifiOkGuardUntilMs = 0;

extern void handleInitialSetupDecision(bool wantsWiFi);
extern bool initialSetupAwaitingWifi;
/*
void pushMenu(MenuLevel newMenu)
{
    // Only push if different from current to avoid duplicates
    if (menuStack.empty() || menuStack.back() != newMenu) {
        menuStack.push_back(newMenu);
    }
}
*/
void pushMenu(MenuLevel newMenu)
{
    if (newMenu == MENU_NONE)
    {
        return;
    }
    if (!menuStack.empty() && menuStack.back() == newMenu)
    {
        return;
    }
    menuStack.push_back(newMenu);
}

void updateMenu() { drawMenu(); }
// Date/time modal working variables
int dtYear, dtMonth, dtDay, dtHour, dtMinute, dtSecond;
int dtTimezoneIndex;
int dtTimezoneMode;
int dtManualOffset;
int dtFmt24;
int dtDateFmt;
int dtNtpPreset;
int dtAutoDst;
int dtHourlyAnnounce;
int dtHourlySoundMode;
int unitTempSel, unitPressSel, unitClockSel, unitWindSel, unitPrecipSel, unitDistanceSel;

const char *mainMenu[] = {"Device", "WiFi", "Display", "Sound", "OW Map", "WF Tempest", "Calibration", "System", "World Time", "Exit Menu"};
const int mainCount = sizeof(mainMenu) / sizeof(mainMenu[0]);

const char *deviceMenu[] = {"WiFi SSID", "WiFi Pass", "Day Format", "Data Source", "Manual Screen", "< Back"};
const int deviceCount = sizeof(deviceMenu) / sizeof(deviceMenu[0]);
const char *displayMenu[] = {"Theme", "Auto Brightness", "Brightness", "Scroll Spd", "Auto Rotate", "Rotate Interval", "Custom Msg", "< Back"};
const int displayCount = sizeof(displayMenu) / sizeof(displayMenu[0]);
const char *soundMenu[] = {"Speaker Tone Volume", "Notification Volume", "Media Player Volume", "Alarm Volume", "< Back"};
const int soundCount = sizeof(soundMenu) / sizeof(soundMenu[0]);
const char *weatherMenu[] = {"Country", "Custom Code", "OWM City", "OWM API Key", "< Back"};
const int weatherCount = sizeof(weatherMenu) / sizeof(weatherMenu[0]);
const char *tempestMenu[] = {"WF Token", "WF Station ID", "< Back"};
const int tempestCount = sizeof(tempestMenu) / sizeof(tempestMenu[0]);
const char *calibMenu[] = {"Temp Offset", "Hum Offset", "Light Gain", "< Back"};
const int calibCount = sizeof(calibMenu) / sizeof(calibMenu[0]);
const char *systemMenu[] = {"MP3 Mode", "Audio Announcements", "Date & Time", "Units", "Device Location", "System Info", "WiFi Signal Test", "SD Diagnostics", "Preview Screens", "Learn Remote", "Clear Learned Remote", "Reset Settings", "Factory Reset (Erase Wi-Fi + Logs)", "Reboot"};
const int systemCount = sizeof(systemMenu) / sizeof(systemMenu[0]);

namespace {
void persistNotificationVolume()
{
    Preferences prefs;
    if (prefs.begin("visionwx", false))
    {
        prefs.putInt("notifVol", constrain(notificationVolume, 0, 100));
        prefs.end();
    }
}

bool adjustNotificationVolume(int delta, const char *uiSound)
{
    const int nextVolume = constrain(notificationVolume + delta, 0, 100);
    if (nextVolume == notificationVolume)
    {
        wxv::announce::playUiSound("nav_error");
        return true;
    }

    notificationVolume = nextVolume;
    wxv::announce::refreshOutputVolume();
    persistNotificationVolume();
    wxv::announce::playUiSound(uiSound);
    return true;
}
} // namespace

bool handleGlobalIRKey(IRCodes::WxKey key)
{
    if (key == IRCodes::WxKey::Unknown)
        return false;

    if (isSdMp3ControlCaptured())
        return false;

    if (key == IRCodes::WxKey::Screen)
    {
        toggleScreenPower();
        return true;
    }
    if (key == IRCodes::WxKey::Theme)
    {
        if (autoThemeSchedule)
        {
            autoThemeSchedule = false;
            saveDisplaySettings();
        }
        toggleTheme(+1);
        reset_Time_and_Date_Display = true;
        requestScrollRebuild();
        return true;
    }
    if (key == IRCodes::WxKey::Previous ||
        key == IRCodes::WxKey::Next ||
        key == IRCodes::WxKey::PlayStop)
    {
        return handleGlobalSdMp3TransportKey(key);
    }
    if (key == IRCodes::WxKey::VolumeUp)
    {
        if (handleGlobalSdMp3VolumeKey(key))
            return true;
        return adjustNotificationVolume(+5, "volume_up");
    }
    if (key == IRCodes::WxKey::VolumeDown)
    {
        if (handleGlobalSdMp3VolumeKey(key))
            return true;
        return adjustNotificationVolume(-5, "volume_down");
    }
    return false;
}

bool handleGlobalIRCode(uint32_t code)
{
    return handleGlobalIRKey(IRCodes::mapLegacyCodeToKey(code));
}

void handleIRKey(IRCodes::WxKey key)
{
    if (key == IRCodes::WxKey::Unknown)
        return;

    if (key == IRCodes::WxKey::Ok && millis() < s_menuOkGuardUntilMs)
        return;

    if (shouldHandleSdMp3Key(key))
    {
        handleSdMp3PlaybackIR(key);
        return;
    }

    if (handleGlobalIRKey(key))
    {
        return;
    }
    if (isScreenOff())
        return;

    const uint32_t legacyCode = IRCodes::legacyCodeForKey(key);
    if (inKeyboardMode)
    {
        handleKeyboardIR(legacyCode);
        return;
    }
    if (sysInfoModal.isActive())
    {
        sysInfoModal.handleIR(legacyCode);
        return;
    }
    if (wifiInfoModal.isActive())
    {
        wifiInfoModal.handleIR(legacyCode);
        return;
    }
    if (dateModal.isActive())
    {
        dateModal.handleIR(legacyCode);
        return;
    }
    if (unitSettingsModal.isActive())
    {
        unitSettingsModal.handleIR(legacyCode);
        return;
    }
    if (mainMenuModal.isActive())
    {
        mainMenuModal.handleIR(legacyCode);
        return;
    }
    if (deviceModal.isActive())
    {
        deviceModal.handleIR(legacyCode);
        return;
    }
    if (dataSourceModal.isActive())
    {
        dataSourceModal.handleIR(legacyCode);
        return;
    }
    if (displayModal.isActive())
    {
        displayModal.handleIR(legacyCode);
        return;
    }
    if (mqttModal.isActive())
    {
        mqttModal.handleIR(legacyCode);
        return;
    }
    if (weatherModal.isActive())
    {
        weatherModal.handleIR(legacyCode);
        return;
    }
    if (tempestModal.isActive())
    {
        tempestModal.handleIR(legacyCode);
        return;
    }
    if (calibrationModal.isActive())
    {
        calibrationModal.handleIR(legacyCode);
        return;
    }
    if (systemModal.isActive())
    {
        systemModal.handleIR(legacyCode);
        return;
    }
    if (audioAnnouncementsModal.isActive())
    {
        audioAnnouncementsModal.handleIR(legacyCode);
        return;
    }
    if (locationModal.isActive())
    {
        locationModal.handleIR(legacyCode);
        return;
    }
    if (worldTimeModal.isActive())
    {
        worldTimeModal.handleIR(legacyCode);
        return;
    }
    if (manageTzModal.isActive())
    {
        manageTzModal.handleIR(legacyCode);
        return;
    }
    if (addWorldCityModal.isActive())
    {
        addWorldCityModal.handleIR(legacyCode);
        return;
    }
    if (customWorldCityModal.isActive())
    {
        customWorldCityModal.handleIR(legacyCode);
        return;
    }

    // WiFi select (not modal, custom menu)
    if (currentMenuLevel == MENU_WIFI_SELECT)
    {
        if (wifiScanCount == 0)
        {
            wifiSelectReturnToSettings = false;
            currentMenuLevel = MENU_DEVICE;
            drawMenu();
            return;
        }
        if (key == IRCodes::WxKey::Up)
        {
            handleUp();
            playMenuUiSound("up");
        }
        else if (key == IRCodes::WxKey::Down)
        {
            handleDown();
            playMenuUiSound("down");
        }
        else if (key == IRCodes::WxKey::Ok)
        {
            if (initialSetupAwaitingWifi && millis() < s_onboardingWifiOkGuardUntilMs)
            {
                // Ignore the carried-over OK press from onboarding "Yes".
                return;
            }
            if (wifiSelectIndex == wifiScanCount - 1)
            { // <Back>
                wifiSelecting = false;
                if (initialSetupAwaitingWifi)
                {
                    menuActive = false;
                    currentMenuLevel = MENU_NONE;
                    menuScroll = 0;
                    handleInitialSetupDecision(false);
                    playMenuUiSound("back");
                    return;
                }
                bool returnToWifiSettings = wifiSelectReturnToSettings;
                wifiSelectReturnToSettings = false;
                if (returnToWifiSettings)
                {
                    currentMenuLevel = MENU_NONE;
                    menuActive = true;
                    menuScroll = 0;
                    showWiFiSettingsModal();
                }
                else
                {
                    currentMenuLevel = MENU_MAIN; // Return to MAIN menu instead of DEVICE menu
                    menuActive = true;
                    currentMenuIndex = 0;
                    menuScroll = 0;
                    showMainMenuModal(); // Show main menu modal
                }
                playMenuUiSound("back");
                return;
            }
            if (scannedSSIDs[wifiSelectIndex] == "(No networks)")
            {
                playMenuUiSound("nav_error");
                return;
            }
            wifiSSID = scannedSSIDs[wifiSelectIndex];
            Serial.printf("Selected SSID: %s\n", wifiSSID.c_str());
            currentMenuLevel = MENU_DEVICE;
            currentMenuIndex = 1;
            menuScroll = 0;
            drawMenu();
            startKeyboardEntry(wifiPass.c_str(), [](const char *result)
                               {
                if (result && *result) {
                    wifiPass = String(result);
                    saveDeviceSettings();
                    wifiMarkManualConnect();
                    connectToWiFi();
                    wifiSelectReturnToSettings = false;
                } else {
                    wifiSelecting = false;
                    if (wifiSelectReturnToSettings) {
                        wifiSelectReturnToSettings = false;
                        currentMenuLevel = MENU_NONE;
                        menuActive = true;
                        menuScroll = 0;
                        showWiFiSettingsModal();
                        return;
                    }
                }
                drawMenu(); },"Enter Pwd:");
            playMenuUiSound("select");
            return;
        }
        else if (key == IRCodes::WxKey::Cancel || key == IRCodes::WxKey::Menu)
        {
            bool onboardingCancel = initialSetupAwaitingWifi;
            wifiSelecting = false;
            bool returnToWifiSettings = wifiSelectReturnToSettings;
            wifiSelectReturnToSettings = false;
            if (onboardingCancel)
            {
                menuActive = false;
                currentMenuLevel = MENU_NONE;
                menuScroll = 0;
                handleInitialSetupDecision(false);
            }
            else
            {
                if (returnToWifiSettings)
                {
                    currentMenuLevel = MENU_NONE;
                    menuActive = true;
                    menuScroll = 0;
                    showWiFiSettingsModal();
                }
                else
                {
                    currentMenuLevel = MENU_MAIN; // Return to MAIN menu here as well
                    menuActive = true;
                    currentMenuIndex = 0;
                    menuScroll = 0;
                    showMainMenuModal(); // Show main menu modal on cancel
                }
            }
            playMenuUiSound("back");
        }
        return;
    }

    static unsigned long lastMenuToggle = 0;
    if (!menuActive)
    {
        if (key == IRCodes::WxKey::Left)
        {
            handleScreenSwitch(-1);
            return;
        }
        if (key == IRCodes::WxKey::Right)
        {
            handleScreenSwitch(+1);
            return;
        }
        if (key == IRCodes::WxKey::Cancel || key == IRCodes::WxKey::Menu || key == IRCodes::WxKey::Ok)
        {
            if (millis() - lastMenuToggle < 500)
                return;
            menuActive = true;
            currentMenuLevel = MENU_MAIN;
            currentMenuIndex = 0;
            menuScroll = 0;
            showMainMenuModal();
            playMenuUiSound("select");
            lastMenuToggle = millis();
            return;
        }
        return;
    }

    switch (key)
    {
    case IRCodes::WxKey::Cancel:
    case IRCodes::WxKey::Menu:
        exitToHomeScreen();
        playMenuUiSound("back");
        lastMenuToggle = millis();
        break;
    case IRCodes::WxKey::Up:
        handleUp();
        playMenuUiSound("up");
        break;
    case IRCodes::WxKey::Down:
        handleDown();
        playMenuUiSound("down");
        break;
    case IRCodes::WxKey::Right:
        handleRight();
        playMenuUiSound("right");
        break;
    case IRCodes::WxKey::Left:
        handleLeft();
        playMenuUiSound("left");
        break;
    case IRCodes::WxKey::Ok:
        handleSelect();
        if (s_suppressNextMenuOkTone)
        {
            s_suppressNextMenuOkTone = false;
        }
        else
        {
            playMenuUiSound("select");
        }
        break;
    default:
        Serial.printf("Unknown key: %s\n", IRCodes::keyName(key));
        playMenuUiSound("nav_error");
        delay(100);
        playMenuUiSound("nav_error");
        break;
    }
}

void handleIR(uint32_t code)
{
    handleIRKey(IRCodes::mapLegacyCodeToKey(code));
}

// --- Modal-based Menu Functions --- //

void showInitialSetupPrompt()
{
    menuStack.clear();
    menuStack.push_back(MENU_INITIAL_SETUP);
    menuActive = true;
    currentMenuLevel = MENU_INITIAL_SETUP;

    // Add a leading spacer line so the question sits closer to vertical center.
    String lines[] = {"", "Setup Wifi?"};
    InfoFieldType types[] = {InfoLabel, InfoLabel};
    setupPromptModal.setLines(lines, types, 2);

    String buttons[] = {"Yes", "No"};
    setupPromptModal.setButtons(buttons, 2);

    setupPromptModal.setCallback([](bool accepted, int btnIdx)
                                 {
        setupPromptModal.hide();
        menuStack.clear();
        if (btnIdx != 0)
        {
            handleInitialSetupDecision(false);
            return;
        }
        // Prevent the same OK press from auto-selecting SSID #1 in WiFi list.
        s_onboardingWifiOkGuardUntilMs = millis() + 1000UL;
        handleInitialSetupDecision(true);
    });

    setupPromptModal.show();
    // Setup prompt must only navigate between Yes/No buttons.
    setupPromptModal.inButtonBar = true;
    setupPromptModal.btnSel = 0;
    setupPromptModal.redraw();
}

void showMainMenuModal()
{
    // Main menu is always the root, so clear the menu stack here
    menuStack.clear();
    currentMenuLevel = MENU_MAIN;
    menuActive = true;

    String items[] = {
        "Device", "WiFi", "Display", "Sound", "World Time", "Alarm",
        "MQTT", "Alerts", "OW Map", "WF Tempest", "Calibration", "System", "Exit Menu"};
    InfoFieldType types[] = {
        InfoLabel, InfoLabel, InfoLabel, InfoLabel, InfoLabel,
        InfoLabel, InfoLabel, InfoLabel, InfoLabel, InfoLabel, InfoLabel, InfoLabel, InfoLabel};
    mainMenuModal.setLines(items, types, 13);
    mainMenuModal.setShowForwardArrow(true);

    mainMenuModal.setCallback([](bool accepted, int btnIdx)
                              {
    if (!accepted) {
        // Root-menu close is handled by InfoModal's standard close path.
        return;
    }
    int selected = mainMenuModal.getSelIndex();
    Serial.printf("[MainMenu] selected=%d\n", selected);
        switch (selected) {
            case 0: showDeviceSettingsModal(); return;
            case 1: showWiFiSettingsModal(); return;
            case 2: showDisplaySettingsModal(); return;
            case 3: showSoundModal(); return;
            case 4: showWorldTimeModal(); return;
            case 5: showAlarmSettingsModal(); return;
            case 6: showMqttSettingsModal(); return;
            case 7: showNoaaSettingsModal(); return;
            case 8: showWeatherSettingsModal(); return;
            case 9: showWfTempestModal(); return;
            case 10: showCalibrationModal(); return;
            case 11: showSystemModal(); return;
            case 12: // Exit Menu
                mainMenuModal.hide(); // Explicitly hide for "Exit Menu" selection
                exitToHomeScreen();
                return;
        default:
            Serial.println("?????? Invalid main menu selection");
            return;
    } });

    mainMenuModal.show();
}


// --- Helper functions (WiFi scan, drawMenu, drawWiFiMenu, etc.) ---

static int performWiFiScan(uint8_t attempts = 3)
{
    // Keep the setup AP alive while enabling the station radio used for scans.
    // Calling WIFI_STA here used to tear down the AP and could also collide with
    // an asynchronous scan started by the web UI.
    const wifi_mode_t mode = WiFi.getMode();
    if (mode == WIFI_AP || mode == WIFI_AP_STA)
        WiFi.mode(WIFI_AP_STA);
    else
        WiFi.mode(WIFI_STA);
    WiFi.setSleep(false); // keep radio awake for scanning

    if (WiFi.status() != WL_CONNECTED)
    {
        WiFi.disconnect(false, false); // stop any stale connection attempts
    }

    int networks = -1;
    for (uint8_t tryIdx = 0; tryIdx < attempts; ++tryIdx)
    {
        // A web request may already have started an asynchronous scan. Reuse
        // that scan instead of deleting/restarting it and treating RUNNING as
        // an empty result.
        int pending = WiFi.scanComplete();
        if (pending == WIFI_SCAN_RUNNING)
        {
            const unsigned long waitStarted = millis();
            do
            {
                delay(50);
                pending = WiFi.scanComplete();
            } while (pending == WIFI_SCAN_RUNNING && millis() - waitStarted < 12000UL);

            if (pending >= 0)
            {
                networks = pending;
                break;
            }
        }

        WiFi.scanDelete(); // clear completed/failed results before a fresh scan
        delay(120);        // brief pause to let the radio settle
        networks = WiFi.scanNetworks(false, true); // blocking scan, include hidden
        if (networks > 0)
            break;
        Serial.println("[WiFi] No networks found, retrying...");
        delay(200);
    }

    if (networks < 0)
        networks = 0;

    return networks;
}

int scanWiFiNetworks()
{
    wifiScanCount = 0;
    wifiSelecting = true;

    Serial.println("[WiFi] Scanning networks...");
    int found = performWiFiScan();

    int actualNetworks = 0;
    int uniqueCount = 0;
    const int maxEntries = (int)(sizeof(scannedSSIDs) / sizeof(scannedSSIDs[0])) - 1; // reserve for "< Back>"

    if (found > 0)
    {
        for (int i = 0; i < found; ++i)
        {
            String ssid = WiFi.SSID(i);
            ssid.trim();
            if (ssid.isEmpty())
                continue;

            int rssi = WiFi.RSSI(i);
            int existing = -1;
            for (int j = 0; j < uniqueCount; ++j)
            {
                if (scannedSSIDs[j] == ssid)
                {
                    existing = j;
                    break;
                }
            }

            if (existing >= 0)
            {
                if (rssi > scannedSSIDsRSSI[existing])
                {
                    scannedSSIDsRSSI[existing] = rssi;
                }
                continue;
            }

            if (uniqueCount >= maxEntries)
                continue;

            scannedSSIDs[uniqueCount] = ssid;
            scannedSSIDsRSSI[uniqueCount] = rssi;
            ++uniqueCount;
        }
    }

    // Sort strongest to weakest
    for (int i = 0; i < uniqueCount - 1; ++i)
    {
        for (int j = i + 1; j < uniqueCount; ++j)
        {
            if (scannedSSIDsRSSI[j] > scannedSSIDsRSSI[i])
            {
                int rssiTmp = scannedSSIDsRSSI[i];
                scannedSSIDsRSSI[i] = scannedSSIDsRSSI[j];
                scannedSSIDsRSSI[j] = rssiTmp;
                String ssidTmp = scannedSSIDs[i];
                scannedSSIDs[i] = scannedSSIDs[j];
                scannedSSIDs[j] = ssidTmp;
            }
        }
    }

    int j = 0;
    if (uniqueCount > 0)
    {
        for (int i = 0; i < uniqueCount && j < maxEntries; ++i)
        {
            scannedSSIDLabels[j] = scannedSSIDs[i] + " (" + String(scannedSSIDsRSSI[i]) + " dBm)";
            ++j;
            actualNetworks++;
        }
    }

    if (actualNetworks == 0)
    {
        scannedSSIDs[j++] = "(No networks)";
        scannedSSIDLabels[j - 1] = scannedSSIDs[j - 1];
    }
    scannedSSIDs[j++] = "< Back>";
    scannedSSIDLabels[j - 1] = scannedSSIDs[j - 1];

    wifiScanCount = j;
    wifiSelectIndex = (actualNetworks > 0) ? 0 : (wifiScanCount > 1 ? 1 : 0);
    wifiMenuScroll = 0;
    wifiSelectNeedsScan = false;

    Serial.printf("[scanWiFiNetworks] Found %d networks (+Back)\n", actualNetworks);

    WiFi.scanDelete(); // free scan results now that we've copied what we need
    return actualNetworks;
}


void drawMenu()
{
    // If keyboard mode, let keyboard handle drawing!
    if (inKeyboardMode)
    {
        drawKeyboard();
        return;
    }
    if (currentMenuLevel == MENU_MAIN)
        return;
    if (currentMenuLevel == MENU_WIFI_SELECT)
    {
        drawWiFiMenu();
        return;
    }
    // You can remove any further legacy drawing.
}

void handleUp()
{
    lastMenuActivity = millis();
    scrollOffset = 0;
    if (currentMenuLevel == MENU_WIFI_SELECT)
    {
        if (wifiScanCount > 0)
        {
            if (wifiSelectIndex > 0)
            {
                wifiSelectIndex--;
                if (wifiSelectIndex < wifiMenuScroll)
                    wifiMenuScroll = wifiSelectIndex;
            }
            if (wifiMenuScroll < 0)
                wifiMenuScroll = 0;
            int maxScroll = max(0, wifiScanCount - wifiVisibleLines);
            if (wifiMenuScroll > maxScroll)
                wifiMenuScroll = maxScroll;
        }
        drawWiFiMenu();
        return;
    }
}

void handleDown()
{
    lastMenuActivity = millis();
    scrollOffset = 0;
    if (currentMenuLevel == MENU_WIFI_SELECT)
    {
        if (wifiScanCount > 0)
        {
            if (wifiSelectIndex < wifiScanCount - 1)
            {
                wifiSelectIndex++;
                if (wifiSelectIndex >= wifiMenuScroll + wifiVisibleLines)
                    wifiMenuScroll = wifiSelectIndex - wifiVisibleLines + 1;
            }
            int maxScroll = max(0, wifiScanCount - wifiVisibleLines);
            if (wifiMenuScroll > maxScroll)
                wifiMenuScroll = maxScroll;
            if (wifiMenuScroll < 0)
                wifiMenuScroll = 0;
        }
        drawWiFiMenu();
        return;
    }
}

void handleLeft()
{
    lastMenuActivity = millis();
    if (currentMenuLevel == MENU_WIFI_SELECT)
        return;
}

void handleRight()
{
    lastMenuActivity = millis();
    if (currentMenuLevel == MENU_WIFI_SELECT)
        return;
}

void handleSelect()
{
    lastMenuActivity = millis();
    // If no menu is active, open the main menu on Select
    if (currentMenuLevel == MENU_NONE)
    {
        showMainMenuModal();
        return;
    }
    int count = (currentMenuLevel == MENU_MAIN)           ? mainCount
               : (currentMenuLevel == MENU_DEVICE)        ? deviceCount
               : (currentMenuLevel == MENU_DISPLAY)       ? displayCount
               : (currentMenuLevel == MENU_SOUND)         ? soundCount
               : (currentMenuLevel == MENU_WEATHER)       ? weatherCount
               : (currentMenuLevel == MENU_TEMPEST)       ? tempestCount
               : (currentMenuLevel == MENU_CALIBRATION)   ? calibCount
                                                         : systemCount;
    if (currentMenuIndex < 0)
        currentMenuIndex = 0;
    if (currentMenuIndex >= count)
        currentMenuIndex = count - 1;
    if (inKeyboardMode)
        return;

    if (currentMenuLevel == MENU_MAIN)
    {
        showMainMenuModal();
        return;
    }
    else if (currentMenuLevel == MENU_DISPLAY)
    {
        showDisplaySettingsModal();
        return;
    }
    else if (currentMenuLevel == MENU_WEATHER)
    {
        showWeatherSettingsModal();
        return;
    }
    else if (currentMenuLevel == MENU_TEMPEST)
    {
        showWfTempestModal();
        return;
    }
    else if (currentMenuLevel == MENU_CALIBRATION)
    {
        showCalibrationModal();
        return;
    }
    else if (currentMenuLevel == MENU_SOUND)
    {
        showSoundModal();
        return;
    }
    else if (currentMenuLevel == MENU_SYSTEM)
    {
        showSystemModal();
        return;
    }

    if (!menuActive)
        return;
    if (currentMenuLevel == MENU_WIFI_SELECT)
    {
        drawWiFiMenu();
    }
    else
    {
        drawMenu();
    }
}

void drawWiFiMenu()
{
    dma_display->fillScreen(dma_display->color565(0, 0, 0));
    dma_display->setFont(&Font5x7Uts);

    // Get actual screen width dynamically
    int screenW = dma_display->width();

    // --- Draw header background bar ---
    uint16_t headerBg = ui_theme::wifiHeaderBg();
    uint16_t headerFg = ui_theme::wifiHeaderFg();
    dma_display->fillRect(0, 0, screenW, 8, headerBg);
    dma_display->setTextColor(headerFg);
    dma_display->setCursor(1, 0);
    dma_display->print("WIFI LIST");

    // --- Handle no networks ---
    if (wifiScanCount == 0)
    {
        dma_display->setTextColor(ui_theme::wifiErrorText());
        dma_display->setCursor(0, 10);
        dma_display->print("NO NET");
        return;
    }

    // --- Scroll bounds ---
    int maxScroll = max(0, wifiScanCount - wifiVisibleLines);
    wifiMenuScroll = constrain(wifiMenuScroll, 0, maxScroll);

    const int labelHeight = 8;
    const int listStartY = labelHeight + 1;
    const int wifiLineHeight = 8;

    // --- List scanned SSIDs ---
    for (int i = 0; i < wifiVisibleLines; ++i)
    {
        int idx = wifiMenuScroll + i;
        if (idx >= wifiScanCount) break;

        bool selected = (idx == wifiSelectIndex);
        uint16_t color = selected ? ui_theme::wifiTextSelected() : ui_theme::wifiTextNormal();
        dma_display->setTextColor(color);
        int cursorX = 0;
        if (selected)
        {
            if (wifiHScrollIndex != idx)
            {
                wifiHScrollIndex = idx;
                wifiHScrollOffset = 0;
                wifiHScrollLast = millis();
            }
            int textW = getTextWidth(scannedSSIDLabels[idx].c_str());
            if (textW > screenW)
            {
                unsigned long now = millis();
                if (now - wifiHScrollLast > (unsigned long)scrollSpeed)
                {
                    wifiHScrollLast = now;
                    wifiHScrollOffset++;
                    if (wifiHScrollOffset > (textW + 8))
                        wifiHScrollOffset = -screenW;
                }
                cursorX = -wifiHScrollOffset;
            }
            else
            {
                wifiHScrollOffset = 0;
            }
        }
        dma_display->setCursor(cursorX, listStartY + wifiLineHeight * i);
        dma_display->print(scannedSSIDLabels[idx]);
    }
}


void onWiFiConnectFailed()
{
    scanWiFiNetworks();
    wifiSelectIndex = 0;
    wifiMenuScroll = 0;
    currentMenuLevel = MENU_WIFI_SELECT;
    menuActive = true;
    drawMenu();
}


void handleScreenSwitch(int dir)
{
    int next = (int)currentScreen + dir;
    if (next < 0)
        next = SCREEN_COUNT - 1;
    if (next >= SCREEN_COUNT)
        next = 0;
    currentScreen = (ScreenMode)next;
    if (currentScreen == ScreenMode::SCREEN_OWM)
    {
        dma_display->clearScreen();
        delay(50);
    }
    playMenuUiSound(dir < 0 ? "left" : "right");
}


void exitToHomeScreen()
{
    menuStack.clear();
    menuActive = false;
    currentScreen = SCREEN_CLOCK;
    dma_display->fillScreen(0);
    drawClockScreen();
    reset_Time_and_Date_Display = false;
}

void suppressNextMenuOkTone()
{
    s_suppressNextMenuOkTone = true;
}

void guardNextMenuOk(unsigned long durationMs)
{
    s_menuOkGuardUntilMs = millis() + durationMs;
}


void showWiFiSettingsModal()
{
    if (currentMenuLevel != MENU_NONE)
        pushMenu(currentMenuLevel);

    currentMenuLevel = MENU_MAIN;
    menuActive = true;

    // Build dynamic labels
    String ssidLabel = "WiFi SSID: ";
    ssidLabel += wifiSSID.length() ? wifiSSID : "(not set)";
    String passLabel = wifiPass.isEmpty() ? "Enter Password" : "Change Password";

    String labels[] = {ssidLabel, passLabel, "Connect Now"};
    InfoFieldType types[] = {InfoButton, InfoButton, InfoButton};

    wifiSettingsModal.setLines(labels, types, 3);
    wifiSettingsModal.setValueRefs(nullptr, 0, nullptr, 0, nullptr, nullptr, nullptr, 0, nullptr);
    wifiSettingsModal.setShowForwardArrow(true);

    wifiSettingsModal.setCallback([](bool accepted, int) {
        int sel = wifiSettingsModal.getSelIndex();
        if (!accepted) {
            wifiSettingsModal.hide();
            showMainMenuModal();
            return;
        }

        switch (sel)
        {
            // ====== WiFi SSID ======
            case 0:
            {
                wifiSettingsModal.hide();

                // Visual feedback while scanning
                wxv::notify::showNotification(wxv::notify::NotifyId::WifiScan, dma_display->color565(0, 255, 255));

                int found = scanWiFiNetworks();
                Serial.printf("[WiFiSettings] Scan complete: %d networks\n", found);

                if (found > 0)
                {
                    // Go to WiFi select screen
                    wifiSelecting = true;
                    currentMenuLevel = MENU_WIFI_SELECT;
                    menuActive = true;
                    menuScroll = 0;
                    wifiSelectReturnToSettings = true;
                    drawWiFiMenu();
                }
                else
                {
                    wifiSelecting = false;
                    wifiScanCount = 0;
                    wifiSelectIndex = 0;
                    wifiMenuScroll = 0;

                    // Show "No networks found" briefly
                    wxv::notify::showNotification(wxv::notify::NotifyId::WifiNoNet,
                                                  dma_display->color565(255, 100, 100),
                                                  dma_display->color565(200, 200, 200),
                                                  "TRY AGAIN");
                    delay(1500);
                    showWiFiSettingsModal();
                }
                return;
            }

            // ====== Password ======
            case 1:
            {
                wifiSettingsModal.hide();
                startKeyboardEntry(
                    "",
                    [](const char *result)
                    {
                        if (result && *result)
                        {
                            wifiPass = String(result);
                            saveDeviceSettings();
                        }
                        showWiFiSettingsModal();
                    },
                    "WiFi Password");
                return;
            }

            // ====== Connect Now ======
            case 2:
            {
                saveDeviceSettings();
                wxv::notify::showNotification(wxv::notify::NotifyId::WifiConnecting,
                                              dma_display->color565(255, 255, 0),
                                              dma_display->color565(0, 200, 255));
                wifiMarkManualConnect();
                connectToWiFi();
                return;
            }
        }

        wifiSettingsModal.hide();
        showMainMenuModal();
    });

    wifiSettingsModal.show();
}

