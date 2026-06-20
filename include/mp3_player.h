#pragma once

#include <Arduino.h>
#include <array>
#include <vector>
#include "psram_utils.h"

using Mp3PathList = std::vector<String, wxv::memory::PsramAllocator<String>>;

namespace wxv::audio
{
    constexpr size_t kSdMp3VisualizerBandCount = 12;

    enum class SdMp3EqPreset : uint8_t
    {
        Flat = 0,
        Bass,
        Vocal,
        Treble,
        Smile
    };

    struct SdMp3PlaybackState
    {
        bool active = false;
        uint32_t elapsedMs = 0;
        uint32_t estimatedTotalMs = 0;
        uint32_t filePos = 0;
        uint32_t fileSize = 0;
        int volumePercent = 50;
        unsigned int frameCount = 0;
        const char *path = nullptr;
        const char *status = nullptr;
        std::array<uint8_t, kSdMp3VisualizerBandCount> vizLevels = {};
        std::array<uint8_t, kSdMp3VisualizerBandCount> vizPeaks = {};
        uint32_t vizLastUpdateMs = 0;
    };

    struct SdMp3ResumeState
    {
        bool valid = false;
        String path;
        uint32_t elapsedMs = 0;
        uint32_t estimatedTotalMs = 0;
        uint32_t filePos = 0;
        uint32_t fileSize = 0;
        int volumePercent = 50;
    };

    constexpr size_t kSdMp3PathMaxLen = 128;
    size_t listSdMp3Files(Mp3PathList &paths, size_t maxCount = 8);
    size_t listSdMp3FilesBounded(char (*paths)[kSdMp3PathMaxLen], size_t maxCount = 8);
    bool testSdFileRead(const String &path, size_t &bytesRead, String &status, size_t probeBytes = 4096);
    bool findFirstSdMp3(String &path);
    bool startSdMp3(const String &path,
                    int volumePercent = 50,
                    uint32_t startMs = 0,
                    uint32_t referenceDurationMs = 0,
                    uint32_t resumeFilePos = 0,
                    uint32_t resumeFileSize = 0);
    void tickSdMp3();
    void stopSdMp3();
    bool isSdMp3Active();
    bool pauseSdMp3ForInterruption(SdMp3ResumeState &state);
    bool resumeSdMp3AfterInterruption(const SdMp3ResumeState &state);
    SdMp3EqPreset cycleSdMp3EqPreset();
    SdMp3EqPreset sdMp3EqPreset();
    const char *sdMp3EqPresetName(SdMp3EqPreset preset);
    bool setSdMp3VolumePercent(int volumePercent);
    int sdMp3VolumePercent();
    bool playSdMp3(const String &path);
    bool playFirstSdMp3(String *playedPath = nullptr);
    const char *lastMp3Status();
    const char *lastMp3Path();
    unsigned int lastMp3FrameCount();
    SdMp3PlaybackState getSdMp3PlaybackState();
}
