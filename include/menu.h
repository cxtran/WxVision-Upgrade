#pragma once
#include <Arduino.h>
#include <vector>
#include "InfoModal.h"
#include "sensors.h"
#include "settings.h"
#include "psram_utils.h"

// --- Menu Core Functions ---
void handleIRKey(IRCodes::WxKey key);
void handleIR(uint32_t code);
bool handleGlobalIRKey(IRCodes::WxKey key);
bool handleGlobalIRCode(uint32_t code);
void connectToWiFi();
void drawWiFiMenu();
void onWiFiConnectFailed();
void updateMenu();
void drawMenu();
void handleUp();
void handleDown();
void handleSelect();
void handleLeft();
void handleRight();

// --- Feature handlers for new System Menu items ---
void showSystemInfoScreen();
void showSdDiagnosticsScreen();
bool isSdMp3PlaybackRunning();
bool isSdMp3ScreenVisible();
bool isSdMp3ControlCaptured();
bool handleGlobalSdMp3TransportKey(IRCodes::WxKey key);
bool handleGlobalSdMp3VolumeKey(IRCodes::WxKey key);
bool isGlobalSdMp3VolumeOverlayVisible();
void drawGlobalSdMp3VolumeOverlay();
bool shouldHandleSdMp3Key(IRCodes::WxKey key);
void prepareSdMp3NavigationEntry();
void tickSdMp3Playback();
void handleSdMp3PlaybackIR(IRCodes::WxKey key);
void showDateTimeModal();
void showWiFiSignalTest();
void showMainMenuModal();
void showDeviceSettingsModal();
void showDataSourceSelectionModal();
void showDisplaySettingsModal();
void showAlarmSettingsModal();
void showMqttSettingsModal();
void showNoaaSettingsModal();
void requestNoaaSettingsModalRefresh(const char *preferredLine = nullptr);
void showDeviceLocationModal();
void showWeatherSettingsModal();
void showWfTempestModal();
void showCalibrationModal();
void showSoundModal();
void showSystemModal();
void showAudioAnnouncementsModal();
void showScenePreviewModal();
void showUnitSettingsModal();
void showWorldTimeModal();
void showInitialSetupPrompt();
void showWiFiSettingsModal();
bool isWeatherScenePreviewActive();
void handleWeatherScenePreviewIR(IRCodes::WxKey key);

int scanWiFiNetworks();
void handleScreenSwitch(int dir);

void exitToHomeScreen();
void suppressNextMenuOkTone();
void guardNextMenuOk(unsigned long durationMs = 250UL);

// --- WiFi/Network Globals ---
extern std::vector<String, wxv::memory::PsramAllocator<String>> foundSSIDs;
extern int selectedWifiIdx;
extern bool wifiSelecting;
extern int wifiScanCount;
extern String scannedSSIDs[16];
extern int wifiSelectIndex;
extern int wifiMenuScroll;


// --- Menu Identifiers (Modal Mode) ---
enum MenuLevel {
    MENU_NONE = -1, // Modal or inactive menu
    MENU_MAIN,
    MENU_DEVICE,
    MENU_WIFISETTINGS,
    MENU_DISPLAY,
    MENU_ALARM,
    MENU_MQTT,
    MENU_NOAA,
    MENU_WEATHER,
    MENU_TEMPEST,
    MENU_CALIBRATION,
    MENU_SOUND,
    MENU_SYSTEM,
    MENU_AUDIO_ANNOUNCE,
    MENU_WORLDTIME,
    MENU_SCENE_PREVIEW,
    MENU_INITIAL_SETUP,
    MENU_SYSINFO,
    MENU_SYSDATETIME,
    MENU_SYSUNITS,
    MENU_SYSWIFI,
    MENU_SYSLOCATION,
    MENU_WIFI_SELECT = 99
};
using MenuStack = std::vector<MenuLevel, wxv::memory::PsramAllocator<MenuLevel>>;
using StringList = std::vector<String, wxv::memory::PsramAllocator<String>>;
extern MenuStack menuStack;
void pushMenu(MenuLevel newMenu);
// --- Menu State ---
extern MenuLevel currentMenuLevel;
extern int currentMenuIndex;
extern int menuScroll;
extern bool menuActive;
extern unsigned long lastMenuActivity;

// --- Core App Logic Externs ---
extern void saveDeviceSettings();
extern void saveDisplaySettings();
extern void saveWeatherSettings();
extern void saveCalibrationSettings();
extern void saveDateTimeSettings();
extern void displayClock();
extern void displayDate();
extern void displayWeatherData();

extern bool reset_Time_and_Date_Display;

// --- Weather/Device/Display/Calibration/OWM ---
extern String wifiSSID;
extern String wifiPass;
extern String owmCity;
extern String owmApiKey;
extern String wfToken;
extern String wfStationId;
//extern int units;
extern int dayFormat;
extern int dataSource;
extern int autoRotate;
extern int autoRotateInterval;
extern int manualScreen;
extern int theme;
extern int brightness;
extern int scrollSpeed;
extern int verticalScrollSpeed;
extern int scrollLevel;
extern int verticalScrollLevel;
extern String customMsg;
extern String deviceHostname;
extern float tempOffset;
extern int humOffset;
extern int lightGain;

extern int owmCountryIndex;
extern String owmCountryCustom;

// --- System/Modal Navigation ---
extern void quickRestore();
extern void resetPowerUsage();
extern void factoryReset();

// --- Modal Instances ---
extern InfoModal sysInfoModal;
extern InfoModal wifiInfoModal;
extern InfoModal dateModal;
extern InfoModal mainMenuModal;
extern InfoModal deviceModal;
extern InfoModal dataSourceModal;
extern InfoModal displayModal;
extern InfoModal soundModal;
extern InfoModal weatherModal;
extern InfoModal tempestModal;
extern InfoModal calibrationModal;
extern InfoModal systemModal;
extern InfoModal audioAnnouncementsModal;
extern InfoModal scenePreviewModal;
extern InfoModal setupPromptModal;
extern InfoModal wifiSettingsModal;
extern InfoModal unitSettingsModal;
extern InfoModal alarmModal;
extern InfoModal mqttModal;
extern InfoModal noaaModal;
extern InfoModal locationModal;
extern InfoModal worldTimeModal;
extern InfoModal manageTzModal;
extern InfoModal addWorldCityModal;
extern InfoModal customWorldCityModal;

extern int alarmSlotSelection;
extern int alarmSlotShown;

// --- Helper for modal "reopen after delay" ---
extern void (*pendingModalFn)();
extern unsigned long pendingModalTime;

// Display modal state helpers
extern bool preserveDisplayModeTemp;
extern int cachedDisplayModeTemp;
extern int autoThemeModeTemp;
extern bool preserveLocationModeTemp;
extern int cachedLocationModeTemp;
extern char cachedLocationCountry[24];
extern char cachedLocationCity[40];
extern char cachedLocationPostal[20];
extern char cachedLocationLat[16];
extern char cachedLocationLon[16];
extern int cachedLocationElevationTempM;


extern int scrollOffset;

