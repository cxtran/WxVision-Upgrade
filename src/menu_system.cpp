#include <Arduino.h>
#include <WiFi.h>
#include <SPIFFS.h>
#include <SD.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <algorithm>
#include <memory>
#include <vector>

#include "menu.h"
#include "display.h"
#include "settings.h"
#include "system.h"
#include "sensors.h"
#include "cloud_manager.h"
#include "device_identity.h"
#include "audio_announcer.h"
#include "input_manager.h"
#include "mp3_player.h"
#include "psram_utils.h"
#include "sd_card.h"
#include "screen_manager.h"
#include "display_seven_segment.h"

void closeSdMp3PlaybackUi(bool reopenList);

namespace
{
constexpr size_t kSdMp3MenuFileLimit = 64;
constexpr size_t kSdMp3PlaylistFileLimit = 512;
struct SdMp3BrowserEntry
{
    char path[wxv::audio::kSdMp3PathMaxLen];
    char label[wxv::audio::kSdMp3PathMaxLen];
    bool isDir;
    bool playable;
};
struct SdMp3DurationCacheEntry
{
    String path;
    uint32_t fileSize = 0;
    uint32_t durationMs = 0;
};
using SdMp3BrowserEntryBuffer = SdMp3BrowserEntry[kSdMp3MenuFileLimit];
using SdMp3DurationList = std::vector<uint32_t, wxv::memory::PsramAllocator<uint32_t>>;
using SdMp3DurationCache = std::vector<SdMp3DurationCacheEntry, wxv::memory::PsramAllocator<SdMp3DurationCacheEntry>>;
struct SdMp3BrowserCacheEntry
{
    String path;
    size_t count = 0;
    unsigned long lastUsedMs = 0;
    std::unique_ptr<SdMp3BrowserEntryBuffer, decltype(&wxv::memory::freeCaps)> rows{nullptr, &wxv::memory::freeCaps};
};
struct SdMp3BrowserViewState
{
    String path;
    size_t selectedIndex = 0;
    size_t page = 0;
    uint8_t focus = 0;
    unsigned long lastUsedMs = 0;
};
std::unique_ptr<SdMp3BrowserEntryBuffer, decltype(&wxv::memory::freeCaps)> g_sdMp3BrowserEntries{nullptr, &wxv::memory::freeCaps};
std::vector<SdMp3BrowserCacheEntry> g_sdMp3BrowserCache;
std::vector<SdMp3BrowserViewState> g_sdMp3BrowserViewCache;
Mp3PathList g_sdMp3PlaylistPaths;
SdMp3DurationList g_sdMp3PlaylistDurationsMs;
SdMp3DurationCache g_sdMp3DurationCache;
String g_selectedSdMp3Path;
String g_sdMp3BrowserRootPath;
String g_sdMp3BrowserPath;
size_t g_sdMp3Page = 0;
size_t g_currentSdMp3Index = 0;
size_t g_sdMp3BrowserCount = 0;
size_t g_sdMp3PlaylistIndex = 0;
bool g_sdMp3ListLoaded = false;
bool g_sdMp3PlaybackUiActive = false;
bool g_sdMp3VolumeDirty = false;
unsigned long g_sdMp3VolumeDisplayUntilMs = 0;
int g_sdMp3DisplayedVolumePercent = -1;
enum class SdMp3OverlayMode
{
    None,
    Volume,
    Action,
};
SdMp3OverlayMode g_sdMp3OverlayMode = SdMp3OverlayMode::None;
char g_sdMp3OverlayAction[12] = "";
unsigned long g_sdMp3LastRenderMs = 0;
unsigned long g_sdMp3PlayerLastInteractionMs = 0;
unsigned long g_sdMp3LastTitleScrollMs = 0;
int g_sdMp3TitleScroll = 0;
String g_sdMp3ProgressTrackPath;
unsigned long g_sdMp3ProgressReadySinceMs = 0;
unsigned long g_sdMp3LastBrowserScrollMs = 0;
int g_sdMp3BrowserScroll = 0;
String g_sdMp3BrowserScrollKey;
unsigned long g_sdMp3LastLoadingScrollMs = 0;
int g_sdMp3LoadingScroll = 0;
int g_sdMp3ButtonScroll = 0;
constexpr size_t kSdMp3BrowserVisibleRows = 3;
constexpr int kSdMp3BrowserRowHeight = 8;
enum class SdMp3View
{
    Browser,
    Player,
};
SdMp3View g_sdMp3View = SdMp3View::Browser;
ScreenMode g_sdMp3ReturnScreen = SCREEN_CLOCK;
bool g_sdMp3BrowserButtonsActive = false;
bool g_sdMp3PlayerButtonsActive = false;
int g_sdMp3ButtonSel = -1;
bool g_sdMp3FolderPlaybackMode = false;
bool g_sdMp3PlayerStaticDrawn = false;
bool g_sdMp3PlayerCompactActive = false;
bool g_sdMp3PlayerCompactTarget = false;
bool g_sdMp3PlayerCompactAnimating = false;
unsigned long g_sdMp3PlayerCompactAnimStartMs = 0;
uint16_t g_sdMp3PlayerCompactAnimFromPermille = 0;
uint16_t g_sdMp3PlayerCompactAnimToPermille = 0;
bool g_sdMp3CompactInfoRowDrawn = false;
int g_sdMp3CompactInfoRowLastY = -1;
uint32_t g_sdMp3CompactInfoRowLastStamp = 0;
bool g_sdMp3BrowserLoadingActive = false;
unsigned long g_sdMp3BrowserLoadStartMs = 0;
unsigned long g_sdMp3BrowserLoadLastDrawMs = 0;
String g_sdMp3BrowserLoadingPath;
size_t g_sdMp3BrowserLoadingItems = 0;
enum class SdMp3PlayerUiPhase
{
    Idle,
    Loading,
    Ready,
    Interrupted,
};
SdMp3PlayerUiPhase g_sdMp3PlayerUiPhase = SdMp3PlayerUiPhase::Idle;
String g_sdMp3PlayerUiTrackPath;
uint8_t g_sdMp3PlayerUiStableFrames = 0;
uint32_t g_sdMp3PlayerUiElapsedMs = 0;
uint32_t g_sdMp3PlayerUiTotalMs = 0;
unsigned int g_sdMp3PlayerUiLastFrameCount = 0;
enum class SdMp3BrowserFocus
{
    ListItem,
    ListPlay,
    Close,
};
SdMp3BrowserFocus g_sdMp3BrowserFocus = SdMp3BrowserFocus::ListItem;
enum SdMp3Mode
{
    SdMp3Continue = 0,
    SdMp3RepeatOne = 1,
    SdMp3RepeatAll = 2,
    SdMp3Shuffle = 3,
};
constexpr size_t kSdMp3BrowserCacheLimit = 6;
constexpr size_t kSdMp3BrowserViewCacheLimit = 12;
constexpr unsigned long kSdMp3PlayerCompactDelayMs = 7000UL;
constexpr unsigned long kSdMp3PlayerCompactAnimMs = 320UL;
constexpr unsigned long kSdMp3PlayerCompactAnimRenderMs = 16UL;

const SdMp3BrowserEntry *sdMp3BrowserEntryAt(size_t index);
String normalizeBrowserPath(const String &path);
String browserParentPath(const String &path);

int findSdMp3BrowserViewCacheIndex(const String &path)
{
    for (size_t i = 0; i < g_sdMp3BrowserViewCache.size(); ++i)
    {
        if (g_sdMp3BrowserViewCache[i].path == path)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void saveSdMp3BrowserViewState(const String &path)
{
    if (path.isEmpty())
    {
        return;
    }

    int cacheIndex = findSdMp3BrowserViewCacheIndex(path);
    if (cacheIndex < 0)
    {
        if (g_sdMp3BrowserViewCache.size() >= kSdMp3BrowserViewCacheLimit)
        {
            size_t oldestIndex = 0;
            for (size_t i = 1; i < g_sdMp3BrowserViewCache.size(); ++i)
            {
                if (g_sdMp3BrowserViewCache[i].lastUsedMs < g_sdMp3BrowserViewCache[oldestIndex].lastUsedMs)
                {
                    oldestIndex = i;
                }
            }
            cacheIndex = static_cast<int>(oldestIndex);
        }
        else
        {
            g_sdMp3BrowserViewCache.emplace_back();
            cacheIndex = static_cast<int>(g_sdMp3BrowserViewCache.size() - 1);
        }
    }

    SdMp3BrowserViewState &entry = g_sdMp3BrowserViewCache[static_cast<size_t>(cacheIndex)];
    entry.path = path;
    entry.selectedIndex = g_currentSdMp3Index;
    entry.page = g_sdMp3Page;
    entry.focus = static_cast<uint8_t>(g_sdMp3BrowserFocus);
    entry.lastUsedMs = millis();
}

void restoreSdMp3BrowserViewState(const String &path)
{
    const int cacheIndex = findSdMp3BrowserViewCacheIndex(path);
    if (cacheIndex < 0)
    {
        g_currentSdMp3Index = 0;
        g_sdMp3Page = 0;
        g_sdMp3BrowserFocus = SdMp3BrowserFocus::ListItem;
        return;
    }

    SdMp3BrowserViewState &entry = g_sdMp3BrowserViewCache[static_cast<size_t>(cacheIndex)];
    entry.lastUsedMs = millis();
    g_currentSdMp3Index = min(entry.selectedIndex, g_sdMp3BrowserCount > 0 ? (g_sdMp3BrowserCount - 1) : 0U);
    g_sdMp3Page = min(entry.page, g_sdMp3BrowserCount > 0 ? ((g_sdMp3BrowserCount - 1) / kSdMp3BrowserVisibleRows) : 0U);
    const uint8_t focusValue = min<uint8_t>(entry.focus, static_cast<uint8_t>(SdMp3BrowserFocus::Close));
    g_sdMp3BrowserFocus = static_cast<SdMp3BrowserFocus>(focusValue);
}

bool focusBrowserOnPlayingTrack()
{
    if (g_selectedSdMp3Path.isEmpty() || g_sdMp3BrowserCount == 0)
    {
        return false;
    }

    const String playingParent = browserParentPath(g_selectedSdMp3Path);
    if (normalizeBrowserPath(playingParent) != normalizeBrowserPath(g_sdMp3BrowserPath))
    {
        return false;
    }

    for (size_t i = 0; i < g_sdMp3BrowserCount; ++i)
    {
        const SdMp3BrowserEntry *entry = sdMp3BrowserEntryAt(i);
        if (entry != nullptr && !entry->isDir && g_selectedSdMp3Path.equals(entry->path))
        {
            g_currentSdMp3Index = i;
            g_sdMp3Page = i / kSdMp3BrowserVisibleRows;
            g_sdMp3BrowserFocus = SdMp3BrowserFocus::ListItem;
            saveSdMp3BrowserViewState(g_sdMp3BrowserPath);
            return true;
        }
    }

    return false;
}

bool browserFolderHasPlayingTrack()
{
    if (g_sdMp3BrowserPath.isEmpty() || !wxv::audio::isSdMp3Active())
    {
        return false;
    }

    const wxv::audio::SdMp3PlaybackState state = wxv::audio::getSdMp3PlaybackState();
    if (state.path == nullptr || state.path[0] == '\0')
    {
        return false;
    }

    return normalizeBrowserPath(browserParentPath(String(state.path))) ==
           normalizeBrowserPath(g_sdMp3BrowserPath);
}

String mp3DisplayName(const String &path)
{
    int slash = path.lastIndexOf('/');
    String name = (slash >= 0) ? path.substring(slash + 1) : path;
    if (name.isEmpty())
    {
        name = path;
    }
    if (name.endsWith(".mp3") || name.endsWith(".MP3"))
    {
        name.remove(name.length() - 4);
    }
    return name;
}

String currentSdMp3Title()
{
    const wxv::audio::SdMp3PlaybackState state = wxv::audio::getSdMp3PlaybackState();
    if (state.path != nullptr && state.path[0] != '\0')
    {
        return mp3DisplayName(String(state.path));
    }
    if (!g_selectedSdMp3Path.isEmpty())
    {
        return mp3DisplayName(g_selectedSdMp3Path);
    }
    if (const SdMp3BrowserEntry *entry = sdMp3BrowserEntryAt(g_currentSdMp3Index))
    {
        return String(entry->label);
    }
    return String("No MP3 files");
}

SdMp3BrowserEntryBuffer *allocateSdMp3BrowserEntryStorage()
{
    void *buffer = wxv::memory::allocatePreferPsram(sizeof(SdMp3BrowserEntryBuffer));
    if (buffer == nullptr)
    {
        return nullptr;
    }
    memset(buffer, 0, sizeof(SdMp3BrowserEntryBuffer));
    return static_cast<SdMp3BrowserEntryBuffer *>(buffer);
}

void showSdMp3ListModal();
void showSdMp3PlaybackModal();
void beginSdMp3ListLoad();
void dismissMenuOverlaysForSdMp3();
void resetSdMp3ScrollState();
void captureSdMp3ReturnScreen();
void noteSdMp3PlayerInteraction();
void requestSdMp3CompactPlayerLayout(bool compact);
void ensureSdMp3DefaultTrackSelection();
void beginSdMp3BrowserLoadingUi(const String &path);
void updateSdMp3BrowserLoadingUi(size_t itemCount, bool force = false);
void endSdMp3BrowserLoadingUi();
bool loadSdMp3List(bool forceRefresh);
void primeSdMp3BrowserCacheForPath(const String &path);
bool startPlaybackForCurrentSelection();
void startSelectedSdMp3Playback();
void renderSdMp3App(bool force);

void beginSdMp3ScreenTransition(SdMp3View nextView)
{
    captureSdMp3ReturnScreen();
    dismissMenuOverlaysForSdMp3();
    clearPendingIRInput();
    g_sdMp3View = nextView;
    g_sdMp3PlaybackUiActive = false;
    g_sdMp3PlayerButtonsActive = false;
    g_sdMp3BrowserButtonsActive = false;
    g_sdMp3ButtonSel = -1;
    g_sdMp3PlayerLastInteractionMs = millis();
    g_sdMp3PlayerCompactActive = false;
    g_sdMp3PlayerCompactTarget = false;
    g_sdMp3PlayerCompactAnimating = false;
    g_sdMp3PlayerCompactAnimStartMs = 0;
    g_sdMp3PlayerCompactAnimFromPermille = 0;
    g_sdMp3PlayerCompactAnimToPermille = 0;
    resetSdMp3ScrollState();
}

String formatMp3Clock(uint32_t ms)
{
    const uint32_t totalSeconds = ms / 1000UL;
    const uint32_t minutes = totalSeconds / 60UL;
    const uint32_t seconds = totalSeconds % 60UL;
    char buffer[12];
    snprintf(buffer, sizeof(buffer), "%lu:%02lu",
             static_cast<unsigned long>(minutes),
             static_cast<unsigned long>(seconds));
    return String(buffer);
}

uint16_t mp3AccentColor()
{
    return ui_theme::mp3Accent();
}

uint32_t defaultDurationEstimateMs(uint32_t fileSize)
{
    if (fileSize == 0)
    {
        return 0;
    }
    return static_cast<uint32_t>(min<uint64_t>((static_cast<uint64_t>(fileSize) * 8000000ULL) / 128000ULL,
                                               24ULL * 60ULL * 60ULL * 1000ULL));
}

uint32_t minimumPlausibleDurationMs(uint32_t fileSize)
{
    const uint32_t estimatedMs = defaultDurationEstimateMs(fileSize);
    if (estimatedMs == 0)
    {
        return 0;
    }
    return max<uint32_t>(10000UL, estimatedMs / 4U);
}

int findSdMp3DurationCacheIndex(const String &path)
{
    for (size_t i = 0; i < g_sdMp3DurationCache.size(); ++i)
    {
        if (g_sdMp3DurationCache[i].path == path)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

uint32_t cachedSdMp3DurationMs(const String &path, uint32_t fileSize = 0)
{
    const int cacheIndex = findSdMp3DurationCacheIndex(path);
    if (cacheIndex < 0)
    {
        return 0;
    }

    const SdMp3DurationCacheEntry &entry = g_sdMp3DurationCache[static_cast<size_t>(cacheIndex)];
    if (entry.durationMs == 0)
    {
        return 0;
    }
    if (fileSize > 0 && entry.fileSize > 0 && entry.fileSize != fileSize)
    {
        return 0;
    }
    const uint32_t effectiveFileSize = (fileSize > 0) ? fileSize : entry.fileSize;
    const uint32_t minDurationMs = minimumPlausibleDurationMs(effectiveFileSize);
    if (minDurationMs > 0 && entry.durationMs < minDurationMs)
    {
        return 0;
    }
    return entry.durationMs;
}

uint32_t cachedSdMp3FileSize(const String &path)
{
    const int cacheIndex = findSdMp3DurationCacheIndex(path);
    if (cacheIndex < 0)
    {
        return 0;
    }
    return g_sdMp3DurationCache[static_cast<size_t>(cacheIndex)].fileSize;
}

void cacheSdMp3FileSize(const String &path, uint32_t fileSize)
{
    if (path.isEmpty() || fileSize == 0)
    {
        return;
    }

    const int cacheIndex = findSdMp3DurationCacheIndex(path);
    if (cacheIndex >= 0)
    {
        g_sdMp3DurationCache[static_cast<size_t>(cacheIndex)].fileSize = fileSize;
        return;
    }

    g_sdMp3DurationCache.push_back({path, fileSize, 0});
}

void cacheSdMp3DurationMs(const String &path, uint32_t fileSize, uint32_t durationMs)
{
    if (path.isEmpty() || durationMs == 0)
    {
        return;
    }

    const int cacheIndex = findSdMp3DurationCacheIndex(path);
    if (cacheIndex >= 0)
    {
        SdMp3DurationCacheEntry &entry = g_sdMp3DurationCache[static_cast<size_t>(cacheIndex)];
        entry.fileSize = fileSize;
        entry.durationMs = durationMs;
        return;
    }

    g_sdMp3DurationCache.push_back({path, fileSize, durationMs});
}

uint32_t resolveSdMp3TrackDurationMs(const String &path, uint32_t fileSize)
{
    uint32_t durationMs = cachedSdMp3DurationMs(path, fileSize);
    if (durationMs == 0)
    {
        durationMs = defaultDurationEstimateMs(fileSize);
    }
    return durationMs;
}

uint32_t resolveSdMp3PlaylistTrackDurationMs(const String &path)
{
    uint32_t durationMs = cachedSdMp3DurationMs(path);
    if (durationMs > 0)
    {
        return durationMs;
    }

    uint32_t fileSize = cachedSdMp3FileSize(path);
    if (fileSize == 0)
    {
        File probe = SD.open(path, FILE_READ);
        if (probe)
        {
            fileSize = probe.size();
            probe.close();
        }
    }

    durationMs = defaultDurationEstimateMs(fileSize);
    return durationMs;
}

void rebuildSdMp3PlaylistDurations()
{
    g_sdMp3PlaylistDurationsMs.clear();
    g_sdMp3PlaylistDurationsMs.reserve(g_sdMp3PlaylistPaths.size());
    for (const String &path : g_sdMp3PlaylistPaths)
    {
        g_sdMp3PlaylistDurationsMs.push_back(resolveSdMp3PlaylistTrackDurationMs(path));
    }
}

void syncSdMp3TrackDuration(const wxv::audio::SdMp3PlaybackState &state)
{
    if (state.path == nullptr || state.path[0] == '\0')
    {
        return;
    }

    uint32_t durationMs = state.estimatedTotalMs;
    if (durationMs == 0)
    {
        durationMs = resolveSdMp3TrackDurationMs(String(state.path), state.fileSize);
    }
    if (durationMs == 0)
    {
        return;
    }
    const uint32_t minDurationMs = minimumPlausibleDurationMs(state.fileSize);
    if ((minDurationMs > 0 && durationMs < minDurationMs) ||
        durationMs <= (state.elapsedMs + 1000UL))
    {
        return;
    }

    cacheSdMp3DurationMs(String(state.path), state.fileSize, durationMs);
    if (g_sdMp3PlaylistIndex < g_sdMp3PlaylistDurationsMs.size() &&
        g_sdMp3PlaylistPaths[g_sdMp3PlaylistIndex] == String(state.path))
    {
        g_sdMp3PlaylistDurationsMs[g_sdMp3PlaylistIndex] = durationMs;
    }
}

void resolveSdMp3DisplayTimes(const wxv::audio::SdMp3PlaybackState &state,
                              uint32_t &elapsedMs,
                              uint32_t &totalMs)
{
    syncSdMp3TrackDuration(state);

    const String currentPath = (state.path != nullptr) ? String(state.path) : String();
    const uint32_t fallbackTrackTotalMs =
        currentPath.isEmpty() ? 0 : cachedSdMp3DurationMs(currentPath);

    uint32_t currentTrackTotalMs = state.estimatedTotalMs;
    if (currentTrackTotalMs == 0)
    {
        const bool fallbackIsUsable =
            fallbackTrackTotalMs > 0 && fallbackTrackTotalMs > (state.elapsedMs + 1000UL);
        if (fallbackIsUsable)
        {
            currentTrackTotalMs = fallbackTrackTotalMs;
        }
    }
    currentTrackTotalMs = max(state.elapsedMs, currentTrackTotalMs);

    elapsedMs = state.elapsedMs;
    totalMs = currentTrackTotalMs;
}

void updateSdMp3PlayerUiState(const wxv::audio::SdMp3PlaybackState &state,
                              uint32_t elapsedMs,
                              uint32_t totalMs)
{
    const String currentPath = (state.path != nullptr) ? String(state.path) : String();
    const bool sameTrack = (g_sdMp3PlayerUiTrackPath == currentPath);
    const bool playbackRestarted =
        sameTrack &&
        ((state.frameCount < g_sdMp3PlayerUiLastFrameCount) ||
         (elapsedMs + 1500UL < g_sdMp3PlayerUiElapsedMs) ||
         (state.frameCount <= 2U && elapsedMs <= 1000UL && g_sdMp3PlayerUiPhase == SdMp3PlayerUiPhase::Ready));
    if (!sameTrack || playbackRestarted)
    {
        g_sdMp3PlayerUiTrackPath = currentPath;
        g_sdMp3PlayerUiPhase = currentPath.isEmpty() ? SdMp3PlayerUiPhase::Idle : SdMp3PlayerUiPhase::Loading;
        g_sdMp3PlayerUiStableFrames = 0;
        g_sdMp3PlayerUiElapsedMs = elapsedMs;
        g_sdMp3PlayerUiTotalMs = totalMs;
        g_sdMp3PlayerUiLastFrameCount = state.frameCount;
        g_sdMp3ProgressTrackPath = currentPath;
        g_sdMp3ProgressReadySinceMs = 0;
    }

    if (!state.active)
    {
        if (!currentPath.isEmpty() && wxv::announce::isActive())
        {
            g_sdMp3PlayerUiPhase = SdMp3PlayerUiPhase::Interrupted;
        }
        else if (!currentPath.isEmpty())
        {
            g_sdMp3PlayerUiPhase = SdMp3PlayerUiPhase::Ready;
        }
        else if (currentPath.isEmpty())
        {
            g_sdMp3PlayerUiPhase = SdMp3PlayerUiPhase::Idle;
        }
        g_sdMp3PlayerUiLastFrameCount = state.frameCount;
        return;
    }

    if (elapsedMs > 0 || totalMs > 0)
    {
        g_sdMp3PlayerUiElapsedMs = elapsedMs;
        if (totalMs > 0 && totalMs > (g_sdMp3PlayerUiElapsedMs + 1000UL))
        {
            g_sdMp3PlayerUiTotalMs = totalMs;
        }
        if (g_sdMp3PlayerUiTotalMs > 0 && g_sdMp3PlayerUiElapsedMs > g_sdMp3PlayerUiTotalMs)
        {
            g_sdMp3PlayerUiElapsedMs = g_sdMp3PlayerUiTotalMs;
        }
    }

    const bool totalReady = g_sdMp3PlayerUiTotalMs > (g_sdMp3PlayerUiElapsedMs + 1500UL);
    const bool signalReady = state.frameCount >= 32U;
    const bool startupSettled = g_sdMp3PlayerUiElapsedMs >= 1500UL;
    if (totalReady && signalReady && startupSettled)
    {
        if (g_sdMp3PlayerUiStableFrames < 255U)
        {
            ++g_sdMp3PlayerUiStableFrames;
        }
    }
    else
    {
        g_sdMp3PlayerUiStableFrames = 0;
    }

    g_sdMp3PlayerUiPhase =
        (g_sdMp3PlayerUiStableFrames >= 3U) ? SdMp3PlayerUiPhase::Ready : SdMp3PlayerUiPhase::Loading;
    g_sdMp3PlayerUiLastFrameCount = state.frameCount;
}

void beginSdMp3TrackLoadingUi(const String &path, uint32_t totalMs = 0)
{
    noteSdMp3PlayerInteraction();
    requestSdMp3CompactPlayerLayout(false);
    g_sdMp3PlayerUiTrackPath = path;
    g_sdMp3PlayerUiPhase = path.isEmpty() ? SdMp3PlayerUiPhase::Idle : SdMp3PlayerUiPhase::Loading;
    g_sdMp3PlayerUiStableFrames = 0;
    g_sdMp3PlayerUiElapsedMs = 0;
    g_sdMp3PlayerUiTotalMs = totalMs;
    g_sdMp3PlayerUiLastFrameCount = 0;
    g_sdMp3ProgressTrackPath = path;
    g_sdMp3ProgressReadySinceMs = 0;
}

uint32_t sdMp3AppRenderIntervalMs()
{
    if (g_sdMp3PlayerCompactAnimating)
    {
        return kSdMp3PlayerCompactAnimRenderMs;
    }
    if (g_sdMp3BrowserLoadingActive)
    {
        return 80UL;
    }
    if (currentScreen == SCREEN_MP3_BROWSER || g_sdMp3View == SdMp3View::Browser)
    {
        return 90UL;
    }
    if (g_sdMp3PlayerUiPhase == SdMp3PlayerUiPhase::Loading)
    {
        return 60UL;
    }
    return 70UL;
}

void dismissMenuOverlaysForSdMp3()
{
    sysInfoModal.hide();
    wifiInfoModal.hide();
    dateModal.hide();
    mainMenuModal.hide();
    deviceModal.hide();
    dataSourceModal.hide();
    displayModal.hide();
    weatherModal.hide();
    tempestModal.hide();
    calibrationModal.hide();
    systemModal.hide();
    audioAnnouncementsModal.hide();
    scenePreviewModal.hide();
    setupPromptModal.hide();
    wifiSettingsModal.hide();
    unitSettingsModal.hide();
    alarmModal.hide();
    mqttModal.hide();
    noaaModal.hide();
    locationModal.hide();
    worldTimeModal.hide();
    manageTzModal.hide();
    addWorldCityModal.hide();
    customWorldCityModal.hide();
    wifiSelecting = false;
    menuActive = false;
    currentMenuLevel = MENU_NONE;
}

void resetSdMp3ScrollState()
{
    g_sdMp3LastTitleScrollMs = 0;
    g_sdMp3TitleScroll = 0;
    g_sdMp3ProgressTrackPath = String();
    g_sdMp3ProgressReadySinceMs = 0;
    g_sdMp3LastBrowserScrollMs = 0;
    g_sdMp3BrowserScroll = 0;
    g_sdMp3BrowserScrollKey = String();
    g_sdMp3LastLoadingScrollMs = 0;
    g_sdMp3LoadingScroll = 0;
    g_sdMp3ButtonScroll = 0;
    g_sdMp3PlayerStaticDrawn = false;
    g_sdMp3CompactInfoRowDrawn = false;
    g_sdMp3CompactInfoRowLastY = -1;
    g_sdMp3CompactInfoRowLastStamp = 0;
    g_sdMp3PlayerUiPhase = SdMp3PlayerUiPhase::Idle;
    g_sdMp3PlayerUiTrackPath = String();
    g_sdMp3PlayerUiStableFrames = 0;
    g_sdMp3PlayerUiElapsedMs = 0;
    g_sdMp3PlayerUiTotalMs = 0;
    g_sdMp3PlayerUiLastFrameCount = 0;
}

void noteSdMp3PlayerInteraction()
{
    g_sdMp3PlayerLastInteractionMs = millis();
}

float easedCompactMix(float t)
{
    const float clamped = constrain(t, 0.0f, 1.0f);
    const float inv = 1.0f - clamped;
    return 1.0f - (inv * inv * inv);
}

uint16_t currentSdMp3CompactPermille()
{
    if (!g_sdMp3PlayerCompactAnimating)
    {
        return g_sdMp3PlayerCompactActive ? 1000U : 0U;
    }

    const unsigned long now = millis();
    const unsigned long elapsed = now - g_sdMp3PlayerCompactAnimStartMs;
    if (elapsed >= kSdMp3PlayerCompactAnimMs)
    {
        g_sdMp3PlayerCompactAnimating = false;
        g_sdMp3PlayerCompactActive = g_sdMp3PlayerCompactTarget;
        return g_sdMp3PlayerCompactActive ? 1000U : 0U;
    }

    const float t = static_cast<float>(elapsed) / static_cast<float>(kSdMp3PlayerCompactAnimMs);
    const float eased = easedCompactMix(t);
    const float from = static_cast<float>(g_sdMp3PlayerCompactAnimFromPermille);
    const float to = static_cast<float>(g_sdMp3PlayerCompactAnimToPermille);
    return static_cast<uint16_t>(from + ((to - from) * eased));
}

void requestSdMp3CompactPlayerLayout(bool compact)
{
    const uint16_t current = currentSdMp3CompactPermille();
    const uint16_t target = compact ? 1000U : 0U;
    if (g_sdMp3PlayerCompactAnimating && g_sdMp3PlayerCompactTarget == compact)
    {
        return;
    }
    if (!g_sdMp3PlayerCompactAnimating && current == target)
    {
        g_sdMp3PlayerCompactActive = compact;
        g_sdMp3PlayerCompactTarget = compact;
        return;
    }

    g_sdMp3PlayerCompactTarget = compact;
    g_sdMp3PlayerCompactAnimating = true;
    g_sdMp3PlayerCompactAnimStartMs = millis();
    g_sdMp3PlayerCompactAnimFromPermille = current;
    g_sdMp3PlayerCompactAnimToPermille = target;
    g_sdMp3PlayerCompactActive = (current >= 500U);
}

bool isSdMp3CompactPlayerUiVisible()
{
    return currentScreen == SCREEN_MP3_PLAYER && currentSdMp3CompactPermille() > 0U;
}

uint16_t compactButtonPermille(uint16_t compactPermille)
{
    if (compactPermille == 0U)
    {
        return 0U;
    }
    if (compactPermille >= 500U)
    {
        return 1000U;
    }
    return static_cast<uint16_t>((compactPermille * 1000U) / 500U);
}

uint16_t compactInfoPermille(uint16_t compactPermille)
{
    if (compactPermille <= 500U)
    {
        return 0U;
    }
    if (compactPermille >= 1000U)
    {
        return 1000U;
    }
    return static_cast<uint16_t>(((compactPermille - 500U) * 1000U) / 500U);
}

int compactButtonBarOffset(uint16_t compactPermille)
{
    return min(8, static_cast<int>((8U * compactPermille + 999U) / 1000U));
}

bool ensureSdMp3PathBuffer()
{
    if (g_sdMp3BrowserEntries)
    {
        return true;
    }

    void *buffer = allocateSdMp3BrowserEntryStorage();
    if (buffer == nullptr)
    {
        return false;
    }

    g_sdMp3BrowserEntries.reset(static_cast<SdMp3BrowserEntryBuffer *>(buffer));
    return true;
}

int findSdMp3BrowserCacheIndex(const String &path)
{
    for (size_t i = 0; i < g_sdMp3BrowserCache.size(); ++i)
    {
        if (g_sdMp3BrowserCache[i].path == path)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool restoreSdMp3BrowserCache(const String &path)
{
    const int cacheIndex = findSdMp3BrowserCacheIndex(path);
    if (cacheIndex < 0 || !g_sdMp3BrowserEntries)
    {
        return false;
    }

    SdMp3BrowserCacheEntry &entry = g_sdMp3BrowserCache[static_cast<size_t>(cacheIndex)];
    if (!entry.rows)
    {
        return false;
    }

    memcpy(g_sdMp3BrowserEntries.get(), entry.rows.get(), sizeof(SdMp3BrowserEntryBuffer));
    g_sdMp3BrowserCount = min(entry.count, kSdMp3MenuFileLimit);
    entry.lastUsedMs = millis();
    return true;
}

void cacheSdMp3BrowserEntries(const String &path)
{
    if (!g_sdMp3BrowserEntries)
    {
        return;
    }

    int cacheIndex = findSdMp3BrowserCacheIndex(path);
    if (cacheIndex < 0)
    {
        if (g_sdMp3BrowserCache.size() >= kSdMp3BrowserCacheLimit)
        {
            size_t oldestIndex = 0;
            for (size_t i = 1; i < g_sdMp3BrowserCache.size(); ++i)
            {
                if (g_sdMp3BrowserCache[i].lastUsedMs < g_sdMp3BrowserCache[oldestIndex].lastUsedMs)
                {
                    oldestIndex = i;
                }
            }
            cacheIndex = static_cast<int>(oldestIndex);
        }
        else
        {
            g_sdMp3BrowserCache.emplace_back();
            cacheIndex = static_cast<int>(g_sdMp3BrowserCache.size() - 1);
        }
    }

    SdMp3BrowserCacheEntry &entry = g_sdMp3BrowserCache[static_cast<size_t>(cacheIndex)];
    if (!entry.rows)
    {
        entry.rows.reset(allocateSdMp3BrowserEntryStorage());
        if (!entry.rows)
        {
            return;
        }
    }

    memcpy(entry.rows.get(), g_sdMp3BrowserEntries.get(), sizeof(SdMp3BrowserEntryBuffer));
    entry.path = path;
    entry.count = min(g_sdMp3BrowserCount, kSdMp3MenuFileLimit);
    entry.lastUsedMs = millis();
}

bool hasMp3Extension(const String &name)
{
    const int dot = name.lastIndexOf('.');
    if (dot < 0)
    {
        return false;
    }
    return name.substring(dot).equalsIgnoreCase(".mp3");
}

String normalizeBrowserPath(const String &path)
{
    if (path.isEmpty())
    {
        return String("/");
    }
    if (path.length() > 1 && path.endsWith("/"))
    {
        return path.substring(0, path.length() - 1);
    }
    return path;
}

bool isPathWithinBrowserRoot(const String &path)
{
    const String normalizedPath = normalizeBrowserPath(path);
    const String normalizedRoot = normalizeBrowserPath(g_sdMp3BrowserRootPath);
    if (normalizedRoot.isEmpty() || normalizedRoot == "/")
    {
        return true;
    }
    if (normalizedPath == normalizedRoot)
    {
        return true;
    }
    if (normalizedPath.length() <= normalizedRoot.length())
    {
        return false;
    }
    return normalizedPath.startsWith(normalizedRoot + "/");
}

String browserParentPath(const String &path)
{
    const String normalized = normalizeBrowserPath(path);
    if (normalized == "/" || normalized == g_sdMp3BrowserRootPath)
    {
        return normalized;
    }

    const int slash = normalized.lastIndexOf('/');
    if (slash <= 0)
    {
        return String("/");
    }
    return normalized.substring(0, slash);
}

String defaultSdMp3BrowserRoot()
{
    const char *candidates[] = {"/Audio/mp3", "/Audio/MP3", "/audio/mp3", "/audio/MP3", "/mp3", "/MP3"};
    for (const char *candidate : candidates)
    {
        File dir = SD.open(candidate);
        if (dir && dir.isDirectory())
        {
            const String chosen(candidate);
            dir.close();
            return chosen;
        }
        if (dir)
        {
            dir.close();
        }
    }
    return String("/");
}

void collectMp3PathsInDir(File &dir, Mp3PathList &paths, size_t maxCount)
{
    if (!dir || !dir.isDirectory() || paths.size() >= maxCount)
    {
        return;
    }

    File entry = dir.openNextFile();
    while (entry)
    {
        if (entry.isDirectory())
        {
            collectMp3PathsInDir(entry, paths, maxCount);
        }
        else if (hasMp3Extension(String(entry.name())))
        {
            const char *entryPath = entry.path();
            if (entryPath != nullptr && entryPath[0] != '\0')
            {
                const String path(entryPath);
                const uint32_t fileSize = entry.size();
                cacheSdMp3FileSize(path, fileSize);
                paths.push_back(path);
                if (g_sdMp3BrowserLoadingActive)
                {
                    updateSdMp3BrowserLoadingUi(paths.size());
                }
            }
        }

        entry.close();
        if (paths.size() >= maxCount)
        {
            break;
        }
        entry = dir.openNextFile();
    }
}

bool findFirstMp3PathInDir(File &dir, String &path)
{
    if (!dir || !dir.isDirectory())
    {
        return false;
    }

    File entry = dir.openNextFile();
    while (entry)
    {
        if (entry.isDirectory())
        {
            if (findFirstMp3PathInDir(entry, path))
            {
                entry.close();
                return true;
            }
        }
        else if (hasMp3Extension(String(entry.name())))
        {
            const char *entryPath = entry.path();
            if (entryPath != nullptr && entryPath[0] != '\0')
            {
                path = String(entryPath);
                entry.close();
                return true;
            }
        }

        entry.close();
        entry = dir.openNextFile();
    }

    return false;
}

bool findFirstMp3PathUnder(const String &rootPath, String &path)
{
    path = "";
    if (!wxv::storage::isMounted() && !wxv::storage::begin())
    {
        return false;
    }

    File dir = SD.open(rootPath);
    if (!dir || !dir.isDirectory())
    {
        if (dir)
        {
            dir.close();
        }
        return false;
    }

    const bool found = findFirstMp3PathInDir(dir, path);
    dir.close();
    return found && !path.isEmpty();
}

bool buildSdMp3PlaylistFromFolder(const String &folderPath,
                                  const String &preferredPath = String(),
                                  bool folderPlaybackMode = false)
{
    if (!wxv::storage::isMounted() && !wxv::storage::begin())
    {
        return false;
    }

    File dir = SD.open(folderPath);
    if (!dir || !dir.isDirectory())
    {
        if (dir)
        {
            dir.close();
        }
        return false;
    }

    Mp3PathList nextPlaylist;
    if (folderPlaybackMode)
    {
        beginSdMp3BrowserLoadingUi(folderPath);
    }
    collectMp3PathsInDir(dir, nextPlaylist, kSdMp3PlaylistFileLimit);
    dir.close();
    if (folderPlaybackMode)
    {
        endSdMp3BrowserLoadingUi();
    }

    std::sort(nextPlaylist.begin(), nextPlaylist.end(), [](const String &a, const String &b) {
        return a.compareTo(b) < 0;
    });

    if (nextPlaylist.empty())
    {
        return false;
    }

    bool preferredFound = preferredPath.isEmpty();
    g_sdMp3PlaylistIndex = 0;
    if (!preferredPath.isEmpty())
    {
        for (size_t i = 0; i < nextPlaylist.size(); ++i)
        {
            if (nextPlaylist[i] == preferredPath)
            {
                g_sdMp3PlaylistIndex = i;
                preferredFound = true;
                break;
            }
        }
    }

    if (!preferredFound)
    {
        File preferredFile = SD.open(preferredPath);
        if (!preferredFile || preferredFile.isDirectory())
        {
            if (preferredFile)
            {
                preferredFile.close();
            }
            return false;
        }
        preferredFile.close();
        nextPlaylist.clear();
        nextPlaylist.push_back(preferredPath);
        g_sdMp3PlaylistIndex = 0;
    }

    g_sdMp3PlaylistPaths = std::move(nextPlaylist);
    g_selectedSdMp3Path = g_sdMp3PlaylistPaths[g_sdMp3PlaylistIndex];
    g_sdMp3FolderPlaybackMode = folderPlaybackMode;
    rebuildSdMp3PlaylistDurations();
    return true;
}

bool buildSdMp3SingleTrackPlaylist(const String &trackPath)
{
    if (trackPath.isEmpty())
    {
        return false;
    }

    if (!wxv::storage::isMounted() && !wxv::storage::begin())
    {
        return false;
    }

    File track = SD.open(trackPath);
    if (!track || track.isDirectory())
    {
        if (track)
        {
            track.close();
        }
        return false;
    }

    const uint32_t fileSize = track.size();
    track.close();

    g_sdMp3PlaylistPaths.clear();
    g_sdMp3PlaylistPaths.push_back(trackPath);
    g_sdMp3PlaylistIndex = 0;
    g_selectedSdMp3Path = trackPath;
    g_sdMp3FolderPlaybackMode = false;
    cacheSdMp3FileSize(trackPath, fileSize);
    rebuildSdMp3PlaylistDurations();
    primeSdMp3BrowserCacheForPath(browserParentPath(trackPath));
    return true;
}

bool buildSdMp3PlaylistFromCurrentFolder(const String &folderPath,
                                         const String &preferredPath)
{
    if (folderPath.isEmpty() || preferredPath.isEmpty())
    {
        return false;
    }

    if (!wxv::storage::isMounted() && !wxv::storage::begin())
    {
        return false;
    }

    File dir = SD.open(folderPath);
    if (!dir || !dir.isDirectory())
    {
        if (dir)
        {
            dir.close();
        }
        return false;
    }

    Mp3PathList nextPlaylist;
    File entry = dir.openNextFile();
    while (entry && nextPlaylist.size() < kSdMp3PlaylistFileLimit)
    {
        if (!entry.isDirectory())
        {
            const char *entryPath = entry.path();
            if (entryPath != nullptr && entryPath[0] != '\0' &&
                (hasMp3Extension(String(entryPath)) || hasMp3Extension(String(entry.name()))))
            {
                const String path(entryPath);
                const uint32_t fileSize = entry.size();
                cacheSdMp3FileSize(path, fileSize);
                nextPlaylist.push_back(path);
            }
        }

        entry.close();
        entry = dir.openNextFile();
    }
    dir.close();

    std::sort(nextPlaylist.begin(), nextPlaylist.end(), [](const String &a, const String &b) {
        return a.compareTo(b) < 0;
    });

    if (nextPlaylist.empty())
    {
        return false;
    }

    bool preferredFound = false;
    g_sdMp3PlaylistIndex = 0;
    for (size_t i = 0; i < nextPlaylist.size(); ++i)
    {
        if (nextPlaylist[i] == preferredPath)
        {
            g_sdMp3PlaylistIndex = i;
            preferredFound = true;
            break;
        }
    }

    if (!preferredFound)
    {
        return buildSdMp3SingleTrackPlaylist(preferredPath);
    }

    g_sdMp3PlaylistPaths = std::move(nextPlaylist);
    g_selectedSdMp3Path = g_sdMp3PlaylistPaths[g_sdMp3PlaylistIndex];
    g_sdMp3FolderPlaybackMode = false;
    rebuildSdMp3PlaylistDurations();
    primeSdMp3BrowserCacheForPath(folderPath);
    return true;
}

bool startPlaybackFromPlaylistIndex(size_t index, bool showPlayer = true)
{
    if (g_sdMp3PlaylistPaths.empty() || index >= g_sdMp3PlaylistPaths.size())
    {
        return false;
    }

    const size_t playlistSize = g_sdMp3PlaylistPaths.size();
    const size_t maxAttempts = g_sdMp3FolderPlaybackMode ? playlistSize : 1;
    for (size_t attempt = 0; attempt < maxAttempts; ++attempt)
    {
        const size_t attemptIndex = (index + attempt) % playlistSize;
        g_sdMp3PlaylistIndex = attemptIndex;
        g_selectedSdMp3Path = g_sdMp3PlaylistPaths[g_sdMp3PlaylistIndex];
        const uint32_t referenceDurationMs = resolveSdMp3PlaylistTrackDurationMs(g_selectedSdMp3Path);
        const bool switchingTracks = wxv::audio::isSdMp3Active() &&
                                     !String(wxv::audio::lastMp3Path()).equals(g_selectedSdMp3Path);
        if (switchingTracks)
        {
            wxv::audio::stopSdMp3();
        }
        beginSdMp3TrackLoadingUi(g_selectedSdMp3Path, 0);
        if (showPlayer && currentScreen == SCREEN_MP3_PLAYER && !isSectionHeadingActive() && !isTemporaryAlertActive())
        {
            renderSdMp3App(true);
        }
        if (wxv::audio::startSdMp3(g_selectedSdMp3Path, mp3Volume, 0, 0))
        {
            if (showPlayer)
            {
                showSdMp3PlaybackModal();
            }
            return true;
        }
    }

    showSectionHeading(g_sdMp3FolderPlaybackMode ? "NO PLAYABLE MP3" : "MP3 START ERR", nullptr, 1200);
    return false;
}

void ensureSdMp3DefaultTrackSelection()
{
    if (!g_selectedSdMp3Path.isEmpty() || !g_sdMp3PlaylistPaths.empty())
    {
        return;
    }
    if (!wxv::storage::isMounted() && !wxv::storage::begin())
    {
        return;
    }
    if (g_sdMp3BrowserRootPath.isEmpty())
    {
        g_sdMp3BrowserRootPath = defaultSdMp3BrowserRoot();
    }
    const String rootPath = normalizeBrowserPath(g_sdMp3BrowserRootPath);
    if (rootPath.isEmpty() || rootPath == "/")
    {
        return;
    }
    const String previousBrowserPath = g_sdMp3BrowserPath;
    g_sdMp3BrowserPath = rootPath;
    g_sdMp3ListLoaded = false;
    if (loadSdMp3List(false))
    {
        for (size_t i = 0; i < g_sdMp3BrowserCount; ++i)
        {
            const SdMp3BrowserEntry *entry = sdMp3BrowserEntryAt(i);
            if (entry != nullptr && !entry->isDir)
            {
                g_currentSdMp3Index = i;
                g_selectedSdMp3Path = String(entry->path);
                break;
            }
        }
    }
    if (g_selectedSdMp3Path.isEmpty())
    {
        String firstPath;
        if (findFirstMp3PathUnder(rootPath, firstPath))
        {
            g_selectedSdMp3Path = firstPath;
            g_sdMp3BrowserPath = browserParentPath(firstPath);
            primeSdMp3BrowserCacheForPath(g_sdMp3BrowserPath);
        }
    }
    if (g_selectedSdMp3Path.isEmpty())
    {
        g_sdMp3BrowserPath = previousBrowserPath;
    }
}

bool loadSdMp3List(bool forceRefresh = false)
{
    if (!ensureSdMp3PathBuffer())
    {
        return false;
    }
    if (!wxv::storage::isMounted() && !wxv::storage::begin())
    {
        return false;
    }

    if (g_sdMp3BrowserRootPath.isEmpty())
    {
        g_sdMp3BrowserRootPath = defaultSdMp3BrowserRoot();
    }
    g_sdMp3BrowserRootPath = normalizeBrowserPath(g_sdMp3BrowserRootPath);
    if (g_sdMp3BrowserPath.isEmpty())
    {
        g_sdMp3BrowserPath = g_sdMp3BrowserRootPath;
    }

    const String previousPath = g_sdMp3BrowserPath;
    String scanPath = normalizeBrowserPath(g_sdMp3BrowserPath);
    if (!isPathWithinBrowserRoot(scanPath))
    {
        scanPath = g_sdMp3BrowserRootPath;
    }
    if (!previousPath.isEmpty() && previousPath != scanPath)
    {
        saveSdMp3BrowserViewState(previousPath);
    }
    if (!forceRefresh && g_sdMp3ListLoaded && scanPath == g_sdMp3BrowserPath)
    {
        return true;
    }
    if (!forceRefresh && restoreSdMp3BrowserCache(scanPath))
    {
        g_sdMp3BrowserPath = scanPath;
        restoreSdMp3BrowserViewState(scanPath);
        g_sdMp3ListLoaded = true;
        return true;
    }

    File dir = SD.open(scanPath);
    if (!dir || !dir.isDirectory())
    {
        if (dir)
        {
            dir.close();
        }
        return false;
    }

    struct BrowserRow
    {
        String path;
        String label;
        bool isDir;
        bool playable;
    };
    std::vector<BrowserRow> rows;
    rows.reserve(kSdMp3MenuFileLimit);
    beginSdMp3BrowserLoadingUi(scanPath);

    if (scanPath != g_sdMp3BrowserRootPath)
    {
        rows.push_back({browserParentPath(scanPath), "..", true, false});
        updateSdMp3BrowserLoadingUi(rows.size(), true);
    }

    File entry = dir.openNextFile();
    while (entry && rows.size() < kSdMp3MenuFileLimit)
    {
        const bool isDir = entry.isDirectory();
        const String entryPath = String(entry.path());
        const String name = mp3DisplayName(entryPath);
        if (isDir || hasMp3Extension(entryPath) || hasMp3Extension(String(entry.name())))
        {
            rows.push_back({entryPath, name, isDir, true});
        }
        entry.close();
        updateSdMp3BrowserLoadingUi(rows.size());
        entry = dir.openNextFile();
    }
    dir.close();

    std::sort(rows.begin() + ((scanPath != g_sdMp3BrowserRootPath) ? 1 : 0), rows.end(),
              [](const BrowserRow &a, const BrowserRow &b) {
                  if (a.isDir != b.isDir)
                  {
                      return a.isDir && !b.isDir;
                  }
                  return a.label.compareTo(b.label) < 0;
              });

    memset(g_sdMp3BrowserEntries.get(), 0, sizeof(SdMp3BrowserEntryBuffer));
    g_sdMp3BrowserCount = min(rows.size(), kSdMp3MenuFileLimit);
    for (size_t i = 0; i < g_sdMp3BrowserCount; ++i)
    {
        strlcpy((*g_sdMp3BrowserEntries)[i].path, rows[i].path.c_str(), sizeof((*g_sdMp3BrowserEntries)[i].path));
        strlcpy((*g_sdMp3BrowserEntries)[i].label, rows[i].label.c_str(), sizeof((*g_sdMp3BrowserEntries)[i].label));
        (*g_sdMp3BrowserEntries)[i].isDir = rows[i].isDir;
        (*g_sdMp3BrowserEntries)[i].playable = rows[i].playable;
    }

    g_sdMp3BrowserPath = scanPath;
    g_sdMp3BrowserCount = min(rows.size(), kSdMp3MenuFileLimit);
    restoreSdMp3BrowserViewState(scanPath);
    g_sdMp3ListLoaded = true;
    cacheSdMp3BrowserEntries(scanPath);
    endSdMp3BrowserLoadingUi();
    return true;
}

void primeSdMp3BrowserCacheForPath(const String &path)
{
    const String normalizedPath = normalizeBrowserPath(path);
    if (normalizedPath.isEmpty() || normalizedPath == "/" || !isPathWithinBrowserRoot(normalizedPath))
    {
        return;
    }

    const String previousPath = g_sdMp3BrowserPath;
    const bool previousLoaded = g_sdMp3ListLoaded;
    const size_t previousIndex = g_currentSdMp3Index;
    const size_t previousPage = g_sdMp3Page;
    const SdMp3BrowserFocus previousFocus = g_sdMp3BrowserFocus;

    g_sdMp3BrowserPath = normalizedPath;
    g_sdMp3ListLoaded = false;
    loadSdMp3List(false);

    g_sdMp3BrowserPath = previousPath;
    g_sdMp3ListLoaded = previousLoaded;
    g_currentSdMp3Index = previousIndex;
    g_sdMp3Page = previousPage;
    g_sdMp3BrowserFocus = previousFocus;
}

const SdMp3BrowserEntry *sdMp3BrowserEntryAt(size_t index)
{
    if (!g_sdMp3BrowserEntries || index >= g_sdMp3BrowserCount)
    {
        return nullptr;
    }
    return &(*g_sdMp3BrowserEntries)[index];
}

const char *sdMp3ModeName()
{
    switch (mp3PlayMode)
    {
    case SdMp3RepeatOne:
        return "Repeat 1";
    case SdMp3RepeatAll:
        return "All";
    case SdMp3Shuffle:
        return "Shuffle";
    default:
        return "Continue";
    }
}

bool selectNextSdMp3PlaylistIndex(size_t &nextIndex)
{
    if (g_sdMp3PlaylistPaths.empty())
    {
        return false;
    }

    switch (mp3PlayMode)
    {
    case SdMp3RepeatOne:
        nextIndex = g_sdMp3PlaylistIndex;
        return true;
    case SdMp3Continue:
        if ((g_sdMp3PlaylistIndex + 1) >= g_sdMp3PlaylistPaths.size())
        {
            return false;
        }
        nextIndex = g_sdMp3PlaylistIndex + 1;
        return true;
    case SdMp3RepeatAll:
        nextIndex = (g_sdMp3PlaylistIndex + 1) % g_sdMp3PlaylistPaths.size();
        return true;
    case SdMp3Shuffle:
        if (g_sdMp3PlaylistPaths.size() <= 1)
        {
            nextIndex = g_sdMp3PlaylistIndex;
            return true;
        }
        nextIndex = (g_sdMp3PlaylistIndex + 1 + static_cast<size_t>(random(static_cast<long>(g_sdMp3PlaylistPaths.size() - 1)))) %
                    g_sdMp3PlaylistPaths.size();
        return true;
    default:
        return false;
    }
}

void cycleSdMp3Mode()
{
    mp3PlayMode = (mp3PlayMode + 1) % 4;
    saveDeviceSettings();
    showSectionHeading("PLAY MODE", sdMp3ModeName(), 700);
}

void captureSdMp3ReturnScreen()
{
    if (currentScreen != SCREEN_MP3_PLAYER && currentScreen != SCREEN_MP3_BROWSER)
    {
        g_sdMp3ReturnScreen = currentScreen;
    }
}

bool isSdMp3ScreenVisibleInternal()
{
    return currentScreen == SCREEN_MP3_PLAYER || currentScreen == SCREEN_MP3_BROWSER;
}

void drawTinyPrevIcon(int x, int y, uint16_t color)
{
    dma_display->drawFastVLine(x, y + 1, 5, color);
    dma_display->drawLine(x + 1, y + 3, x + 4, y + 1, color);
    dma_display->drawLine(x + 1, y + 3, x + 4, y + 5, color);
}

void drawTinyNextIcon(int x, int y, uint16_t color)
{
    dma_display->drawFastVLine(x + 4, y + 1, 5, color);
    dma_display->drawLine(x, y + 1, x + 3, y + 3, color);
    dma_display->drawLine(x, y + 5, x + 3, y + 3, color);
}

void drawTinyPlayIcon(int x, int y, uint16_t color)
{
    dma_display->drawLine(x, y + 1, x, y + 5, color);
    dma_display->drawLine(x, y + 1, x + 4, y + 3, color);
    dma_display->drawLine(x, y + 5, x + 4, y + 3, color);
}

void drawTinyStopIcon(int x, int y, uint16_t color)
{
    dma_display->drawRect(x, y + 1, 5, 5, color);
}

void drawTinyFolderIcon(int x, int y, uint16_t color)
{
    dma_display->drawRect(x, y + 2, 7, 4, color);
    dma_display->drawFastHLine(x + 1, y + 1, 3, color);
}

void renderScrollingClip(const String &text,
                         int clipX,
                         int clipY,
                         int clipW,
                         uint16_t color,
                         uint16_t bgColor,
                         int &scrollOffset,
                         unsigned long &lastScrollMs,
                         unsigned long intervalMs)
{
    String value = text;
    if (value.isEmpty())
    {
        value = "--";
    }

    const int textW = getTextWidth(value.c_str());
    const bool needsScroll = textW > clipW;
    if (!needsScroll)
    {
        scrollOffset = 0;
    }
    else
    {
        const unsigned long now = millis();
        if (lastScrollMs == 0 || (now - lastScrollMs) >= intervalMs)
        {
            lastScrollMs = now;
            ++scrollOffset;
            if (scrollOffset > (textW + 8))
            {
                scrollOffset = 0;
            }
        }
    }

    dma_display->fillRect(clipX, clipY - 6, clipW, 8, bgColor);
    dma_display->setTextColor(color);
    dma_display->setCursor(clipX - scrollOffset, clipY);
    dma_display->print(value);
    if (needsScroll)
    {
        dma_display->setCursor(clipX - scrollOffset + textW + 8, clipY);
        dma_display->print(value);
    }
}

void renderScrollingTitleClip(const String &text,
                              int clipX,
                              int clipW,
                              int textY,
                              uint16_t color,
                              uint16_t bgColor,
                              int &scrollOffset,
                              unsigned long &lastScrollMs,
                              unsigned long intervalMs)
{
    String value = text;
    if (value.isEmpty())
    {
        value = "--";
    }

    const int textW = getTextWidth(value.c_str());
    const bool needsScroll = textW > clipW;
    if (!needsScroll)
    {
        scrollOffset = 0;
    }
    else
    {
        const unsigned long now = millis();
        if (lastScrollMs == 0 || (now - lastScrollMs) >= intervalMs)
        {
            lastScrollMs = now;
            ++scrollOffset;
            const int wrapWidth = textW + 10;
            if (scrollOffset >= wrapWidth)
            {
                scrollOffset = 0;
            }
        }
    }

    dma_display->fillRect(clipX, 0, clipW, 8, bgColor);
    dma_display->setTextColor(color);
    dma_display->setCursor(clipX - scrollOffset, textY);
    dma_display->print(value);
    if (needsScroll)
    {
        dma_display->setCursor(clipX - scrollOffset + textW + 10, textY);
        dma_display->print(value);
    }
}

void renderCompactBrowserClip(const String &text,
                              int clipX,
                              int rowTop,
                              int clipW,
                              uint16_t color,
                              uint16_t bgColor,
                              int &scrollOffset,
                              unsigned long &lastScrollMs,
                              unsigned long intervalMs)
{
    String value = text;
    if (value.isEmpty())
    {
        value = "--";
    }

    const int textW = getTextWidth(value.c_str());
    const bool needsScroll = textW > clipW;
    if (!needsScroll)
    {
        scrollOffset = 0;
    }
    else
    {
        const unsigned long now = millis();
        if (lastScrollMs == 0 || (now - lastScrollMs) >= intervalMs)
        {
            lastScrollMs = now;
            ++scrollOffset;
            const int wrapWidth = textW + 8;
            if (scrollOffset >= wrapWidth)
            {
                scrollOffset = 0;
            }
        }
    }

    const int clearX = max(0, clipX - 1);
    const int clearRight = min(PANEL_RES_X, clipX + clipW + 1);
    dma_display->fillRect(clearX, rowTop, max(0, clearRight - clearX), kSdMp3BrowserRowHeight, bgColor);
    dma_display->setTextColor(color);
    dma_display->setCursor(clipX - scrollOffset, rowTop + 1);
    dma_display->print(value);
    if (needsScroll)
    {
        dma_display->setCursor(clipX - scrollOffset + textW + 8, rowTop + 1);
        dma_display->print(value);
    }
}

void drawMp3SceneTime(int x, int y, uint32_t ms, uint16_t color, bool rightAlign = false)
{
    const uint32_t totalSeconds = ms / 1000UL;
    const int minutes = static_cast<int>(min<uint32_t>(99UL, totalSeconds / 60UL));
    const int seconds = static_cast<int>(totalSeconds % 60UL);

    wxv::seg7::Metrics metrics;
    metrics.digitWidth = 3;
    metrics.digitHeight = 5;
    metrics.colonWidth = 1;
    metrics.spacing = 1;

    const int width = wxv::seg7::measureTime(minutes, seconds, true, 1, &metrics);
    const int drawX = rightAlign ? (x - width) : x;
    wxv::seg7::drawTime(drawX, y, minutes, seconds, true, color, 1, &metrics, true);
}

int measureMp3SceneTime(uint32_t ms)
{
    const uint32_t totalSeconds = ms / 1000UL;
    const int minutes = static_cast<int>(min<uint32_t>(99UL, totalSeconds / 60UL));
    const int seconds = static_cast<int>(totalSeconds % 60UL);

    wxv::seg7::Metrics metrics;
    metrics.digitWidth = 3;
    metrics.digitHeight = 5;
    metrics.colonWidth = 1;
    metrics.spacing = 1;
    return wxv::seg7::measureTime(minutes, seconds, true, 1, &metrics);
}

int measureMp3VolumeText(int volumePercent)
{
    wxv::seg7::Metrics metrics;
    metrics.digitWidth = 3;
    metrics.digitHeight = 5;
    metrics.colonWidth = 1;
    metrics.spacing = 1;

    const String text = String(constrain(volumePercent, 0, 100));
    int width = 0;
    for (size_t i = 0; i < text.length(); ++i)
    {
        width += metrics.digitWidth;
        if (i + 1 < text.length())
        {
            width += metrics.spacing;
        }
    }

    return width;
}

void drawMp3VolumeText(int centerX, int y, int volumePercent, uint16_t color)
{
    wxv::seg7::Metrics metrics;
    metrics.digitWidth = 3;
    metrics.digitHeight = 5;
    metrics.colonWidth = 1;
    metrics.spacing = 1;

    const String text = String(constrain(volumePercent, 0, 100));
    int drawX = centerX - (measureMp3VolumeText(volumePercent) / 2);
    for (size_t i = 0; i < text.length(); ++i)
    {
        wxv::seg7::drawDigit(drawX, y, text.charAt(i), color, 1, metrics);
        drawX += metrics.digitWidth;
        if (i + 1 < text.length())
        {
            drawX += metrics.spacing;
        }
    }

}

int measureCompactSeg7Text(const String &text, const wxv::seg7::Metrics &metrics)
{
    int width = 0;
    for (size_t i = 0; i < text.length(); ++i)
    {
        const char c = text.charAt(i);
        if ((c >= '0' && c <= '9') || c == 'A' || c == 'P')
        {
            width += metrics.digitWidth;
        }
        else if (c == '/')
        {
            width += 3;
        }
        else if (c == ':')
        {
            width += metrics.colonWidth;
        }
        else if (c == ' ')
        {
            width += 2;
        }
        else
        {
            continue;
        }

        if (i + 1 < text.length())
        {
            width += metrics.spacing;
        }
    }
    return width;
}

void drawCompactSeg7Text(int x, int y, const String &text, uint16_t color, bool rightAlign = false)
{
    wxv::seg7::Metrics metrics;
    metrics.digitWidth = 3;
    metrics.digitHeight = 5;
    metrics.colonWidth = 1;
    metrics.spacing = 1;

    int drawX = x;
    if (rightAlign)
    {
        drawX -= measureCompactSeg7Text(text, metrics);
    }

    for (size_t i = 0; i < text.length(); ++i)
    {
        const char c = text.charAt(i);
        if ((c >= '0' && c <= '9') || c == 'A' || c == 'P')
        {
            wxv::seg7::drawDigit(drawX, y, c, color, 1, metrics);
            drawX += metrics.digitWidth;
        }
        else if (c == '/')
        {
            dma_display->drawLine(drawX, y + metrics.digitHeight - 1, drawX + 2, y, color);
            drawX += 3;
        }
        else if (c == ':')
        {
            wxv::seg7::drawColon(drawX, y, color, 1, metrics);
            drawX += metrics.colonWidth;
        }
        else if (c == ' ')
        {
            drawX += 2;
        }
        else
        {
            continue;
        }

        if (i + 1 < text.length())
        {
            drawX += metrics.spacing;
        }
    }
}

int measureCompactInfoTextWidth(const String &text)
{
    wxv::seg7::Metrics metrics;
    metrics.digitWidth = 3;
    metrics.digitHeight = 5;
    metrics.colonWidth = 1;
    metrics.spacing = 1;

    int width = 0;
    for (size_t i = 0; i < text.length(); ++i)
    {
        const char c = text.charAt(i);
        if ((c >= '0' && c <= '9') || c == 'A' || c == 'P')
        {
            width += metrics.digitWidth;
        }
        else if (c == '/')
        {
            width += 3;
        }
        else if (c == ':')
        {
            width += metrics.colonWidth + 1;
        }
        else if (c == ' ')
        {
            width += 2;
        }
        else
        {
            continue;
        }

        if (i + 1 < text.length())
        {
            width += metrics.spacing;
        }
    }

    return width;
}

void drawCompactInfoText(int x, int y, const String &text, uint16_t color, bool rightAlign = false)
{
    wxv::seg7::Metrics metrics;
    metrics.digitWidth = 3;
    metrics.digitHeight = 5;
    metrics.colonWidth = 1;
    metrics.spacing = 1;

    int drawX = x;
    if (rightAlign)
    {
        drawX -= measureCompactInfoTextWidth(text);
    }

    for (size_t i = 0; i < text.length(); ++i)
    {
        const char c = text.charAt(i);
        if ((c >= '0' && c <= '9') || c == 'A' || c == 'P')
        {
            wxv::seg7::drawDigit(drawX, y, c, color, 1, metrics);
            drawX += metrics.digitWidth;
        }
        else if (c == '/')
        {
            dma_display->drawLine(drawX, y + metrics.digitHeight - 1, drawX + 2, y, color);
            drawX += 3;
        }
        else if (c == ':')
        {
            wxv::seg7::drawColon(drawX, y, color, 1, metrics);
            drawX += metrics.colonWidth + 1;
        }
        else if (c == ' ')
        {
            drawX += 2;
        }
        else
        {
            continue;
        }

        if (i + 1 < text.length())
        {
            drawX += metrics.spacing;
        }
    }
}

void drawSdMp3BrowserLoadingScreen(bool force)
{
    if (!g_sdMp3BrowserLoadingActive)
    {
        return;
    }

    const unsigned long now = millis();
    if (!force && (now - g_sdMp3BrowserLoadLastDrawMs) < 80UL)
    {
        return;
    }
    g_sdMp3BrowserLoadLastDrawMs = now;

    const uint16_t accent = mp3AccentColor();
    const String folderName = g_sdMp3BrowserLoadingPath.isEmpty()
                                  ? String("mSD")
                                  : mp3DisplayName(g_sdMp3BrowserLoadingPath);
    const uint8_t dotCount = static_cast<uint8_t>((now / 350UL) % 4UL);
    String loadingTitle("Scanning");
    for (uint8_t i = 0; i < dotCount; ++i)
    {
        loadingTitle += '.';
    }
    const String itemCountText = String(static_cast<int>(g_sdMp3BrowserLoadingItems));
    const uint32_t elapsedMs = now - g_sdMp3BrowserLoadStartMs;
    const int timerX = 2;
    const int countWidth = measureCompactSeg7Text(itemCountText, wxv::seg7::Metrics{3, 5, 1, 1});
    const int badgeW = countWidth + 6;
    const int badgeX = PANEL_RES_X - badgeW - 1;
    const int folderRowY = 8;
    const int sweepY = 16;
    const int sweepH = 3;
    const int sweepInnerX = 2;
    const int sweepInnerW = PANEL_RES_X - 4;
    const int bottomRowY = 24;

    dma_display->fillScreen(ui_theme::mp3Background());
    dma_display->setTextWrap(false);
    dma_display->fillRect(0, 0, PANEL_RES_X, 8, ui_theme::mp3TitleBg());
    dma_display->drawFastHLine(0, 7, PANEL_RES_X, ui_theme::mp3TitleUnderline());
    dma_display->setTextColor(ui_theme::mp3TitleFg());
    dma_display->setCursor(1, 0);
    dma_display->print(loadingTitle);

    dma_display->fillRect(0, folderRowY, PANEL_RES_X, 8, ui_theme::mp3ProgressBg());
    dma_display->drawFastHLine(1, folderRowY + 7, PANEL_RES_X - 2, ui_theme::mp3VizFrame());
    renderCompactBrowserClip(folderName, 2, folderRowY, PANEL_RES_X - 4,
                             ui_theme::mp3BrowserText(), ui_theme::mp3ProgressBg(),
                             g_sdMp3LoadingScroll, g_sdMp3LastLoadingScrollMs, 140UL);

    dma_display->fillRect(0, sweepY, PANEL_RES_X, 8, ui_theme::mp3Background());
    dma_display->fillRect(sweepInnerX, sweepY + 2, sweepInnerW, sweepH, ui_theme::mp3VizBg());
    const int sweepW = min(16, max(10, sweepInnerW / 4));
    const int sweepRange = sweepInnerW + sweepW;
    const int sweepOffset = static_cast<int>((now / 60UL) % static_cast<unsigned long>(max(1, sweepRange))) - sweepW;
    const int drawX = max(sweepInnerX, sweepInnerX + sweepOffset);
    const int clipRight = min(sweepInnerX + sweepInnerW, sweepInnerX + sweepOffset + sweepW);
    if (clipRight > drawX)
    {
        dma_display->fillRect(drawX, sweepY + 2, clipRight - drawX, sweepH, accent);
    }
    dma_display->drawRect(sweepInnerX - 1, sweepY + 1, sweepInnerW + 2, sweepH + 2, ui_theme::mp3VizFrame());

    dma_display->fillRect(0, bottomRowY, PANEL_RES_X, 8, ui_theme::mp3Background());
    drawMp3SceneTime(timerX, bottomRowY + 1, elapsedMs, accent, false);
    dma_display->fillRect(badgeX, bottomRowY, badgeW, 7, ui_theme::mp3ProgressBg());
    dma_display->drawRect(badgeX, bottomRowY, badgeW, 7, ui_theme::mp3VizFrame());
    drawCompactSeg7Text(PANEL_RES_X - 4, bottomRowY + 1, itemCountText, ui_theme::mp3TimeText(), true);
}

void beginSdMp3BrowserLoadingUi(const String &path)
{
    g_sdMp3BrowserLoadingActive = true;
    g_sdMp3BrowserLoadStartMs = millis();
    g_sdMp3BrowserLoadLastDrawMs = 0;
    g_sdMp3BrowserLoadingPath = path;
    g_sdMp3BrowserLoadingItems = 0;
    g_sdMp3LoadingScroll = 0;
    g_sdMp3LastLoadingScrollMs = 0;
    drawSdMp3BrowserLoadingScreen(true);
}

void updateSdMp3BrowserLoadingUi(size_t itemCount, bool force)
{
    if (!g_sdMp3BrowserLoadingActive)
    {
        return;
    }
    g_sdMp3BrowserLoadingItems = itemCount;
    drawSdMp3BrowserLoadingScreen(force);
    yield();
}

void endSdMp3BrowserLoadingUi()
{
    g_sdMp3BrowserLoadingActive = false;
    g_sdMp3BrowserLoadStartMs = 0;
    g_sdMp3BrowserLoadLastDrawMs = 0;
    g_sdMp3BrowserLoadingPath = String();
    g_sdMp3BrowserLoadingItems = 0;
    g_sdMp3LastLoadingScrollMs = 0;
    g_sdMp3LoadingScroll = 0;
}

void drawMp3Visualization(const wxv::audio::SdMp3PlaybackState &state, uint16_t accent, int frameY, int frameH)
{
    static constexpr int kVizX = 2;
    static constexpr int kBars = static_cast<int>(wxv::audio::kSdMp3VisualizerBandCount);
    static constexpr int kGap = 1;
    static constexpr int kBarW = 4;
    const int innerY = frameY + 1;
    const int innerH = max(4, frameH - 2);

    const uint16_t trackBg = ui_theme::mp3ProgressBg();
    const uint16_t trackBorder = ui_theme::mp3VizFrame();
    dma_display->fillRect(1, frameY, PANEL_RES_X - 2, frameH, trackBg);
    dma_display->drawRect(1, frameY, PANEL_RES_X - 2, frameH, trackBorder);

    const bool startupHold = state.active && state.frameCount < 96U;

    for (int i = 0; i < kBars; ++i)
    {
        const int x = kVizX + i * (kBarW + kGap);
        const uint8_t level = startupHold ? 0U : state.vizLevels[i];
        const uint8_t peak = startupHold ? 0U : state.vizPeaks[i];
        dma_display->fillRect(x, innerY, kBarW, innerH, ui_theme::mp3VizBg());
        const int height = constrain((static_cast<int>(level) * innerH + 99) / 100, 0, innerH);
        if (height > 0)
        {
            const int fillTop = innerY + (innerH - height);
            for (int yy = fillTop; yy < innerY + innerH; ++yy)
            {
                uint16_t barColor = ui_theme::mp3VizBarLow();
                if (yy <= innerY + 1)
                {
                    barColor = ui_theme::mp3VizBarHigh();
                }
                else if (yy <= innerY + 3)
                {
                    barColor = ui_theme::mp3VizBarMid();
                }
                dma_display->drawFastHLine(x, yy, kBarW, barColor);
            }
        }

        const int peakHeight = constrain((static_cast<int>(peak) * innerH + 99) / 100, 0, innerH);
        if (peakHeight > 0)
        {
            const int peakY = innerY + (innerH - peakHeight);
            dma_display->drawFastHLine(x, peakY, kBarW, ui_theme::mp3VizPeak());
        }
    }
}

void drawMp3LoadingVisualization(int frameY, int frameH)
{
    static constexpr int kVizX = 2;
    static constexpr int kBars = 10;
    static constexpr int kGap = 1;
    static constexpr int kBarW = 5;
    const uint16_t trackBg = ui_theme::mp3ProgressBg();
    const uint16_t trackBorder = ui_theme::mp3VizFrame();
    const uint16_t baseColor = ui_theme::mp3VizBg();
    const uint16_t midColor = ui_theme::mp3VizBarMid();
    const uint16_t highColor = ui_theme::mp3VizBarHigh();
    const uint16_t peakColor = ui_theme::mp3VizPeak();
    dma_display->fillRect(1, frameY, PANEL_RES_X - 2, frameH, trackBg);
    dma_display->drawRect(1, frameY, PANEL_RES_X - 2, frameH, trackBorder);

    const unsigned long now = millis();
    const int innerY = frameY + 1;
    const int innerH = max(4, frameH - 2);
    const uint8_t pulse = static_cast<uint8_t>((now / 90UL) % 12UL);

    for (int i = 0; i < kBars; ++i)
    {
        const int x = kVizX + i * (kBarW + kGap);
        dma_display->fillRect(x, innerY, kBarW, innerH, baseColor);

        const uint8_t phase = static_cast<uint8_t>((pulse + static_cast<uint8_t>(i * 2)) % 12U);
        const uint8_t mirrored = (phase <= 6U) ? phase : static_cast<uint8_t>(12U - phase);
        const int height = 1 + ((mirrored * max(1, innerH - 1)) / 6);
        const int fillTop = innerY + innerH - height;

        for (int yy = fillTop; yy < innerY + innerH; ++yy)
        {
            const bool topBand = yy <= fillTop + 1;
            dma_display->drawFastHLine(x, yy, kBarW, topBand ? highColor : midColor);
        }

        if (height >= 2)
        {
            dma_display->drawFastHLine(x, fillTop, kBarW, peakColor);
        }
    }
}

enum class Mp3ButtonGlyph
{
    None,
    Equalizer,
    PlayMode,
    Play,
    Stop,
    LeftArrow,
    RightArrow,
    VolumeDown,
    VolumeUp,
    SdCard,
    CloseX,
};

struct Mp3ButtonSpec
{
    int width;
    bool cancelStyle;
    Mp3ButtonGlyph glyph;
};

constexpr Mp3ButtonSpec kMp3Buttons[] = {
    {9, false, Mp3ButtonGlyph::Equalizer},
    {9, false, Mp3ButtonGlyph::LeftArrow},
    {12, false, Mp3ButtonGlyph::Play},
    {9, false, Mp3ButtonGlyph::RightArrow},
    {9, false, Mp3ButtonGlyph::VolumeDown},
    {9, false, Mp3ButtonGlyph::VolumeUp},
    {10, false, Mp3ButtonGlyph::SdCard},
    {10, false, Mp3ButtonGlyph::PlayMode},
    {10, true, Mp3ButtonGlyph::CloseX},
};
constexpr size_t kMp3ButtonCount = sizeof(kMp3Buttons) / sizeof(kMp3Buttons[0]);

bool isMp3ButtonBarActive()
{
    return (currentScreen == SCREEN_MP3_BROWSER) ? g_sdMp3BrowserButtonsActive : g_sdMp3PlayerButtonsActive;
}

void armSdMp3PlaybackControlsInternal()
{
    g_sdMp3PlaybackUiActive = true;
    g_sdMp3PlayerButtonsActive = true;
    if (g_sdMp3ButtonSel < 0)
    {
        g_sdMp3ButtonSel = 2;
    }
}

void setMp3ButtonBarActive(bool active)
{
    if (currentScreen == SCREEN_MP3_BROWSER)
    {
        g_sdMp3BrowserButtonsActive = active;
    }
    else
    {
        g_sdMp3PlayerButtonsActive = active;
    }
}

void focusMp3Button(int index)
{
    if (index < 0)
    {
        index = 0;
    }
    if (index >= static_cast<int>(kMp3ButtonCount))
    {
        index = static_cast<int>(kMp3ButtonCount) - 1;
    }
    g_sdMp3ButtonSel = index;
    setMp3ButtonBarActive(true);
}

void ensureMp3ButtonVisible()
{
    if (g_sdMp3ButtonSel < 0)
    {
        g_sdMp3ButtonScroll = 0;
        return;
    }

    static constexpr int kGap = 1;
    int x = 0;
    for (size_t i = 0; i < kMp3ButtonCount; ++i)
    {
        const int startX = x;
        const int endX = x + kMp3Buttons[i].width;
        if (static_cast<int>(i) == g_sdMp3ButtonSel)
        {
            if (startX - g_sdMp3ButtonScroll < 0)
            {
                g_sdMp3ButtonScroll = startX;
            }
            else if (endX - g_sdMp3ButtonScroll > PANEL_RES_X)
            {
                g_sdMp3ButtonScroll = endX - PANEL_RES_X;
            }
            break;
        }
        x += kMp3Buttons[i].width + kGap;
    }

    int totalWidth = 0;
    for (size_t i = 0; i < kMp3ButtonCount; ++i)
    {
        totalWidth += kMp3Buttons[i].width;
        if (i + 1 < kMp3ButtonCount)
        {
            totalWidth += kGap;
        }
    }
    const int maxScroll = max(0, totalWidth - PANEL_RES_X);
    if (g_sdMp3ButtonScroll < 0)
    {
        g_sdMp3ButtonScroll = 0;
    }
    if (g_sdMp3ButtonScroll > maxScroll)
    {
        g_sdMp3ButtonScroll = maxScroll;
    }
}

void drawThemedMp3Button(int x, int y, int w, const char *label, bool highlighted,
                         bool cancelStyle = false, Mp3ButtonGlyph glyph = Mp3ButtonGlyph::None)
{
    const uint16_t fill = cancelStyle
                              ? (highlighted ? ui_theme::mp3ButtonCancelSelBg() : ui_theme::mp3ButtonCancelBg())
                              : (highlighted ? ui_theme::mp3ButtonSelBg() : ui_theme::mp3ButtonBg());
    const uint16_t border = cancelStyle ? ui_theme::mp3ButtonCancelBorder() : ui_theme::mp3ButtonBorder();
    const uint16_t textColor = cancelStyle
                                   ? ui_theme::mp3ButtonCancelFg()
                                   : (highlighted ? ui_theme::mp3ButtonSelFg() : ui_theme::mp3ButtonFg());

    dma_display->fillRect(x, y, w, 8, fill);
    dma_display->drawRect(x, y, w, 8, border);

    if (glyph == Mp3ButtonGlyph::LeftArrow)
    {
        const int midY = y + 4;
        const int right = x + w - 3;
        const int left = x;
        dma_display->drawLine(right, midY, left + 2, midY, textColor);
        dma_display->drawLine(left + 2, midY, left + 4, midY - 2, textColor);
        dma_display->drawLine(left + 3, midY, left + 4, midY + 2, textColor);
        return;
    }

    if (glyph == Mp3ButtonGlyph::RightArrow)
    {
        const int midY = y + 4;
        const int left = x + 2;
        const int right = x + w - 3;
        dma_display->drawLine(left, midY, right, midY, textColor);
        dma_display->drawLine(right, midY, right - 2, midY - 2, textColor);
        dma_display->drawLine(right, midY, right - 2, midY + 2, textColor);
        return;
    }

    if (glyph == Mp3ButtonGlyph::Play)
    {
        const int left = x + max(2, (w - 4) / 2);
        const int top = y + 2;
        const int midY = y + 4;
        const int bottom = y + 6;
        dma_display->drawLine(left, top, left, bottom, textColor);
        dma_display->drawLine(left, top, left + 4, midY, textColor);
        dma_display->drawLine(left, bottom, left + 4, midY, textColor);
        return;
    }

    if (glyph == Mp3ButtonGlyph::Stop)
    {
        const int size = 4;
        const int left = x + max(2, (w - size) / 2);
        dma_display->drawRect(left, y + 2, size, size, textColor);
        return;
    }

    if (glyph == Mp3ButtonGlyph::Equalizer)
    {
        const int barX[3] = {x + 2, x + 4, x + 6};
        const int topY[3] = {y + 3, y + 2, y + 4};
        const int heights[3] = {3, 4, 2};
        for (int i = 0; i < 3; ++i)
        {
            dma_display->drawFastVLine(barX[i], topY[i], heights[i], textColor);
        }
        return;
    }

    if (glyph == Mp3ButtonGlyph::SdCard)
    {
        const int left = x + 2;
        const int top = y + 1;
        dma_display->drawRect(left, top + 1, 6, 5, textColor);
        dma_display->drawFastHLine(left + 1, top, 3, textColor);
        dma_display->drawPixel(left + 4, top + 2, textColor);
        dma_display->drawPixel(left + 4, top + 3, textColor);
        return;
    }

    if (glyph == Mp3ButtonGlyph::PlayMode)
    {
        switch (mp3PlayMode)
        {
        case SdMp3RepeatOne:
            dma_display->drawLine(x + 2, y + 2, x + 6, y + 2, textColor);
            dma_display->drawLine(x + 6, y + 2, x + 4, y + 1, textColor);
            dma_display->drawLine(x + 6, y + 2, x + 4, y + 3, textColor);
            dma_display->drawLine(x + 6, y + 5, x + 2, y + 5, textColor);
            dma_display->drawLine(x + 2, y + 5, x + 4, y + 4, textColor);
            dma_display->drawLine(x + 2, y + 5, x + 4, y + 6, textColor);
            dma_display->drawFastVLine(x + 8, y + 2, 4, textColor);
            break;
        case SdMp3RepeatAll:
            dma_display->drawLine(x + 2, y + 2, x + 7, y + 2, textColor);
            dma_display->drawLine(x + 7, y + 2, x + 5, y + 1, textColor);
            dma_display->drawLine(x + 7, y + 2, x + 5, y + 3, textColor);
            dma_display->drawLine(x + 7, y + 5, x + 2, y + 5, textColor);
            dma_display->drawLine(x + 2, y + 5, x + 4, y + 4, textColor);
            dma_display->drawLine(x + 2, y + 5, x + 4, y + 6, textColor);
            break;
        case SdMp3Shuffle:
            dma_display->drawLine(x + 2, y + 2, x + 7, y + 5, textColor);
            dma_display->drawLine(x + 2, y + 5, x + 4, y + 5, textColor);
            dma_display->drawLine(x + 5, y + 5, x + 7, y + 5, textColor);
            dma_display->drawLine(x + 7, y + 5, x + 5, y + 4, textColor);
            dma_display->drawLine(x + 7, y + 5, x + 5, y + 6, textColor);
            dma_display->drawLine(x + 2, y + 5, x + 4, y + 2, textColor);
            dma_display->drawLine(x + 5, y + 2, x + 7, y + 2, textColor);
            dma_display->drawLine(x + 7, y + 2, x + 5, y + 1, textColor);
            dma_display->drawLine(x + 7, y + 2, x + 5, y + 3, textColor);
            break;
        default:
            dma_display->drawLine(x + 2, y + 4, x + 7, y + 4, textColor);
            dma_display->drawLine(x + 7, y + 4, x + 5, y + 2, textColor);
            dma_display->drawLine(x + 7, y + 4, x + 5, y + 6, textColor);
            break;
        }
        return;
    }

    if (glyph == Mp3ButtonGlyph::VolumeDown)
    {
        const int midY = y + 4;
        dma_display->drawFastHLine(x + 2, midY, 5, textColor);
        return;
    }

    if (glyph == Mp3ButtonGlyph::VolumeUp)
    {
        const int midY = y + 4;
        dma_display->drawFastHLine(x + 2, midY, 5, textColor);
        dma_display->drawFastVLine(x + 4, y + 2, 5, textColor);
        return;
    }

    if (glyph == Mp3ButtonGlyph::CloseX)
    {
        const int left = x + 3;
        const int right = x + w - 4;
        const int top = y + 2;
        const int bottom = y + 5;
        dma_display->drawLine(left, top, right, bottom, textColor);
        dma_display->drawLine(left, bottom, right, top, textColor);
        return;
    }

    dma_display->setTextColor(textColor);
    const int textX = x + max(1, (w - getTextWidth(label)) / 2);
    dma_display->setCursor(textX, y + 1);
    dma_display->print(label);
}

void drawMp3BottomButtonRow(bool browserView, bool playing, int y = 24)
{
    static constexpr int kGap = 1;
    if (y >= PANEL_RES_Y)
    {
        return;
    }
    ensureMp3ButtonVisible();
    dma_display->fillRect(0, y, PANEL_RES_X, max(0, PANEL_RES_Y - y), ui_theme::mp3Background());

    int x = -g_sdMp3ButtonScroll;
    const bool buttonsActive = isMp3ButtonBarActive();
    for (size_t i = 0; i < kMp3ButtonCount; ++i)
    {
        Mp3ButtonGlyph glyph = kMp3Buttons[i].glyph;
        if (i == 2)
        {
            glyph = browserView ? Mp3ButtonGlyph::Play : (playing ? Mp3ButtonGlyph::Stop : Mp3ButtonGlyph::Play);
        }

        if (x < PANEL_RES_X && (x + kMp3Buttons[i].width) > 0)
        {
            drawThemedMp3Button(x, y, kMp3Buttons[i].width, nullptr,
                                buttonsActive && static_cast<int>(i) == g_sdMp3ButtonSel,
                                kMp3Buttons[i].cancelStyle, glyph);
        }
        x += kMp3Buttons[i].width + kGap;
    }
}

void drawMp3CompactInfoRow(int y)
{
    if (y >= PANEL_RES_Y || (y + 7) < 24)
    {
        g_sdMp3CompactInfoRowDrawn = false;
        g_sdMp3CompactInfoRowLastY = -1;
        g_sdMp3CompactInfoRowLastStamp = 0;
        return;
    }

    DateTime localNow;
    if (!getLocalDateTime(localNow))
    {
        localNow = DateTime(2000, 1, 1, 0, 0, 0);
    }

    char dateBuf[16];
    switch (dateFmt)
    {
    case 0:
        snprintf(dateBuf, sizeof(dateBuf), "%02d/%02d/%02d",
                 localNow.year() % 100,
                 localNow.month(),
                 localNow.day());
        break;
    case 2:
        snprintf(dateBuf, sizeof(dateBuf), "%02d/%02d/%02d",
                 localNow.day(),
                 localNow.month(),
                 localNow.year() % 100);
        break;
    case 1:
    default:
        snprintf(dateBuf, sizeof(dateBuf), "%02d/%02d/%02d",
                 localNow.month(),
                 localNow.day(),
                 localNow.year() % 100);
        break;
    }
    const String dateText(dateBuf);

    char timeBuf[16];
    if (units.clock24h)
    {
        snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", localNow.hour(), localNow.minute());
    }
    else
    {
        int hour12 = localNow.hour() % 12;
        if (hour12 == 0)
        {
            hour12 = 12;
        }
        const char meridiem = (localNow.hour() >= 12) ? 'P' : 'A';
        snprintf(timeBuf, sizeof(timeBuf), "%d:%02d %c", hour12, localNow.minute(), meridiem);
    }
    const String timeText(timeBuf);
    const uint32_t renderStamp =
        static_cast<uint32_t>((localNow.year() % 100) * 100000000UL) +
        static_cast<uint32_t>(localNow.month() * 1000000UL) +
        static_cast<uint32_t>(localNow.day() * 10000UL) +
        static_cast<uint32_t>(localNow.hour() * 100UL) +
        static_cast<uint32_t>(localNow.minute()) +
        (static_cast<uint32_t>(units.clock24h ? 1U : 0U) * 1000000000UL) +
        (static_cast<uint32_t>(constrain(dateFmt, 0, 2)) * 1100000000UL);

    if (!g_sdMp3PlayerCompactAnimating &&
        g_sdMp3CompactInfoRowDrawn &&
        g_sdMp3CompactInfoRowLastY == y &&
        g_sdMp3CompactInfoRowLastStamp == renderStamp)
    {
        return;
    }

    const uint16_t panelBg = ui_theme::mp3Background();
    const uint16_t dateBoxBg = ui_theme::mp3TitleBg();
    const uint16_t timeBoxBg = ui_theme::mp3TitleBg();
    const uint16_t dateTextColor = ui_theme::rgb(255, 255, 255);
    const uint16_t timeTextColor = ui_theme::rgb(255, 255, 255);
    dma_display->fillRect(0, y, PANEL_RES_X, 8, panelBg);

    const int dateWidth = measureCompactInfoTextWidth(dateText);
    const int timeWidth = measureCompactInfoTextWidth(timeText);
    const int dateBoxW = min(PANEL_RES_X - 2, dateWidth + 3);
    const int timeBoxW = min(PANEL_RES_X - 2, timeWidth + 3);
    const int timeBoxX = PANEL_RES_X - timeBoxW;
    dma_display->fillRect(0, y + 1, dateBoxW, 7, dateBoxBg);
    dma_display->fillRect(timeBoxX, y + 1, timeBoxW, 7, timeBoxBg);

    drawCompactInfoText(1, y + 2, dateText, dateTextColor, false);
    drawCompactInfoText(PANEL_RES_X - 2, y + 2, timeText, timeTextColor, true);
    g_sdMp3CompactInfoRowDrawn = true;
    g_sdMp3CompactInfoRowLastY = y;
    g_sdMp3CompactInfoRowLastStamp = renderStamp;
}

void adjustSdMp3Volume(int delta)
{
    const int nextVolume = constrain(mp3Volume + delta, 0, 100);
    if (nextVolume != mp3Volume)
    {
        mp3Volume = nextVolume;
        wxv::audio::setSdMp3VolumePercent(mp3Volume);
        g_sdMp3VolumeDirty = true;
    }
    g_sdMp3DisplayedVolumePercent = mp3Volume;
    g_sdMp3OverlayMode = SdMp3OverlayMode::Volume;
    g_sdMp3VolumeDisplayUntilMs = millis() + 5000UL;
}

void showSdMp3ActionOverlay(const char *label)
{
    if (label == nullptr || label[0] == '\0')
    {
        return;
    }

    strncpy(g_sdMp3OverlayAction, label, sizeof(g_sdMp3OverlayAction) - 1);
    g_sdMp3OverlayAction[sizeof(g_sdMp3OverlayAction) - 1] = '\0';
    g_sdMp3OverlayMode = SdMp3OverlayMode::Action;
    g_sdMp3VolumeDisplayUntilMs = millis() + 1800UL;
}

void executeMp3ButtonAction()
{
    const bool stayInPlayerControls = (currentScreen == SCREEN_MP3_PLAYER && g_sdMp3PlaybackUiActive && g_sdMp3PlayerButtonsActive);

    switch (g_sdMp3ButtonSel)
    {
    case 0:
        queueTemporaryAlertHeading("EQUALIZER", 700, 0x45510000UL + static_cast<uint32_t>(wxv::audio::cycleSdMp3EqPreset()),
                                   wxv::audio::sdMp3EqPresetName(wxv::audio::sdMp3EqPreset()));
        break;
    case 1:
        if (currentScreen == SCREEN_MP3_BROWSER)
        {
            if (g_sdMp3BrowserCount > 0)
            {
                g_currentSdMp3Index = (g_currentSdMp3Index == 0) ? (g_sdMp3BrowserCount - 1) : (g_currentSdMp3Index - 1);
                g_sdMp3Page = g_currentSdMp3Index / kSdMp3BrowserVisibleRows;
                saveSdMp3BrowserViewState(g_sdMp3BrowserPath);
            }
        }
        else if (!g_sdMp3PlaylistPaths.empty())
        {
            wxv::audio::stopSdMp3();
            const size_t nextIndex = (g_sdMp3PlaylistIndex == 0) ? (g_sdMp3PlaylistPaths.size() - 1) : (g_sdMp3PlaylistIndex - 1);
            startPlaybackFromPlaylistIndex(nextIndex, !stayInPlayerControls);
            return;
        }
        break;
    case 2:
        if (currentScreen == SCREEN_MP3_BROWSER)
        {
            if (g_sdMp3BrowserCount > 0)
            {
                startSelectedSdMp3Playback();
                return;
            }
        }
        else
        {
            if (wxv::audio::isSdMp3Active())
            {
                wxv::audio::stopSdMp3();
            }
            else
            {
                if (!g_sdMp3PlaylistPaths.empty())
                {
                    startPlaybackFromPlaylistIndex(g_sdMp3PlaylistIndex, !stayInPlayerControls);
                }
                else
                {
                    const String selectedPath = g_selectedSdMp3Path;
                    const String parentPath = browserParentPath(selectedPath);
                    if (buildSdMp3PlaylistFromCurrentFolder(parentPath, selectedPath) ||
                        buildSdMp3SingleTrackPlaylist(selectedPath))
                    {
                        startPlaybackFromPlaylistIndex(g_sdMp3PlaylistIndex, !stayInPlayerControls);
                    }
                    else
                    {
                        startPlaybackForCurrentSelection();
                    }
                }
                return;
            }
        }
        break;
    case 3:
        if (currentScreen == SCREEN_MP3_BROWSER)
        {
            if (g_sdMp3BrowserCount > 0)
            {
                g_currentSdMp3Index = (g_currentSdMp3Index + 1) % g_sdMp3BrowserCount;
                g_sdMp3Page = g_currentSdMp3Index / kSdMp3BrowserVisibleRows;
                saveSdMp3BrowserViewState(g_sdMp3BrowserPath);
            }
        }
        else if (!g_sdMp3PlaylistPaths.empty())
        {
            wxv::audio::stopSdMp3();
            startPlaybackFromPlaylistIndex((g_sdMp3PlaylistIndex + 1) % g_sdMp3PlaylistPaths.size(), !stayInPlayerControls);
            return;
        }
        break;
    case 4:
        adjustSdMp3Volume(-1);
        break;
    case 5:
        adjustSdMp3Volume(+1);
        break;
    case 6:
        if (currentScreen == SCREEN_MP3_BROWSER)
        {
            if (wxv::audio::isSdMp3Active())
            {
                showSdMp3PlaybackModal();
                return;
            }
            g_sdMp3ListLoaded = false;
            g_sdMp3BrowserCount = 0;
            beginSdMp3ListLoad();
            return;
        }
        beginSdMp3ListLoad();
        return;
    case 7:
        cycleSdMp3Mode();
        return;
    case 8:
        if (currentScreen == SCREEN_MP3_BROWSER && wxv::audio::isSdMp3Active())
        {
            showSdMp3PlaybackModal();
            return;
        }
        closeSdMp3PlaybackUi(false);
        return;
    default:
        break;
    }

    if (!isSectionHeadingActive() && !isTemporaryAlertActive())
    {
        renderSdMp3App(true);
    }
}

void drawSdMp3BrowserAppScreen()
{
    dma_display->fillScreen(ui_theme::mp3Background());
    dma_display->setTextWrap(false);

    const uint16_t accent = mp3AccentColor();
    const uint16_t listBg = ui_theme::mp3Background();
    const uint16_t rowDivider = ui_theme::mp3BrowserRowDivider();
    const uint16_t selectedRowBg = ui_theme::mp3ProgressBg();
    dma_display->fillRect(0, 0, PANEL_RES_X, 8, ui_theme::mp3TitleBg());
    dma_display->drawFastHLine(0, 7, PANEL_RES_X, ui_theme::mp3TitleUnderline());
    dma_display->setTextColor(ui_theme::mp3TitleFg());
    dma_display->setCursor(1, 0);
    dma_display->print("Files");
    const bool closeSelected = g_sdMp3BrowserFocus == SdMp3BrowserFocus::Close;
    drawThemedMp3Button(PANEL_RES_X - 10, 0, 10, nullptr,
                        closeSelected,
                        closeSelected, Mp3ButtonGlyph::CloseX);

    const size_t pageCount = max<size_t>(1, (g_sdMp3BrowserCount + (kSdMp3BrowserVisibleRows - 1)) / kSdMp3BrowserVisibleRows);
    const size_t page = min(g_sdMp3Page, pageCount - 1);
    const size_t start = page * kSdMp3BrowserVisibleRows;
    const size_t end = min(start + kSdMp3BrowserVisibleRows, g_sdMp3BrowserCount);
    String browserScrollKey = String(static_cast<int>(g_currentSdMp3Index)) + ":" + String(static_cast<int>(g_sdMp3BrowserFocus));
    if (const SdMp3BrowserEntry *selectedEntry = sdMp3BrowserEntryAt(g_currentSdMp3Index))
    {
        browserScrollKey += ":";
        browserScrollKey += selectedEntry->path;
    }
    if (g_sdMp3BrowserScrollKey != browserScrollKey)
    {
        g_sdMp3BrowserScrollKey = browserScrollKey;
        g_sdMp3BrowserScroll = 0;
        g_sdMp3LastBrowserScrollMs = 0;
    }

    const String pager = String(static_cast<int>(page + 1)) + "/" + String(static_cast<int>(pageCount));
    drawCompactSeg7Text(PANEL_RES_X - 12, 1, pager, accent, true);

    if (g_sdMp3BrowserCount == 0)
    {
        dma_display->setTextColor(accent);
        dma_display->setCursor(11, 16);
        dma_display->print("No files");
        return;
    }

    for (size_t row = 0; row < kSdMp3BrowserVisibleRows; ++row)
    {
        const int rowTop = 8 + static_cast<int>(row) * kSdMp3BrowserRowHeight;
        const int y = rowTop + 1;
        const size_t index = start + row;
        const bool inRange = index < end;
        const SdMp3BrowserEntry *entry = inRange ? sdMp3BrowserEntryAt(index) : nullptr;
        const bool selectedItem = inRange && index == g_currentSdMp3Index &&
                                  g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListItem;
        const bool selectedPlay = inRange && index == g_currentSdMp3Index &&
                                  g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListPlay;
        const bool selectedRow = selectedItem || selectedPlay;
        dma_display->fillRect(0, rowTop, PANEL_RES_X, kSdMp3BrowserRowHeight, selectedRow ? selectedRowBg : listBg);
        if (row > 0)
        {
            dma_display->drawFastHLine(2, rowTop, PANEL_RES_X - 4, rowDivider);
        }
        dma_display->setTextColor(selectedItem ? accent : ui_theme::mp3BrowserText());
        dma_display->setCursor(1, y);
        if (!inRange)
        {
            continue;
        }

        const bool currentlyPlaying = isSdMp3PlaybackRunning() &&
                                      !g_selectedSdMp3Path.isEmpty() &&
                                      g_selectedSdMp3Path.equals(entry->path);
        const uint16_t rowFg = selectedItem ? accent : ui_theme::mp3BrowserText();
        const uint16_t rowBg = selectedRow ? selectedRowBg : listBg;
        const uint16_t iconFg = entry->isDir
                                    ? (selectedRow ? accent : ui_theme::mp3BrowserDirIcon())
                                    : rowFg;
        const int fileMarkerX = 2;
        const int fileTextX = currentlyPlaying ? 8 : 2;
        const int fileTextW = currentlyPlaying ? 44 : 50;

        if (entry->isDir)
        {
            drawTinyFolderIcon(2, rowTop + 1, iconFg);
        }
        else if (currentlyPlaying)
        {
            dma_display->setTextColor(accent);
            dma_display->setCursor(fileMarkerX, y);
            dma_display->print(">");
        }

        String label = String(entry->label);
        if (selectedItem)
        {
            const int textClipX = entry->isDir ? 11 : fileTextX;
            const int textClipW = entry->isDir ? 40 : fileTextW;
            renderCompactBrowserClip(label, textClipX, rowTop, textClipW,
                                     rowFg, rowBg, g_sdMp3BrowserScroll, g_sdMp3LastBrowserScrollMs, 140UL);
            if (entry->isDir)
            {
                drawTinyFolderIcon(2, rowTop + 1, iconFg);
            }
        }
        else
        {
            if (label.length() > (entry->isDir ? 7 : (currentlyPlaying ? 7 : 8)))
            {
                label = label.substring(0, entry->isDir ? 7 : (currentlyPlaying ? 7 : 8));
            }
            dma_display->setTextColor(selectedRow ? accent : rowFg);
            dma_display->setCursor(entry->isDir ? 11 : fileTextX, y);
            dma_display->print(label);
        }

        if (entry->playable)
        {
            if (selectedPlay)
            {
                dma_display->fillRect(53, rowTop + 1, 10, kSdMp3BrowserRowHeight - 2, accent);
                dma_display->drawRect(53, rowTop, 10, kSdMp3BrowserRowHeight, ui_theme::mp3BrowserText());
            }
            else
            {
                dma_display->fillRect(53, rowTop + 1, 10, kSdMp3BrowserRowHeight - 2,
                                      selectedRow ? listBg : ui_theme::mp3BrowserPlayBg());
                dma_display->drawRect(53, rowTop, 10, kSdMp3BrowserRowHeight,
                                      selectedRow ? accent : rowDivider);
            }
            drawTinyPlayIcon(56, rowTop + 1, selectedPlay ? ui_theme::mp3Background() : ui_theme::mp3BrowserPlayFg());
        }
    }
}

void drawSdMp3PlayerAppScreen()
{
    if (!g_sdMp3PlayerStaticDrawn)
    {
        dma_display->fillScreen(ui_theme::mp3Background());
        g_sdMp3PlayerStaticDrawn = true;
    }
    dma_display->setTextWrap(false);

    const uint16_t accent = mp3AccentColor();
    const wxv::audio::SdMp3PlaybackState state = wxv::audio::getSdMp3PlaybackState();
    const String title = currentSdMp3Title();
    const String progressPath = (state.path != nullptr) ? String(state.path) : String();
    uint32_t elapsedMs = 0;
    uint32_t totalMs = 0;
    resolveSdMp3DisplayTimes(state, elapsedMs, totalMs);
    updateSdMp3PlayerUiState(state, elapsedMs, totalMs);
    elapsedMs = g_sdMp3PlayerUiElapsedMs;
    totalMs = g_sdMp3PlayerUiTotalMs;
    const uint16_t compactPermille = currentSdMp3CompactPermille();
    const uint16_t buttonPermille = compactButtonPermille(compactPermille);
    const uint16_t infoPermille = compactInfoPermille(compactPermille);
    if (g_sdMp3ProgressTrackPath != progressPath)
    {
        g_sdMp3ProgressTrackPath = progressPath;
        g_sdMp3ProgressReadySinceMs = 0;
    }

    dma_display->fillRect(0, 0, PANEL_RES_X, 8, ui_theme::mp3TitleBg());
    dma_display->drawFastHLine(2, 7, PANEL_RES_X - 4, ui_theme::mp3TitleUnderline());
    renderScrollingTitleClip(title, 2, PANEL_RES_X - 4, 0,
                             ui_theme::mp3TitleFg(), ui_theme::mp3TitleBg(),
                             g_sdMp3TitleScroll, g_sdMp3LastTitleScrollMs, 60UL);

    const int vizFrameY = 8;
    const int vizFrameH = 8;
    const int compactTimeOffset = static_cast<int>((1U * infoPermille + 999U) / 1000U);
    const int compactProgressOffset = static_cast<int>((2U * infoPermille + 999U) / 1000U);
    const int timeTop = 16 + compactTimeOffset;
    const int progressY = 21 + compactProgressOffset;
    const int buttonY = 24 + compactButtonBarOffset(buttonPermille);
    const int infoY = 32 - static_cast<int>((8U * infoPermille + 999U) / 1000U);
    const bool compactVisible = buttonPermille > 0U || infoPermille > 0U;
    if (compactVisible && (g_sdMp3PlayerCompactAnimating || buttonPermille < 1000U || infoPermille < 1000U))
    {
        dma_display->fillRect(0, 24, PANEL_RES_X, 8, ui_theme::mp3Background());
    }

    if (g_sdMp3PlayerUiPhase == SdMp3PlayerUiPhase::Loading)
    {
        drawMp3LoadingVisualization(vizFrameY, vizFrameH);
    }
    else
    {
        drawMp3Visualization(state, accent, vizFrameY, vizFrameH);
    }

    const bool progressCandidateReady = g_sdMp3PlayerUiPhase == SdMp3PlayerUiPhase::Ready &&
                                        state.frameCount >= 24U &&
                                        elapsedMs >= 1000UL &&
                                        totalMs > (elapsedMs + 3000UL);
    if (progressCandidateReady)
    {
        if (g_sdMp3ProgressReadySinceMs == 0)
        {
            g_sdMp3ProgressReadySinceMs = millis();
        }
    }
    else
    {
        g_sdMp3ProgressReadySinceMs = 0;
    }
    const bool progressReady = g_sdMp3ProgressReadySinceMs > 0 &&
                               static_cast<unsigned long>(millis() - g_sdMp3ProgressReadySinceMs) >= 250UL;
    const uint32_t clampedElapsedMs = (totalMs > 0) ? min(elapsedMs, totalMs) : 0U;
    int progressWidth = 0;
    if (progressReady)
    {
        if (state.fileSize > 0 && state.filePos > 0)
        {
            const uint32_t clampedFilePos = min(state.filePos, state.fileSize);
            progressWidth = static_cast<int>(((uint64_t)(PANEL_RES_X - 4) * clampedFilePos) / state.fileSize);
        }
        else if (totalMs > 0)
        {
            progressWidth = static_cast<int>(((uint64_t)(PANEL_RES_X - 4) * clampedElapsedMs) / totalMs);
        }
    }
    const bool volumeVisible = g_sdMp3DisplayedVolumePercent >= 0 &&
                               static_cast<int32_t>(millis() - g_sdMp3VolumeDisplayUntilMs) < 0;

    if (buttonY < PANEL_RES_Y)
    {
        drawMp3BottomButtonRow(false, state.active, buttonY);
    }
    if (infoY < PANEL_RES_Y)
    {
        drawMp3CompactInfoRow(infoY);
    }
    else
    {
        g_sdMp3CompactInfoRowDrawn = false;
        g_sdMp3CompactInfoRowLastY = -1;
        g_sdMp3CompactInfoRowLastStamp = 0;
    }

    static constexpr int kMp3TimeBandTop = 16;
    static constexpr int kMp3TimeBandHeight = 8;
    const bool loadingPhase = g_sdMp3PlayerUiPhase == SdMp3PlayerUiPhase::Loading;
    const int progressH = loadingPhase ? 1 : 2;
    dma_display->fillRect(0, kMp3TimeBandTop, PANEL_RES_X, kMp3TimeBandHeight, ui_theme::mp3Background());
    if (!loadingPhase)
    {
        dma_display->fillRect(0, progressY, 1, progressH + 1, ui_theme::mp3Background());
        dma_display->fillRect(PANEL_RES_X - 1, progressY, 1, progressH + 1, ui_theme::mp3Background());
        dma_display->fillRect(1, progressY, PANEL_RES_X - 2, progressH, ui_theme::mp3ProgressBg());
        if (progressReady && progressWidth > 0)
        {
            dma_display->fillRect(1, progressY, max(0, progressWidth), progressH, accent);
        }
    }
    if (loadingPhase)
    {
        if (volumeVisible)
        {
            drawMp3VolumeText(PANEL_RES_X / 2, timeTop, g_sdMp3DisplayedVolumePercent, accent);
        }
        else
        {
            String loadingText("Loading");
            const uint8_t dotCount = static_cast<uint8_t>((millis() / 300UL) % 4UL);
            for (uint8_t i = 0; i < dotCount; ++i)
            {
                loadingText += '.';
            }
            const int textX = max(1, (PANEL_RES_X - getTextWidth(loadingText.c_str())) / 2);
            dma_display->setTextColor(accent);
            dma_display->setCursor(textX, kMp3TimeBandTop);
            dma_display->print(loadingText);
        }
    }
    else
    {
        drawMp3SceneTime(2, timeTop, elapsedMs, ui_theme::mp3TimeText(), false);
        drawMp3SceneTime(PANEL_RES_X - 2, timeTop, totalMs, ui_theme::mp3TimeText(), true);
        if (volumeVisible)
        {
            drawMp3VolumeText(PANEL_RES_X / 2, timeTop, g_sdMp3DisplayedVolumePercent, accent);
        }
    }
}

void renderSdMp3App(bool force = false)
{
    if (g_sdMp3BrowserLoadingActive)
    {
        drawSdMp3BrowserLoadingScreen(force);
        return;
    }

    const unsigned long now = millis();
    if (!force && (now - g_sdMp3LastRenderMs) < sdMp3AppRenderIntervalMs())
    {
        return;
    }
    g_sdMp3LastRenderMs = now;

    if (currentScreen == SCREEN_MP3_BROWSER)
    {
        drawSdMp3BrowserAppScreen();
    }
    else if (currentScreen == SCREEN_MP3_PLAYER)
    {
        drawSdMp3PlayerAppScreen();
    }
    else if (g_sdMp3View == SdMp3View::Browser)
    {
        drawSdMp3BrowserAppScreen();
    }
    else
    {
        drawSdMp3PlayerAppScreen();
    }
}

void beginSdMp3ListLoad()
{
    captureSdMp3ReturnScreen();
    g_sdMp3View = SdMp3View::Browser;
    g_sdMp3BrowserButtonsActive = false;
    g_sdMp3BrowserFocus = SdMp3BrowserFocus::ListItem;
    resetSdMp3ScrollState();

    if (!loadSdMp3List(false))
    {
        showSectionHeading("MP3 MEM ERR", nullptr, 1200);
        pendingModalFn = showSystemModal;
        pendingModalTime = millis() + 1210UL;
        return;
    }

    if (g_sdMp3BrowserCount > 0 && g_currentSdMp3Index >= g_sdMp3BrowserCount)
    {
        g_currentSdMp3Index = 0;
    }

    showSdMp3ListModal();
}

void rebuildSdMp3PlaybackModal()
{
    renderSdMp3App(true);
}

void showSdMp3PlaybackModal()
{
    beginSdMp3ScreenTransition(SdMp3View::Player);
    transitionToScreen(SCREEN_MP3_PLAYER, +1);
    rebuildSdMp3PlaybackModal();
}

bool startPlaybackForCurrentSelection()
{
    const SdMp3BrowserEntry *entry = sdMp3BrowserEntryAt(g_currentSdMp3Index);
    if (entry == nullptr)
    {
        return false;
    }

    if (entry->isDir)
    {
        if (!entry->playable)
        {
            saveSdMp3BrowserViewState(g_sdMp3BrowserPath);
            g_sdMp3BrowserPath = String(entry->path);
            g_sdMp3ListLoaded = false;
            g_currentSdMp3Index = 0;
            g_sdMp3Page = 0;
            if (!loadSdMp3List(false))
            {
                showSectionHeading("DIR OPEN ERR", nullptr, 1200);
                return false;
            }
            renderSdMp3App(true);
            return true;
        }

        if (wxv::audio::isSdMp3Active())
        {
            wxv::audio::stopSdMp3();
        }
        if (!buildSdMp3PlaylistFromFolder(String(entry->path), String(), true))
        {
            showSectionHeading("NO MP3 IN DIR", nullptr, 1200);
            return false;
        }
        primeSdMp3BrowserCacheForPath(String(entry->path));
    }
    else
    {
        if (wxv::audio::isSdMp3Active())
        {
            wxv::audio::stopSdMp3();
        }
        const String trackPath = String(entry->path);
        const String parentPath = browserParentPath(trackPath);
        if (!buildSdMp3PlaylistFromCurrentFolder(parentPath, trackPath))
        {
            showSectionHeading("MP3 START ERR", nullptr, 1200);
            return false;
        }
    }

    if (!startPlaybackFromPlaylistIndex(g_sdMp3PlaylistIndex))
    {
        showSectionHeading("MP3 START ERR", nullptr, 1200);
        return false;
    }
    return true;
}

bool openBrowserSelection()
{
    const SdMp3BrowserEntry *entry = sdMp3BrowserEntryAt(g_currentSdMp3Index);
    if (entry == nullptr)
    {
        return false;
    }

    if (entry->isDir)
    {
        saveSdMp3BrowserViewState(g_sdMp3BrowserPath);
        g_sdMp3BrowserPath = String(entry->path);
        g_sdMp3ListLoaded = false;
        g_currentSdMp3Index = 0;
        g_sdMp3Page = 0;
        if (!loadSdMp3List(false))
        {
            showSectionHeading("DIR OPEN ERR", nullptr, 1200);
            return false;
        }
        renderSdMp3App(true);
        return true;
    }

    return startPlaybackForCurrentSelection();
}

void startSelectedSdMp3Playback()
{
    if (!startPlaybackForCurrentSelection())
    {
        pendingModalFn = showSdMp3ListModal;
        pendingModalTime = millis() + 1200UL;
    }
}

void showSdMp3ListModal()
{
    beginSdMp3ScreenTransition(SdMp3View::Browser);
    g_sdMp3BrowserFocus = SdMp3BrowserFocus::ListItem;
    if (!g_sdMp3ListLoaded)
    {
        if (!loadSdMp3List(false))
        {
            showSectionHeading("MP3 MEM ERR", nullptr, 1200);
            return;
        }
    }
    focusBrowserOnPlayingTrack();
    g_sdMp3Page = g_currentSdMp3Index / kSdMp3BrowserVisibleRows;
    resetSdMp3ScrollState();
    transitionToScreen(SCREEN_MP3_BROWSER, +1);
    renderSdMp3App(true);
}

void rebuildSystemInfoModal()
{
    const uint32_t flashChipSize = ESP.getFlashChipSize();
    const uint32_t sketchSize = ESP.getSketchSize();
    (void)flashChipSize;

    const esp_partition_t *running = esp_ota_get_running_partition();
    const uint32_t appPartition = running ? running->size : 0;

    const uint32_t heapFree = ESP.getFreeHeap();
    const uint32_t heapMinFree = ESP.getMinFreeHeap();
    const uint32_t heapLargest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const uint32_t heapTotal = 327680;
    const uint32_t heapUsed = heapTotal - heapFree;
    const float heapPct = 100.0f * heapUsed / heapTotal;
    const bool hasPsram = psramFound();
    const uint32_t psramTotal = hasPsram ? ESP.getPsramSize() : 0;
    const uint32_t psramFree = hasPsram ? ESP.getFreePsram() : 0;
    const uint32_t psramLargest = hasPsram ? heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : 0;
    const uint32_t psramUsed = hasPsram ? (psramTotal - psramFree) : 0;
    const float psramPct = (psramTotal > 0) ? (100.0f * psramUsed / psramTotal) : 0.0f;
    const float flashPct = (appPartition > 0) ? (100.0f * sketchSize / appPartition) : 0.0f;

    const uint32_t spiffsTotal = SPIFFS.totalBytes();
    const uint32_t spiffsUsed = SPIFFS.usedBytes();
    const float spiffsPct = (spiffsTotal > 0) ? (100.0f * spiffsUsed / spiffsTotal) : 0.0f;

    const wxv::cloud::CloudRuntimeState &cloud = wxv::cloud::cloudState();
    const String cloudState = !cloudEnabled ? "disabled"
                              : cloud.registered ? "registered"
                              : "pending";
    const String relayState = cloud.relayConnected ? "connected" : "disconnected";
    const String deviceUuid = wxv::cloud::deviceIdentity().uuid;

    String lines[] = {
        "FW: 1.0.0",
        "Air Sensor: " + String(activeAirSensorLongName()),
        "IP: " + WiFi.localIP().toString(),
        "mDNS: " + deviceHostname + ".local",
        "MAC: " + WiFi.macAddress(),
        "RSSI: " + String(WiFi.RSSI()) + " dBm",
        "Device UUID: " + deviceUuid,
        "Cloud: " + cloudState,
        "Relay: " + relayState,
        "RAM:   " + String(heapPct, 1) + "% (" + String(heapUsed) + "/" + String(heapTotal) + " B)",
        "Heap Free: " + String(heapFree) + " B (min " + String(heapMinFree) + ")",
        "Heap MaxBlk: " + String(heapLargest) + " B",
        "PSRAM: " + String(hasPsram ? String(psramPct, 1) + "% (" + String(psramUsed) + "/" + String(psramTotal) + " B)" : String("not found")),
        "PSRAM Free: " + String(hasPsram ? String(psramFree) + " B (blk " + String(psramLargest) + ")" : String("--")),
        "Flash: " + String(flashPct, 1) + "% (" + String(sketchSize) + "/" + String(appPartition) + " B)",
        "SPIFFS: " + String(spiffsPct, 1) + "% (" + String(spiffsUsed / 1024) + "/" + String(spiffsTotal / 1024) + " KB)"};
    InfoFieldType types[] = {
        InfoLabel, InfoLabel, InfoLabel, InfoLabel, InfoLabel, InfoLabel,
        InfoLabel, InfoLabel, InfoLabel, InfoLabel,
        InfoLabel, InfoLabel, InfoLabel, InfoLabel,
        InfoLabel, InfoLabel};

    sysInfoModal.setLines(lines, types, 16);
    sysInfoModal.setKeepOpenOnSelect(true);
    sysInfoModal.setCallback([](bool, int) {});
}

void rebuildSdDiagnosticsModal()
{
    const bool mountOk = wxv::storage::begin();
    const char *mountState = mountOk ? "OK" : "FAIL";
    const char *cardType = wxv::storage::isMounted() ? wxv::storage::cardTypeName() : "NONE";
    Mp3PathList mp3Paths;
    const size_t mp3Count = wxv::audio::listSdMp3Files(mp3Paths, 4);
    size_t probeBytesRead = 0;
    String probeStatus = "no file";
    if (!mp3Paths.empty())
    {
        wxv::audio::testSdFileRead(mp3Paths.front(), probeBytesRead, probeStatus);
    }

    String lines[InfoModal::MAX_LINES];
    InfoFieldType types[InfoModal::MAX_LINES];
    int lineCount = 0;

    lines[lineCount] = "Mount: " + String(mountState);
    types[lineCount++] = InfoLabel;
    lines[lineCount] = "Status: " + String(wxv::storage::lastStatus());
    types[lineCount++] = InfoLabel;
    lines[lineCount] = "Mounted: " + String(wxv::storage::isMounted() ? "yes" : "no");
    types[lineCount++] = InfoLabel;
    if (lineCount < InfoModal::MAX_LINES)
    {
        lines[lineCount] = "PSRAM: " + String(psramFound() ? "yes" : "no");
        types[lineCount++] = InfoLabel;
    }
    lines[lineCount] = "Type: " + String(cardType);
    types[lineCount++] = InfoLabel;
    lines[lineCount] = "Card Size: " + String(wxv::storage::cardSizeMB()) + " MB";
    types[lineCount++] = InfoLabel;
    lines[lineCount] = "Total: " + String(wxv::storage::totalMB()) + " MB";
    types[lineCount++] = InfoLabel;
    lines[lineCount] = "Used: " + String(wxv::storage::usedMB()) + " MB";
    types[lineCount++] = InfoLabel;
    lines[lineCount] = "MP3 Count: " + String(static_cast<unsigned int>(mp3Count));
    types[lineCount++] = InfoLabel;
    lines[lineCount] = "Read Test: " + probeStatus;
    types[lineCount++] = InfoLabel;
    lines[lineCount] = "Read Bytes: " + String(static_cast<unsigned int>(probeBytesRead));
    types[lineCount++] = InfoLabel;
    if (lineCount < InfoModal::MAX_LINES)
    {
        lines[lineCount] = "MP3 Status: " + String(wxv::audio::lastMp3Status());
        types[lineCount++] = InfoLabel;
    }
    if (lineCount < InfoModal::MAX_LINES)
    {
        lines[lineCount] = "MP3 Frames: " + String(wxv::audio::lastMp3FrameCount());
        types[lineCount++] = InfoLabel;
    }
    for (size_t i = 0; i < mp3Paths.size() && lineCount < InfoModal::MAX_LINES; ++i)
    {
        lines[lineCount] = "MP3[" + String(static_cast<unsigned int>(i + 1)) + "]: " + mp3Paths[i];
        types[lineCount++] = InfoLabel;
    }
    if (mp3Paths.empty() && lineCount < InfoModal::MAX_LINES)
    {
        lines[lineCount] = "MP3[1]: none found";
        types[lineCount++] = InfoLabel;
    }
    if (lineCount < InfoModal::MAX_LINES)
    {
        lines[lineCount] = "SCK: GPIO" + String(SD_SCK_PIN);
        types[lineCount++] = InfoLabel;
    }
    if (lineCount < InfoModal::MAX_LINES)
    {
        lines[lineCount] = "MOSI: GPIO" + String(SD_MOSI_PIN);
        types[lineCount++] = InfoLabel;
    }
    if (lineCount < InfoModal::MAX_LINES)
    {
        lines[lineCount] = "MISO: GPIO" + String(SD_MISO_PIN);
        types[lineCount++] = InfoLabel;
    }
    if (lineCount < InfoModal::MAX_LINES)
    {
        lines[lineCount] = "CS: GPIO" + String(SD_CS_PIN);
        types[lineCount++] = InfoLabel;
    }

    sysInfoModal.setLines(lines, types, lineCount);
    sysInfoModal.setKeepOpenOnSelect(true);
    sysInfoModal.setCallback([](bool, int) {});
}
} // namespace

void drawSdMp3BrowserScreen()
{
    renderSdMp3App(true);
}

void drawSdMp3PlayerScreen()
{
    ensureSdMp3DefaultTrackSelection();
    renderSdMp3App(true);
}

void showAudioAnnouncementsModal()
{
    if (currentMenuLevel != MENU_NONE && currentMenuLevel != MENU_AUDIO_ANNOUNCE)
    {
        pushMenu(currentMenuLevel);
    }
    currentMenuLevel = MENU_AUDIO_ANNOUNCE;
    menuActive = true;

    String labels[] = {
        "Speak Time",
        "Speak Date",
        "Speak Indoor Temp",
        "Speak Indoor CO2",
        "Speak Outdoor Temp",
        "Speak Indoor Humidity",
        "Speak Indoor Pressure",
        "Speak Indoor Sensors",
        "Speak Weather",
        "Speak Wind Speed",
        "Speak Wind Direction",
        "Speak Pressure",
        "Speak Rain",
        "Speak Alerts",
        "Speak Internal Alerts",
        "Speak Full Summary"};
    InfoFieldType types[] = {
        InfoButton, InfoButton, InfoButton,
        InfoButton, InfoButton, InfoButton,
        InfoButton, InfoButton, InfoButton,
        InfoButton, InfoButton, InfoButton,
        InfoButton, InfoButton, InfoButton};

    audioAnnouncementsModal.setLines(labels, types, 16);
    audioAnnouncementsModal.setKeepOpenOnSelect(true);
    audioAnnouncementsModal.setShowForwardArrow(true);
    audioAnnouncementsModal.setCallback([](bool accepted, int btnIdx) {
        if (!accepted)
        {
            audioAnnouncementsModal.hide();
            pendingModalFn = showSystemModal;
            pendingModalTime = millis() + 10;
            return;
        }

        const int action = (btnIdx >= 0) ? btnIdx : audioAnnouncementsModal.getSelIndex();
        bool started = false;
        switch (action)
        {
        case 0:
            suppressNextMenuOkTone();
            started = wxv::announce::speakTime();
            break;
        case 1:
            suppressNextMenuOkTone();
            started = wxv::announce::speakDate();
            break;
        case 2:
            suppressNextMenuOkTone();
            started = wxv::announce::speakIndoorTemperature();
            break;
        case 3:
            suppressNextMenuOkTone();
            started = wxv::announce::speakIndoorCo2();
            break;
        case 4:
            suppressNextMenuOkTone();
            started = wxv::announce::speakOutdoorTemperature();
            break;
        case 5:
            suppressNextMenuOkTone();
            started = wxv::announce::speakIndoorHumidity();
            break;
        case 6:
            suppressNextMenuOkTone();
            started = wxv::announce::speakIndoorPressure();
            break;
        case 7:
            suppressNextMenuOkTone();
            started = wxv::announce::speakIndoorSensorSummary();
            break;
        case 8:
            suppressNextMenuOkTone();
            started = wxv::announce::speakOutdoorWeather();
            break;
        case 9:
            suppressNextMenuOkTone();
            started = wxv::announce::speakWindSpeed();
            break;
        case 10:
            suppressNextMenuOkTone();
            started = wxv::announce::speakWindDirection();
            break;
        case 11:
            suppressNextMenuOkTone();
            started = wxv::announce::speakPressure();
            break;
        case 12:
            suppressNextMenuOkTone();
            started = wxv::announce::speakRain();
            break;
        case 13:
            suppressNextMenuOkTone();
            started = wxv::announce::speakAlerts();
            break;
        case 14:
            suppressNextMenuOkTone();
            started = wxv::announce::speakInternalAlerts();
            break;
        case 15:
            suppressNextMenuOkTone();
            started = wxv::announce::speakWeatherSummary();
            break;
        default:
            break;
        }

        if (!started)
        {
            audioAnnouncementsModal.redraw();
        }
    });
    audioAnnouncementsModal.show();
}

void showSoundModal()
{
    if (currentMenuLevel != MENU_NONE && currentMenuLevel != MENU_MAIN)
    {
        pushMenu(currentMenuLevel);
    }
    currentMenuLevel = MENU_SOUND;
    menuActive = true;

    String labels[] = {
        "Speaker Tone Volume (0-100)",
        "Notification Volume (0-100)",
        "Media Player Volume (0-100)",
        "Alarm Volume (0-100)"};
    InfoFieldType types[] = {InfoNumber, InfoNumber, InfoNumber, InfoNumber};
    int *numberRefs[] = {&speakerVolume, &notificationVolume, &mp3Volume, &alarmVolume};

    soundModal.setLines(labels, types, 4);
    soundModal.setValueRefs(numberRefs, 4, nullptr, 0, nullptr, nullptr, nullptr, 0, nullptr);
    soundModal.setShowNumberArrows(true);
    soundModal.setShowChooserArrows(false);
    soundModal.setShowForwardArrow(false);
    soundModal.setKeepOpenOnSelect(true);
    soundModal.setCallback([](bool /*accepted*/, int /*btnIdx*/) {
        speakerVolume = constrain(speakerVolume, 0, 100);
        notificationVolume = constrain(notificationVolume, 0, 100);
        mp3Volume = constrain(mp3Volume, 0, 100);
        alarmVolume = constrain(alarmVolume, 0, 100);
        wxv::audio::setSdMp3VolumePercent(mp3Volume);
        wxv::announce::refreshOutputVolume();
        saveDeviceSettings();
    });
    soundModal.show();
}

void showSystemModal()
{
    if (currentMenuLevel != MENU_NONE && currentMenuLevel != MENU_MAIN)
    {
        pushMenu(currentMenuLevel);
    }
    currentMenuLevel = MENU_SYSTEM;
    menuActive = true;

    String labels[] = {
        "MP3 Mode",
        "Audio Announcements",
        "Date & Time",
        "Units",
        "Device Location",
        "System Info",
        "WiFi Signal Test",
        "SD Diagnostics",
        "Preview Screens",
        "Learn Remote",
        "Clear Learned Remote",
        "Reset Settings",
        "Factory Reset (Erase Wi-Fi + Logs)",
        "Reboot"};

    InfoFieldType types[] = {
        InfoChooser, InfoButton, InfoButton, InfoButton, InfoButton,
        InfoButton, InfoButton, InfoButton, InfoButton,
        InfoButton, InfoButton, InfoButton, InfoButton, InfoButton};
    int *chooserRefs[] = {&mp3PlayMode};
    static const char *mp3ModeOpts[] = {"Continue", "Repeat 1", "All", "Shuffle"};
    const char *const *chooserOpts[] = {mp3ModeOpts};
    int chooserCounts[] = {4};

    systemModal.setLines(labels, types, 14);
    systemModal.setValueRefs(nullptr, 0, chooserRefs, 1, chooserOpts, chooserCounts, nullptr, 0, nullptr);
    systemModal.setShowNumberArrows(false);
    systemModal.setShowChooserArrows(true);
    systemModal.setShowForwardArrow(true);
    systemModal.setKeepOpenOnSelect(true);
    systemModal.setCallback([](bool accepted, int btnIdx) {
        int action = -1;
        if (btnIdx >= 0)
        {
            action = btnIdx;
        }
        else if (accepted)
        {
            action = systemModal.getSelIndex();
        }

        // Persist mode regardless of which action chosen
        mp3PlayMode = constrain(mp3PlayMode, 0, 3);
        saveDeviceSettings();

        if (action >= 0)
        {
            switch (action)
            {
            case 0:
                break;
            case 1:
                systemModal.hide();
                showAudioAnnouncementsModal();
                return;
            case 2:
                systemModal.hide();
                showDateTimeModal();
                return;
            case 3:
                systemModal.hide();
                pendingModalFn = showUnitSettingsModal;
                pendingModalTime = millis();
                return;
            case 4:
                systemModal.hide();
                showDeviceLocationModal();
                return;
            case 5:
                systemModal.hide();
                showSystemInfoScreen();
                return;
            case 6:
                systemModal.hide();
                showWiFiSignalTest();
                return;
            case 7:
                systemModal.hide();
                showSdDiagnosticsScreen();
                return;
            case 8:
                systemModal.hide();
                showScenePreviewModal();
                return;
            case 9:
                systemModal.hide();
                startUniversalRemoteLearning();
                return;
            case 10:
                systemModal.hide();
                clearUniversalRemoteLearning();
                break;
            case 11:
                systemModal.hide();
                quickRestore();
                break;
            case 12:
                systemModal.hide();
                factoryReset();
                break;
            case 13:
                systemModal.hide();
                ESP.restart();
                return;
            default:
                break;
            }
        }
        // Always return to main menu after hiding systemModal
        systemModal.hide();
        menuStack.clear();
        currentMenuLevel = MENU_MAIN;
        menuActive = true;
        showMainMenuModal();
    });
    systemModal.show();
}

void showWiFiSignalTest()
{

    if (currentMenuLevel != MENU_NONE)
    {
        pushMenu(currentMenuLevel); // Push current menu to stack
    }
    currentMenuLevel = MENU_SYSWIFI; // You can define this enum, or use MENU_SYSTEM if preferred
    menuActive = true;
    scanWiFiNetworks();
    const int maxLines = 32;
    String lines[maxLines];
    InfoFieldType types[maxLines];
    int lineIndex = 0;

    lines[lineIndex] = "RSSI: " + String(WiFi.RSSI()) + " dBm";
    types[lineIndex++] = InfoLabel;
    lines[lineIndex] = "MAC: " + WiFi.macAddress();
    types[lineIndex++] = InfoLabel;
    lines[lineIndex] = "SSID: " + wifiSSID;
    types[lineIndex++] = InfoLabel;
    lines[lineIndex] = "IP: " + WiFi.localIP().toString();
    types[lineIndex++] = InfoLabel;
    lines[lineIndex] = "Subnet: " + WiFi.subnetMask().toString();
    types[lineIndex++] = InfoLabel;
    lines[lineIndex] = "Gateway: " + WiFi.gatewayIP().toString();
    types[lineIndex++] = InfoLabel;
    lines[lineIndex] = "DNS1: " + WiFi.dnsIP(0).toString();
    types[lineIndex++] = InfoLabel;
    lines[lineIndex] = "Channel: " + String(WiFi.channel());
    types[lineIndex++] = InfoLabel;

    for (int i = 0; i < wifiScanCount - 1 && lineIndex < maxLines; i++)
    {
        lines[lineIndex] = "Net[" + String(i + 1) + "]: " + scannedSSIDs[i];
        types[lineIndex++] = InfoLabel;
    }
    wifiInfoModal.setLines(lines, types, lineIndex);
    wifiInfoModal.show();
}

void showSystemInfoScreen()
{

    if (currentMenuLevel != MENU_NONE && currentMenuLevel != MENU_MAIN)
    {
        pushMenu(currentMenuLevel);
    }
    currentMenuLevel = MENU_SYSINFO; // You can define this enum, or use MENU_SYSTEM if preferred
    menuActive = true;

    rebuildSystemInfoModal();
    sysInfoModal.show();
}

void showSdDiagnosticsScreen()
{
    if (currentMenuLevel != MENU_NONE && currentMenuLevel != MENU_MAIN)
    {
        pushMenu(currentMenuLevel);
    }
    currentMenuLevel = MENU_SYSINFO;
    menuActive = true;

    sysInfoModal = InfoModal("SD Diag");
    rebuildSdDiagnosticsModal();
    sysInfoModal.show();
}

bool isSdMp3ScreenVisible()
{
    return isSdMp3ScreenVisibleInternal();
}

bool isSdMp3ControlCaptured()
{
    return currentScreen == SCREEN_MP3_BROWSER ||
           (currentScreen == SCREEN_MP3_PLAYER && g_sdMp3PlaybackUiActive);
}

bool shouldHandleSdMp3Key(IRCodes::WxKey key)
{
    if (!isSdMp3ScreenVisibleInternal())
    {
        return false;
    }

    if (currentScreen == SCREEN_MP3_BROWSER)
    {
        switch (key)
        {
        case IRCodes::WxKey::Up:
        case IRCodes::WxKey::Down:
        case IRCodes::WxKey::Left:
        case IRCodes::WxKey::Right:
        case IRCodes::WxKey::Previous:
        case IRCodes::WxKey::Next:
        case IRCodes::WxKey::PlayStop:
        case IRCodes::WxKey::Ok:
        case IRCodes::WxKey::Cancel:
        case IRCodes::WxKey::VolumeUp:
        case IRCodes::WxKey::VolumeDown:
        case IRCodes::WxKey::Menu:
            return true;
        default:
            return false;
        }
    }

    if (currentScreen == SCREEN_MP3_PLAYER)
    {
        if (isSdMp3CompactPlayerUiVisible())
        {
            switch (key)
            {
            case IRCodes::WxKey::Up:
            case IRCodes::WxKey::Down:
            case IRCodes::WxKey::Left:
            case IRCodes::WxKey::Right:
            case IRCodes::WxKey::Previous:
            case IRCodes::WxKey::Next:
            case IRCodes::WxKey::PlayStop:
            case IRCodes::WxKey::Ok:
            case IRCodes::WxKey::Cancel:
            case IRCodes::WxKey::VolumeUp:
            case IRCodes::WxKey::VolumeDown:
            case IRCodes::WxKey::Menu:
                return true;
            default:
                return false;
            }
        }

        if (key == IRCodes::WxKey::Ok)
        {
            return true;
        }
        if (key == IRCodes::WxKey::Up || key == IRCodes::WxKey::Down)
        {
            return true;
        }
        if (!isSdMp3ControlCaptured())
        {
            return false;
        }

        switch (key)
        {
        case IRCodes::WxKey::Up:
        case IRCodes::WxKey::Down:
        case IRCodes::WxKey::Left:
        case IRCodes::WxKey::Right:
        case IRCodes::WxKey::Previous:
        case IRCodes::WxKey::Next:
        case IRCodes::WxKey::PlayStop:
        case IRCodes::WxKey::Cancel:
        case IRCodes::WxKey::VolumeUp:
        case IRCodes::WxKey::VolumeDown:
        case IRCodes::WxKey::Menu:
            return true;
        default:
            return false;
        }
    }

    return false;
}

void prepareSdMp3NavigationEntry()
{
    ensureSdMp3DefaultTrackSelection();
    beginSdMp3ScreenTransition(SdMp3View::Player);
}

bool isSdMp3PlaybackRunning()
{
    return wxv::audio::isSdMp3Active();
}

bool handleGlobalSdMp3TransportKey(IRCodes::WxKey key)
{
    switch (key)
    {
    case IRCodes::WxKey::Previous:
    {
        if (g_sdMp3PlaylistPaths.empty())
            return false;
        if (wxv::audio::isSdMp3Active())
            wxv::audio::stopSdMp3();
        const bool started = startPlaybackFromPlaylistIndex(
            (g_sdMp3PlaylistIndex == 0) ? (g_sdMp3PlaylistPaths.size() - 1) : (g_sdMp3PlaylistIndex - 1),
            false);
        if (started)
            showSdMp3ActionOverlay("Prev");
        return started;
    }
    case IRCodes::WxKey::Next:
    {
        if (g_sdMp3PlaylistPaths.empty())
            return false;
        if (wxv::audio::isSdMp3Active())
            wxv::audio::stopSdMp3();
        const bool started = startPlaybackFromPlaylistIndex((g_sdMp3PlaylistIndex + 1) % g_sdMp3PlaylistPaths.size(), false);
        if (started)
            showSdMp3ActionOverlay("Next");
        return started;
    }
    case IRCodes::WxKey::PlayStop:
    {
        if (wxv::audio::isSdMp3Active())
        {
            wxv::audio::stopSdMp3();
            showSdMp3ActionOverlay("Stop");
            return true;
        }

        ensureSdMp3DefaultTrackSelection();
        if (!g_sdMp3PlaylistPaths.empty())
        {
            const bool started = startPlaybackFromPlaylistIndex(g_sdMp3PlaylistIndex, false);
            if (started)
                showSdMp3ActionOverlay("Play");
            return started;
        }
        if (g_selectedSdMp3Path.isEmpty())
            return false;

        const String trackPath = g_selectedSdMp3Path;
        const String parentPath = browserParentPath(trackPath);
        if (!buildSdMp3PlaylistFromCurrentFolder(parentPath, trackPath) &&
            !buildSdMp3SingleTrackPlaylist(trackPath))
            return false;
        const bool started = startPlaybackFromPlaylistIndex(g_sdMp3PlaylistIndex, false);
        if (started)
            showSdMp3ActionOverlay("Play");
        return started;
    }
    default:
        return false;
    }
}

bool handleGlobalSdMp3VolumeKey(IRCodes::WxKey key)
{
    switch (key)
    {
    case IRCodes::WxKey::VolumeDown:
        adjustSdMp3Volume(-1);
        return true;
    case IRCodes::WxKey::VolumeUp:
        adjustSdMp3Volume(+1);
        return true;
    default:
        return false;
    }
}

bool isGlobalSdMp3VolumeOverlayVisible()
{
    return g_sdMp3OverlayMode != SdMp3OverlayMode::None &&
           static_cast<int32_t>(millis() - g_sdMp3VolumeDisplayUntilMs) < 0;
}

void drawGlobalSdMp3VolumeOverlay()
{
    if (!isGlobalSdMp3VolumeOverlayVisible() || dma_display == nullptr)
        return;

    dma_display->setFont(&Font5x7Uts);

    const uint16_t bg = ui_theme::mp3TitleBg();
    const uint16_t frame = ui_theme::mp3TitleUnderline();
    const uint16_t accent = mp3AccentColor();
    constexpr int kOverlayMinWidth = 30;
    constexpr int kOverlayHeight = 11;
    constexpr int kOverlayBottomInset = 2;
    constexpr int kOverlayPadX = 5;
    constexpr int kOverlayTextY = 2;
    const String volumeText = String(constrain(g_sdMp3DisplayedVolumePercent, 0, 100));
    int boxW = kOverlayMinWidth;
    if (g_sdMp3OverlayMode == SdMp3OverlayMode::Action)
    {
        boxW = constrain(getTextWidth(g_sdMp3OverlayAction) + (kOverlayPadX * 2), kOverlayMinWidth, PANEL_RES_X - 4);
    }
    else
    {
        boxW = constrain(getTextWidth(volumeText.c_str()) + (kOverlayPadX * 2), kOverlayMinWidth, PANEL_RES_X - 4);
    }

    const int boxH = kOverlayHeight;
    const int boxX = (PANEL_RES_X - boxW) / 2;
    const int boxY = PANEL_RES_Y - boxH - kOverlayBottomInset;

    dma_display->fillRect(boxX, boxY, boxW, boxH, bg);
    dma_display->drawRect(boxX, boxY, boxW, boxH, frame);
    if (g_sdMp3OverlayMode == SdMp3OverlayMode::Action)
    {
        dma_display->setTextColor(accent);
        dma_display->setCursor(boxX + max(1, (boxW - getTextWidth(g_sdMp3OverlayAction)) / 2), boxY + kOverlayTextY);
        dma_display->print(g_sdMp3OverlayAction);
        return;
    }

    dma_display->setTextColor(accent);
    dma_display->setCursor(boxX + max(1, (boxW - getTextWidth(volumeText.c_str())) / 2), boxY + kOverlayTextY);
    dma_display->print(volumeText);
}

void exitSdMp3Screen()
{
    clearPendingIRInput();
    g_sdMp3PlaybackUiActive = false;
    g_sdMp3PlayerButtonsActive = false;
    g_sdMp3BrowserButtonsActive = false;
    g_sdMp3ButtonSel = -1;
    resetSdMp3ScrollState();
    transitionToScreen(g_sdMp3ReturnScreen, -1);
}

void closeSdMp3PlaybackUi(bool reopenList)
{
    if (g_sdMp3VolumeDirty)
    {
        saveDeviceSettings();
        g_sdMp3VolumeDirty = false;
    }

    g_sdMp3PlaybackUiActive = false;
    g_sdMp3PlayerButtonsActive = false;
    g_sdMp3ButtonSel = -1;

    if (reopenList)
    {
        showSdMp3ListModal();
        return;
    }

    exitSdMp3Screen();
}

void stopSdMp3PlaybackUi(bool reopenList)
{
    if (g_sdMp3VolumeDirty)
    {
        saveDeviceSettings();
        g_sdMp3VolumeDirty = false;
    }

    wxv::audio::stopSdMp3();
    g_sdMp3PlaybackUiActive = false;
    g_sdMp3PlayerButtonsActive = false;
    g_sdMp3ButtonSel = -1;

    if (reopenList)
    {
        showSdMp3ListModal();
        return;
    }

    exitSdMp3Screen();
}

void tickSdMp3Playback()
{
    const bool wasRunning = wxv::audio::isSdMp3Active();
    if (wasRunning)
    {
        syncSdMp3TrackDuration(wxv::audio::getSdMp3PlaybackState());
        wxv::audio::tickSdMp3();
        if (!wxv::audio::isSdMp3Active())
        {
            const String lastStatus = wxv::audio::lastMp3Status();
            const bool naturalEnd = lastStatus != "stopped";

            if (naturalEnd && !g_sdMp3PlaylistPaths.empty())
            {
                size_t nextIndex = g_sdMp3PlaylistIndex;
                if (selectNextSdMp3PlaylistIndex(nextIndex))
                {
                    g_sdMp3PlaylistIndex = nextIndex;
                    const bool keepPlayerVisible = (currentScreen == SCREEN_MP3_PLAYER);
                    startPlaybackFromPlaylistIndex(g_sdMp3PlaylistIndex, keepPlayerVisible);
                    return;
                }
            }

            if (g_sdMp3VolumeDirty)
            {
                saveDeviceSettings();
                g_sdMp3VolumeDirty = false;
            }
        }
    }

    if (currentScreen == SCREEN_MP3_PLAYER)
    {
        const bool shouldCompact =
            wxv::audio::isSdMp3Active() &&
            g_sdMp3PlayerUiPhase != SdMp3PlayerUiPhase::Interrupted &&
            static_cast<unsigned long>(millis() - g_sdMp3PlayerLastInteractionMs) >= kSdMp3PlayerCompactDelayMs;
        requestSdMp3CompactPlayerLayout(shouldCompact);
    }
    else if (g_sdMp3PlayerCompactActive || g_sdMp3PlayerCompactAnimating || g_sdMp3PlayerCompactTarget)
    {
        requestSdMp3CompactPlayerLayout(false);
    }

    if (isSdMp3ScreenVisibleInternal() &&
        !menuActive &&
        !isSectionHeadingActive() &&
        !isTemporaryAlertActive())
    {
        renderSdMp3App();
    }
}

void handleSdMp3PlaybackIR(IRCodes::WxKey key)
{
    if (!isSdMp3ScreenVisibleInternal())
    {
        return;
    }

    noteSdMp3PlayerInteraction();
    if (key == IRCodes::WxKey::Previous ||
        key == IRCodes::WxKey::Next ||
        key == IRCodes::WxKey::PlayStop)
    {
        if (handleGlobalSdMp3TransportKey(key) &&
            !isSectionHeadingActive() && !isTemporaryAlertActive())
        {
            renderSdMp3App(true);
        }
        return;
    }

    if (currentScreen == SCREEN_MP3_PLAYER && isSdMp3CompactPlayerUiVisible())
    {
        requestSdMp3CompactPlayerLayout(false);
        renderSdMp3App(true);
        return;
    }

    if (currentScreen == SCREEN_MP3_PLAYER &&
        (key == IRCodes::WxKey::Up || key == IRCodes::WxKey::Down) &&
        (!g_sdMp3PlaybackUiActive || !isMp3ButtonBarActive() || g_sdMp3ButtonSel < 0))
    {
        armSdMp3PlaybackControlsInternal();
        renderSdMp3App(true);
        return;
    }

    if (currentScreen == SCREEN_MP3_BROWSER)
    {
        if (g_sdMp3BrowserCount == 0)
        {
            if (key == IRCodes::WxKey::Ok)
            {
                g_sdMp3ListLoaded = false;
                g_sdMp3BrowserCount = 0;
                beginSdMp3ListLoad();
            }
            else if (key == IRCodes::WxKey::Cancel || key == IRCodes::WxKey::Menu)
            {
                if (wxv::audio::isSdMp3Active())
                    showSdMp3PlaybackModal();
                else
                    closeSdMp3PlaybackUi(false);
            }
            return;
        }

        switch (key)
        {
        case IRCodes::WxKey::Up:
            if (g_sdMp3BrowserFocus == SdMp3BrowserFocus::Close)
            {
                g_sdMp3BrowserFocus = SdMp3BrowserFocus::ListItem;
            }
            else if (g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListItem ||
                     g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListPlay)
            {
                if (g_currentSdMp3Index == 0)
                {
                    g_sdMp3BrowserFocus = SdMp3BrowserFocus::Close;
                }
                else if (g_currentSdMp3Index > 0)
                {
                    --g_currentSdMp3Index;
                }
            }
            g_sdMp3Page = g_currentSdMp3Index / kSdMp3BrowserVisibleRows;
            saveSdMp3BrowserViewState(g_sdMp3BrowserPath);
            renderSdMp3App(true);
            break;
        case IRCodes::WxKey::Down:
            if (g_sdMp3BrowserFocus == SdMp3BrowserFocus::Close)
            {
                g_sdMp3BrowserFocus = SdMp3BrowserFocus::ListItem;
            }
            else if ((g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListItem ||
                      g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListPlay) &&
                     (g_currentSdMp3Index + 1) < g_sdMp3BrowserCount)
            {
                ++g_currentSdMp3Index;
            }
            g_sdMp3Page = g_currentSdMp3Index / kSdMp3BrowserVisibleRows;
            saveSdMp3BrowserViewState(g_sdMp3BrowserPath);
            renderSdMp3App(true);
            return;
        case IRCodes::WxKey::Left:
            if (g_sdMp3BrowserFocus == SdMp3BrowserFocus::Close)
            {
                g_sdMp3BrowserFocus = SdMp3BrowserFocus::ListPlay;
            }
            else if (g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListPlay)
            {
                g_sdMp3BrowserFocus = SdMp3BrowserFocus::ListItem;
            }
            saveSdMp3BrowserViewState(g_sdMp3BrowserPath);
            renderSdMp3App(true);
            return;
        case IRCodes::WxKey::Right:
            if (g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListItem)
            {
                g_sdMp3BrowserFocus = SdMp3BrowserFocus::ListPlay;
            }
            else if (g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListPlay)
            {
                g_sdMp3BrowserFocus = SdMp3BrowserFocus::Close;
            }
            saveSdMp3BrowserViewState(g_sdMp3BrowserPath);
            renderSdMp3App(true);
            return;
        case IRCodes::WxKey::Ok:
            if (g_sdMp3BrowserFocus == SdMp3BrowserFocus::Close)
            {
                showSdMp3PlaybackModal();
            }
            else if (g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListItem)
            {
                openBrowserSelection();
            }
            else if (g_sdMp3BrowserFocus == SdMp3BrowserFocus::ListPlay)
            {
                const SdMp3BrowserEntry *entry = sdMp3BrowserEntryAt(g_currentSdMp3Index);
                if (entry != nullptr)
                {
                    if (entry->isDir)
                    {
                        if (entry->playable && buildSdMp3PlaylistFromFolder(String(entry->path), String(), true))
                        {
                            startPlaybackFromPlaylistIndex(g_sdMp3PlaylistIndex);
                        }
                        else if (!entry->playable)
                        {
                            startSelectedSdMp3Playback();
                        }
                        else
                        {
                            showSectionHeading("NO MP3 IN DIR", nullptr, 1200);
                        }
                    }
                    else
                    {
                        startSelectedSdMp3Playback();
                    }
                }
                else
                {
                    renderSdMp3App(true);
                }
            }
            else
            {
                renderSdMp3App(true);
            }
            return;
        case IRCodes::WxKey::VolumeDown:
            return;
        case IRCodes::WxKey::VolumeUp:
            return;
        case IRCodes::WxKey::Cancel:
            showSdMp3PlaybackModal();
            return;
        case IRCodes::WxKey::Menu:
            showSdMp3PlaybackModal();
            return;
        default:
            break;
        }
        return;
    }

    switch (key)
    {
    case IRCodes::WxKey::Up:
        if (!g_sdMp3PlaybackUiActive || !isMp3ButtonBarActive() || g_sdMp3ButtonSel < 0)
        {
            armSdMp3PlaybackControlsInternal();
            renderSdMp3App(true);
        }
        break;
    case IRCodes::WxKey::Down:
        if (!g_sdMp3PlaybackUiActive || !isMp3ButtonBarActive() || g_sdMp3ButtonSel < 0)
        {
            armSdMp3PlaybackControlsInternal();
            renderSdMp3App(true);
        }
        break;
    case IRCodes::WxKey::Left:
        if (isMp3ButtonBarActive())
        {
            g_sdMp3ButtonSel = (g_sdMp3ButtonSel == 0) ? static_cast<int>(kMp3ButtonCount - 1) : (g_sdMp3ButtonSel - 1);
            renderSdMp3App(true);
        }
        break;
    case IRCodes::WxKey::Right:
        if (isMp3ButtonBarActive())
        {
            g_sdMp3ButtonSel = (g_sdMp3ButtonSel + 1) % static_cast<int>(kMp3ButtonCount);
            renderSdMp3App(true);
        }
        break;
    case IRCodes::WxKey::Ok:
        if (!g_sdMp3PlaybackUiActive || !isMp3ButtonBarActive() || g_sdMp3ButtonSel < 0)
        {
            armSdMp3PlaybackControlsInternal();
            renderSdMp3App(true);
            return;
        }
        if (isMp3ButtonBarActive())
        {
            executeMp3ButtonAction();
            return;
        }
        break;
    case IRCodes::WxKey::VolumeDown:
        adjustSdMp3Volume(-1);
        renderSdMp3App(true);
        break;
    case IRCodes::WxKey::VolumeUp:
        adjustSdMp3Volume(+1);
        renderSdMp3App(true);
        break;
    case IRCodes::WxKey::Cancel:
        closeSdMp3PlaybackUi(false);
        break;
    case IRCodes::WxKey::Menu:
        closeSdMp3PlaybackUi(false);
        break;
    default:
        break;
    }
}
