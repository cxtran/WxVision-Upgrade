#include "mp3_player.h"

#include <FS.h>
#include <SD.h>
#include <esp_heap_caps.h>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

#include "AudioFileSourceID3.h"
#include "AudioFileSourceBuffer.h"
#include "AudioFileSourceSD.h"
#include "AudioGeneratorMP3.h"
#include "AudioOutputI2S.h"
#include "audio_announcer.h"
#include "speaker.h"
#include "display.h"
#include "pins.h"
#include "sd_card.h"
#include "settings.h"

namespace wxv::audio
{
    namespace
    {
        class VisualizerAudioOutputI2S;
        class TrackingAudioGeneratorMP3;

        String g_lastMp3Status = "idle";
        String g_lastMp3Path;
        unsigned int g_lastMp3FrameCount = 0;
        int g_volumePercent = 50;
        uint32_t g_playbackStartMs = 0;
        uint32_t g_playbackElapsedBaseMs = 0;
        uint32_t g_lastKnownFileSize = 0;
        uint32_t g_resumeSeekOffset = 0;
        uint32_t g_referenceDurationMs = 0;
        uint32_t g_seedDurationMs = 0;
        constexpr size_t kMp3StreamBufferPreferredBytes = 192 * 1024;
        constexpr size_t kMp3StreamBufferFallbackBytes = 64 * 1024;
        constexpr size_t kMp3DecoderWorkspaceBytes = AudioGeneratorMP3::preAllocSize();
        constexpr int kI2sDmaBufferCount = 20;
        constexpr int kI2sDmaBufferBytes = 1024;
        constexpr uint8_t kMp3LoopBurstCount = 16;
        constexpr uint32_t kMp3LoopBurstBudgetUs = 10000;
        constexpr uint8_t kMp3CatchupBurstCount = 48;
        constexpr uint32_t kMp3CatchupBudgetUs = 24000;
        constexpr uint32_t kMp3CatchupGapUs = 5000;
        constexpr size_t kVisualizerWindowSamples = 288;
        constexpr uint32_t kSeekBacktrackBytes = 16 * 1024;
        constexpr uint32_t kSeekMinOffsetBytes = 4 * 1024;
        constexpr size_t kEqBandCount = 5;
        constexpr size_t kEqBlockSamples = 96;

        std::unique_ptr<AudioFileSourceSD> g_file;
        std::unique_ptr<AudioFileSourceBuffer> g_bufferedFile;
        std::unique_ptr<AudioFileSourceID3> g_id3;
        std::unique_ptr<AudioOutputI2S> g_out;
        std::unique_ptr<AudioGeneratorMP3> g_mp3;
        VisualizerAudioOutputI2S *g_visualizerOut = nullptr;
        std::unique_ptr<uint8_t, decltype(&heap_caps_free)> g_streamBuffer{nullptr, &heap_caps_free};
        size_t g_streamBufferBytes = 0;
        std::unique_ptr<uint8_t, decltype(&heap_caps_free)> g_decoderWorkspace{nullptr, &heap_caps_free};
        bool g_active = false;
        uint32_t g_lastMp3ServiceUs = 0;
        std::array<uint8_t, kSdMp3VisualizerBandCount> g_visualizerLevels = {};
        std::array<uint8_t, kSdMp3VisualizerBandCount> g_visualizerPeaks = {};
        std::array<int16_t, kVisualizerWindowSamples> g_visualizerWindow = {};
        size_t g_visualizerWindowCount = 0;
        uint32_t g_visualizerLastUpdateMs = 0;
        bool g_visualizerWindowReady = false;
        uint32_t g_stableTotalEstimateMs = 0;
        bool g_stableTotalEstimateLocked = false;
        uint32_t g_decoderBitrate = 0;
        SdMp3EqPreset g_eqPreset = SdMp3EqPreset::Flat;
        uint32_t g_eqSampleRate = 0;
        SdMp3EqPreset g_eqAppliedPreset = SdMp3EqPreset::Flat;
        bool g_eqEnabled = false;
        float g_targetGain = 0.0f;
        unsigned long g_gainRampStartMs = 0;
        constexpr unsigned long kGainRampDurationMs = 250UL;

        struct BiquadCoefficients
        {
            float b0 = 1.0f;
            float b1 = 0.0f;
            float b2 = 0.0f;
            float a1 = 0.0f;
            float a2 = 0.0f;
        };

        struct BiquadState
        {
            float z1 = 0.0f;
            float z2 = 0.0f;
        };

        struct DcBlockState
        {
            float x1 = 0.0f;
            float y1 = 0.0f;
        };

        struct LimiterState
        {
            float gain = 1.0f;
        };

        std::array<BiquadCoefficients, kEqBandCount> g_eqCoeffs = {};
        std::array<BiquadState, kEqBandCount> g_eqStates = {};
        DcBlockState g_eqDcState = {};
        LimiterState g_eqLimiterState = {};
        float g_eqOutputScale = 1.0f;
        float g_eqAttackCoeff = 0.0f;
        float g_eqReleaseCoeff = 0.0f;

        const char *eqPresetNameInternal(SdMp3EqPreset preset)
        {
            switch (preset)
            {
            case SdMp3EqPreset::Bass:
                return "BASS";
            case SdMp3EqPreset::Vocal:
                return "VOCAL";
            case SdMp3EqPreset::Treble:
                return "TREBLE";
            case SdMp3EqPreset::Smile:
                return "SMILE";
            case SdMp3EqPreset::Flat:
            default:
                return "FLAT";
            }
        }

        uint32_t estimateDurationMs(uint32_t fileSize, uint32_t bitrate)
        {
            if (fileSize == 0 || bitrate < 8000 || bitrate > 1024000)
            {
                return 0;
            }

            const uint64_t durationMs = (static_cast<uint64_t>(fileSize) * 8000000ULL) / bitrate;
            constexpr uint64_t kMaxReasonableDurationMs = 24ULL * 60ULL * 60ULL * 1000ULL;
            if (durationMs == 0 || durationMs > kMaxReasonableDurationMs)
            {
                return 0;
            }
            return static_cast<uint32_t>(durationMs);
        }

        uint32_t defaultBitrateForPath(const String &path)
        {
            const int dot = path.lastIndexOf('.');
            if (dot >= 0)
            {
                const String ext = path.substring(dot + 1);
                if (ext.equalsIgnoreCase("wav"))
                {
                    return 1024000U;
                }
                if (ext.equalsIgnoreCase("flac"))
                {
                    return 700000U;
                }
            }
            return 128000U;
        }

        constexpr std::array<float, kEqBandCount> kEqBandFrequenciesHz = {
            100.0f, 250.0f, 1000.0f, 4000.0f, 12000.0f,
        };

        std::array<int8_t, kEqBandCount> eqPresetGains(SdMp3EqPreset preset)
        {
            switch (preset)
            {
            case SdMp3EqPreset::Bass:
                return {6, 4, 0, -2, -2};
            case SdMp3EqPreset::Vocal:
                return {-2, 0, 4, 3, 1};
            case SdMp3EqPreset::Treble:
                return {-2, -1, 1, 4, 6};
            case SdMp3EqPreset::Smile:
                return {4, 2, -2, 2, 4};
            case SdMp3EqPreset::Flat:
            default:
                return {0, 0, 0, 0, 0};
            }
        }

        BiquadCoefficients makePeakingEq(float sampleRate, float centerHz, float q, float gainDb)
        {
            BiquadCoefficients coeffs;
            if (sampleRate <= 0.0f || centerHz <= 0.0f || centerHz >= sampleRate * 0.5f || fabsf(gainDb) < 0.05f)
            {
                return coeffs;
            }

            constexpr float kPi = 3.14159265358979323846f;
            const float A = powf(10.0f, gainDb / 40.0f);
            const float omega = 2.0f * kPi * centerHz / sampleRate;
            const float sinOmega = sinf(omega);
            const float cosOmega = cosf(omega);
            const float alpha = sinOmega / (2.0f * q);

            const float b0 = 1.0f + alpha * A;
            const float b1 = -2.0f * cosOmega;
            const float b2 = 1.0f - alpha * A;
            const float a0 = 1.0f + alpha / A;
            const float a1 = -2.0f * cosOmega;
            const float a2 = 1.0f - alpha / A;

            coeffs.b0 = b0 / a0;
            coeffs.b1 = b1 / a0;
            coeffs.b2 = b2 / a0;
            coeffs.a1 = a1 / a0;
            coeffs.a2 = a2 / a0;
            return coeffs;
        }

        inline int16_t clampSample(float sample)
        {
            const float rounded = roundf(sample);
            if (rounded > 32767.0f)
            {
                return 32767;
            }
            if (rounded < -32768.0f)
            {
                return -32768;
            }
            return static_cast<int16_t>(rounded);
        }

        inline float applySoftClip(float sample)
        {
            constexpr float kSampleLimit = 32768.0f;
            constexpr float kSoftClipStart = 0.82f;

            float normalized = sample / kSampleLimit;
            const float sign = normalized < 0.0f ? -1.0f : 1.0f;
            float magnitude = fabsf(normalized);
            if (magnitude <= kSoftClipStart)
            {
                return sample;
            }

            const float over = min((magnitude - kSoftClipStart) / (1.0f - kSoftClipStart), 1.0f);
            const float eased = (2.0f * over) - (over * over);
            magnitude = kSoftClipStart + ((1.0f - kSoftClipStart) * eased);
            return sign * magnitude * kSampleLimit;
        }

        inline float dcBlockSample(float sample, DcBlockState &state)
        {
            constexpr float kDcBlockR = 0.995f;
            const float y = sample - state.x1 + (kDcBlockR * state.y1);
            state.x1 = sample;
            state.y1 = y;
            return y;
        }

        inline float smoothingCoeff(float sampleRate, float timeMs)
        {
            if (sampleRate <= 0.0f || timeMs <= 0.0f)
            {
                return 0.0f;
            }
            const float samples = (timeMs * 0.001f) * sampleRate;
            if (samples <= 1.0f)
            {
                return 0.0f;
            }
            return expf(-1.0f / samples);
        }

        void resetEqState()
        {
            for (BiquadState &state : g_eqStates)
            {
                state = {};
            }
            g_eqDcState = {};
            g_eqLimiterState = {};
        }

        void rebuildEqForSampleRate(uint32_t sampleRate)
        {
            g_eqSampleRate = sampleRate;
            g_eqAppliedPreset = g_eqPreset;
            resetEqState();

            const std::array<int8_t, kEqBandCount> gains = eqPresetGains(g_eqPreset);
            g_eqEnabled = false;
            float peakResponse = 0.0f;
            int positiveGainSum = 0;
            for (size_t i = 0; i < kEqBandCount; ++i)
            {
                if (gains[i] != 0)
                {
                    g_eqEnabled = true;
                }
                g_eqCoeffs[i] = makePeakingEq(static_cast<float>(sampleRate),
                                              kEqBandFrequenciesHz[i],
                                              0.85f,
                                              static_cast<float>(gains[i]));
                if (gains[i] > 0)
                {
                    positiveGainSum += gains[i];
                    peakResponse += static_cast<float>(gains[i]);
                }
            }
            g_eqOutputScale = 1.0f;
            switch (g_eqPreset)
            {
            case SdMp3EqPreset::Bass:
                g_eqOutputScale = 0.56f;
                break;
            case SdMp3EqPreset::Vocal:
                g_eqOutputScale = 0.64f;
                break;
            case SdMp3EqPreset::Treble:
                g_eqOutputScale = 0.60f;
                break;
            case SdMp3EqPreset::Smile:
                g_eqOutputScale = 0.82f;
                break;
            case SdMp3EqPreset::Flat:
            default:
                g_eqOutputScale = 1.0f;
                break;
            }
            if (peakResponse >= 12.0f)
            {
                g_eqOutputScale = min(g_eqOutputScale, 0.72f);
            }
            else if (peakResponse >= 8.0f)
            {
                g_eqOutputScale = min(g_eqOutputScale, 0.82f);
            }
            else if (peakResponse > 0.0f)
            {
                g_eqOutputScale = min(g_eqOutputScale, 0.90f);
            }
            if (positiveGainSum >= 10)
            {
                g_eqOutputScale = min(g_eqOutputScale, 0.78f);
            }
            g_eqAttackCoeff = smoothingCoeff(static_cast<float>(sampleRate), 3.0f);
            g_eqReleaseCoeff = smoothingCoeff(static_cast<float>(sampleRate), 120.0f);
        }

        void applyEqToMonoBlock(int16_t *samples, size_t sampleCount, uint32_t sampleRate)
        {
            if (samples == nullptr || sampleCount == 0)
            {
                return;
            }
            if (sampleRate == 0)
            {
                sampleRate = 44100U;
            }

            if (g_eqSampleRate != sampleRate || g_eqAppliedPreset != g_eqPreset)
            {
                rebuildEqForSampleRate(sampleRate);
            }
            if (!g_eqEnabled)
            {
                return;
            }

            float peak = 0.0f;
            float processed[kEqBlockSamples] = {};
            for (size_t sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex)
            {
                float y = static_cast<float>(samples[sampleIndex]);
                for (size_t i = 0; i < kEqBandCount; ++i)
                {
                    const BiquadCoefficients &c = g_eqCoeffs[i];
                    BiquadState &s = g_eqStates[i];
                    const float out = c.b0 * y + s.z1;
                    s.z1 = c.b1 * y - c.a1 * out + s.z2;
                    s.z2 = c.b2 * y - c.a2 * out;
                    y = out;
                }
                processed[sampleIndex] = y;
                peak = max(peak, fabsf(y));
            }

            float outputScale = g_eqOutputScale;
            int positiveGainSum = 0;
            for (const int8_t gain : eqPresetGains(g_eqPreset))
            {
                if (gain > 0)
                {
                    positiveGainSum += gain;
                }
            }
            if (peak > 29500.0f)
            {
                outputScale = min(outputScale, 29500.0f / peak);
            }
            else if (positiveGainSum >= 10 && peak > 27500.0f)
            {
                outputScale = min(outputScale, 27500.0f / peak);
            }

            constexpr float kLimiterThreshold = 26000.0f;
            for (size_t sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex)
            {
                float y = dcBlockSample(processed[sampleIndex] * outputScale, g_eqDcState);
                const float absSample = fabsf(y);
                const float targetGain = absSample > kLimiterThreshold ? (kLimiterThreshold / absSample) : 1.0f;
                const float coeff = targetGain < g_eqLimiterState.gain ? g_eqAttackCoeff : g_eqReleaseCoeff;
                g_eqLimiterState.gain = targetGain + (coeff * (g_eqLimiterState.gain - targetGain));
                y *= g_eqLimiterState.gain;
                samples[sampleIndex] = clampSample(applySoftClip(y));
            }
        }

        uint8_t scaleVisualizerLevel(uint32_t avgAbs, size_t bandIndex, size_t bandCount)
        {
            const float normalized = min(1.0f, static_cast<float>(avgAbs) / 9000.0f);
            const float curved = sqrtf(normalized);
            const float center = static_cast<float>(bandCount - 1) * 0.5f;
            const float distance = center > 0.0f ? fabsf(static_cast<float>(bandIndex) - center) / center : 0.0f;
            const float bandBias = 1.10f - 0.20f * distance;
            return static_cast<uint8_t>(constrain(static_cast<int>(lroundf(curved * bandBias * 100.0f)), 0, 100));
        }

        void clearVisualizer()
        {
            g_visualizerLevels.fill(0);
            g_visualizerPeaks.fill(0);
            g_visualizerWindow.fill(0);
            g_visualizerWindowCount = 0;
            g_visualizerLastUpdateMs = 0;
            g_visualizerWindowReady = false;
        }

        void resetTrackEstimates()
        {
            g_stableTotalEstimateMs = 0;
            g_stableTotalEstimateLocked = false;
            g_decoderBitrate = 0;
            g_seedDurationMs = 0;
            g_eqSampleRate = 0;
        }

        void updateVisualizerFromWindow()
        {
            if (!g_visualizerWindowReady || g_visualizerWindowCount == 0)
            {
                return;
            }

            constexpr size_t kProbeSamplesPerBand = 24;
            for (size_t band = 0; band < kSdMp3VisualizerBandCount; ++band)
            {
                const size_t start = (g_visualizerWindowCount * band) / kSdMp3VisualizerBandCount;
                const size_t end = (g_visualizerWindowCount * (band + 1)) / kSdMp3VisualizerBandCount;
                if (end <= start)
                {
                    continue;
                }

                const size_t span = end - start;
                const size_t stride = max<size_t>(1, span / kProbeSamplesPerBand);
                uint64_t absSum = 0;
                size_t sampleCount = 0;
                for (size_t i = start; i < end; i += stride)
                {
                    absSum += static_cast<uint32_t>(abs(static_cast<int>(g_visualizerWindow[i])));
                    ++sampleCount;
                }
                if (sampleCount == 0)
                {
                    continue;
                }

                const uint8_t target = scaleVisualizerLevel(static_cast<uint32_t>(absSum / sampleCount),
                                                            band, kSdMp3VisualizerBandCount);
                const uint8_t current = g_visualizerLevels[band];
                uint8_t blended = 0;
                if (target >= current)
                {
                    blended = static_cast<uint8_t>((current * 3 + target * 5 + 4) / 8);
                }
                else
                {
                    blended = static_cast<uint8_t>((current * 6 + target * 2 + 4) / 8);
                    if (blended >= current && current > 0)
                    {
                        blended = current - 1;
                    }
                }
                g_visualizerLevels[band] = blended;

                if (blended >= g_visualizerPeaks[band])
                {
                    g_visualizerPeaks[band] = blended;
                }
                else
                {
                    g_visualizerPeaks[band] = static_cast<uint8_t>(max<int>(0, static_cast<int>(g_visualizerPeaks[band]) - 2));
                }
            }

            g_visualizerLastUpdateMs = millis();
            g_visualizerWindowReady = false;
        }

        class VisualizerAudioOutputI2S : public AudioOutputI2S
        {
        public:
            void setDiscardMs(uint32_t discardMs)
            {
                discardMicrosRemaining_ = static_cast<uint64_t>(discardMs) * 1000ULL;
            }

            uint32_t playedMs() const
            {
                return static_cast<uint32_t>(playedMicros_ / 1000ULL);
            }

            bool ConsumeSample(int16_t sample[2]) override
            {
                const int16_t mixed = static_cast<int16_t>((static_cast<int32_t>(sample[0]) + static_cast<int32_t>(sample[1])) / 2);
                const uint32_t sampleRate = hertz > 0 ? static_cast<uint32_t>(hertz) : 44100U;
                const uint32_t sampleMicros = max<uint32_t>(1U, 1000000UL / sampleRate);

                if (discardMicrosRemaining_ > 0)
                {
                    discardMicrosRemaining_ = (discardMicrosRemaining_ > sampleMicros)
                                                  ? (discardMicrosRemaining_ - sampleMicros)
                                                  : 0;
                    return true;
                }

                if (!g_visualizerWindowReady && g_visualizerWindowCount < g_visualizerWindow.size())
                {
                    g_visualizerWindow[g_visualizerWindowCount++] = mixed;
                    if (g_visualizerWindowCount >= g_visualizerWindow.size())
                    {
                        g_visualizerWindowReady = true;
                    }
                }
                const bool consumed = AudioOutputI2S::ConsumeSample(sample);
                if (consumed)
                {
                    playedMicros_ += sampleMicros;
                }
                return consumed;
            }

        private:
            uint64_t playedMicros_ = 0;
            uint64_t discardMicrosRemaining_ = 0;
        };

        class TrackingAudioGeneratorMP3 : public AudioGeneratorMP3
        {
        public:
            using AudioGeneratorMP3::AudioGeneratorMP3;

            bool loop() override
            {
                if (!running)
                {
                    goto done;
                }

                while (running && pendingIndex_ < pendingCount_)
                {
                    if (!output->ConsumeSample(pendingSamples_[pendingIndex_]))
                    {
                        goto done;
                    }
                    ++pendingIndex_;
                }
                pendingCount_ = 0;
                pendingIndex_ = 0;

                do
                {
                    size_t blockCount = 0;
                    const uint32_t outputRate = (lastRate > 0) ? lastRate : 44100U;

                    while (blockCount < kEqBlockSamples)
                    {
                        if ((samplePtr >= synth->pcm.length) && (nsCount >= nsCountMax))
                        {
retry:
                            if (Input() == MAD_FLOW_STOP)
                            {
                                return false;
                            }

                            if (!DecodeNextFrame())
                            {
                                if (stream->error == MAD_ERROR_BUFLEN)
                                {
                                    audioLogger->printf_P(PSTR("MP3:ERROR_BUFLEN %d\n"), unrecoverableErrors_);
                                    if (++unrecoverableErrors_ >= 3)
                                    {
                                        unrecoverableErrors_ = 0;
                                        stop();
                                        return running;
                                    }
                                }
                                else
                                {
                                    unrecoverableErrors_ = 0;
                                }
                                goto retry;
                            }
                            samplePtr = 9999;
                            nsCount = 0;
                            if (frame != nullptr && frame->header.bitrate > 0)
                            {
                                g_decoderBitrate = static_cast<uint32_t>(frame->header.bitrate);
                            }
                        }

                        if (!GetOneSample(lastSample))
                        {
                            audioLogger->printf_P(PSTR("G1S failed\n"));
                            running = false;
                            goto done;
                        }
                        if (lastChannels == 1)
                        {
                            lastSample[1] = lastSample[0];
                        }

                        monoBlock_[blockCount] = static_cast<int16_t>(
                            (static_cast<int32_t>(lastSample[0]) + static_cast<int32_t>(lastSample[1])) / 2);
                        ++blockCount;
                    }

                    applyEqToMonoBlock(monoBlock_, blockCount, outputRate);
                    for (size_t i = 0; i < blockCount; ++i)
                    {
                        pendingSamples_[i][0] = monoBlock_[i];
                        pendingSamples_[i][1] = monoBlock_[i];
                    }
                    pendingCount_ = blockCount;
                    pendingIndex_ = 0;

                    while (running && pendingIndex_ < pendingCount_)
                    {
                        if (!output->ConsumeSample(pendingSamples_[pendingIndex_]))
                        {
                            goto done;
                        }
                        ++pendingIndex_;
                    }
                    pendingCount_ = 0;
                    pendingIndex_ = 0;
                } while (running);

            done:
                file->loop();
                output->loop();
                return running;
            }

        private:
            int16_t monoBlock_[kEqBlockSamples] = {};
            int16_t pendingSamples_[kEqBlockSamples][2] = {};
            size_t pendingCount_ = 0;
            size_t pendingIndex_ = 0;
            int unrecoverableErrors_ = 0;
        };

        float volumePercentToGain(int volumePercent)
        {
            const int clamped = constrain(volumePercent, 0, 100);
            return static_cast<float>(clamped) / 100.0f;
        }

        void applyCurrentOutputGain()
        {
            if (!g_out)
            {
                return;
            }

            float gain = g_targetGain;
            if (g_gainRampStartMs != 0)
            {
                const unsigned long elapsed = millis() - g_gainRampStartMs;
                if (elapsed >= kGainRampDurationMs)
                {
                    g_gainRampStartMs = 0;
                }
                else
                {
                    gain = g_targetGain * (static_cast<float>(elapsed) / static_cast<float>(kGainRampDurationMs));
                }
            }

            g_out->SetGain(constrain(gain, 0.0f, 1.0f));
        }

        int effectiveAudioVolumePercent(int contentPercent)
        {
            return constrain(contentPercent, 0, 100);
        }

        void cleanupPlayback(bool reenableSpeaker)
        {
            if (g_mp3)
            {
                g_mp3->stop();
            }
            if (g_out)
            {
                g_out->stop();
            }
            if (g_id3)
            {
            g_id3->close();
        }
        if (g_bufferedFile)
        {
            g_bufferedFile->close();
        }
        if (g_file)
        {
            g_file->close();
            }

        g_mp3.reset();
        g_out.reset();
        g_visualizerOut = nullptr;
        g_id3.reset();
        g_bufferedFile.reset();
        g_file.reset();
        g_streamBuffer.reset();
        g_streamBufferBytes = 0;
        g_decoderWorkspace.reset();
        g_active = false;
        g_lastMp3ServiceUs = 0;
        g_playbackStartMs = 0;
        g_playbackElapsedBaseMs = 0;
        g_resumeSeekOffset = 0;
        g_referenceDurationMs = 0;
        g_targetGain = 0.0f;
        g_gainRampStartMs = 0;
        clearVisualizer();
        resetTrackEstimates();

        if (reenableSpeaker)
        {
            setupSpeaker();
        }
        }

        uint8_t *allocateStreamBuffer(size_t preferredBytes, size_t &allocatedBytes, bool &usedPsram)
        {
            usedPsram = false;
            allocatedBytes = 0;

            const size_t psramSizes[] = {
                preferredBytes,
                160 * 1024,
                128 * 1024,
                96 * 1024,
                kMp3StreamBufferFallbackBytes,
            };
            const size_t internalSizes[] = {
                kMp3StreamBufferFallbackBytes,
                48 * 1024,
                32 * 1024,
            };

            if (psramFound())
            {
                for (size_t bytes : psramSizes)
                {
                    uint8_t *ptr = static_cast<uint8_t *>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                    if (ptr != nullptr)
                    {
                        usedPsram = true;
                        allocatedBytes = bytes;
                        return ptr;
                    }
                }
            }

            for (size_t bytes : internalSizes)
            {
                uint8_t *ptr = static_cast<uint8_t *>(heap_caps_malloc(bytes, MALLOC_CAP_8BIT));
                if (ptr != nullptr)
                {
                    allocatedBytes = bytes;
                    return ptr;
                }
            }

            return nullptr;
        }

        bool hasMp3Extension(const char *name)
        {
            if (name == nullptr)
            {
                return false;
            }

            const char *ext = strrchr(name, '.');
            return ext != nullptr && strcasecmp(ext, ".mp3") == 0;
        }

        bool appendMp3Path(const char *entryPath,
                           Mp3PathList *dynamicPaths,
                           char (*boundedPaths)[kSdMp3PathMaxLen],
                           size_t maxCount,
                           size_t &count)
        {
            if (entryPath == nullptr || entryPath[0] == '\0' || count >= maxCount)
            {
                return count >= maxCount;
            }

            if (boundedPaths != nullptr)
            {
                strlcpy(boundedPaths[count], entryPath, kSdMp3PathMaxLen);
            }
            else if (dynamicPaths != nullptr)
            {
                dynamicPaths->push_back(String(entryPath));
            }

            ++count;
            return count >= maxCount;
        }

        bool collectMp3InDir(File &dir,
                             Mp3PathList *dynamicPaths,
                             char (*boundedPaths)[kSdMp3PathMaxLen],
                             size_t maxCount,
                             size_t &count,
                             uint8_t depth)
        {
            if (!dir || !dir.isDirectory())
            {
                return false;
            }

            uint16_t entriesVisited = 0;
            File entry = dir.openNextFile();
            while (entry)
            {
                ++entriesVisited;
                if ((entriesVisited % 8U) == 0U)
                {
                    delay(0);
                }

                if (entry.isDirectory())
                {
                    if (depth > 0 && collectMp3InDir(entry, dynamicPaths, boundedPaths, maxCount, count, depth - 1))
                    {
                        entry.close();
                        return true;
                    }
                }
                else if (hasMp3Extension(entry.name()))
                {
                    const char *entryPath = entry.path();
                    if (entryPath == nullptr || entryPath[0] == '\0')
                    {
                        entryPath = entry.name();
                    }

                    if (entryPath != nullptr && entryPath[0] != '\0')
                    {
                        if (appendMp3Path(entryPath, dynamicPaths, boundedPaths, maxCount, count))
                        {
                            entry.close();
                            return true;
                        }
                    }
                }

                entry.close();
                entry = dir.openNextFile();
            }

            return false;
        }
    } // namespace

    size_t listSdMp3Files(Mp3PathList &paths, size_t maxCount)
    {
        paths.clear();

        if (maxCount == 0)
        {
            return 0;
        }

        if (!wxv::storage::isMounted() && !wxv::storage::begin())
        {
            return 0;
        }

        File root = SD.open("/mp3");
        if (!root)
        {
            root = SD.open("/MP3");
        }
        if (!root)
        {
            root = SD.open("/Audio/music");
        }
        if (!root)
        {
            root = SD.open("/");
        }
        if (!root)
        {
            return 0;
        }

        size_t count = 0;
        collectMp3InDir(root, &paths, nullptr, maxCount, count, 8);
        root.close();
        return paths.size();
    }

    size_t listSdMp3FilesBounded(char (*paths)[kSdMp3PathMaxLen], size_t maxCount)
    {
        if (paths == nullptr || maxCount == 0)
        {
            return 0;
        }

        for (size_t i = 0; i < maxCount; ++i)
        {
            paths[i][0] = '\0';
        }

        if (!wxv::storage::isMounted() && !wxv::storage::begin())
        {
            return 0;
        }

        File root = SD.open("/mp3");
        if (!root)
        {
            root = SD.open("/MP3");
        }
        if (!root)
        {
            root = SD.open("/Audio/music");
        }
        if (!root)
        {
            root = SD.open("/");
        }
        if (!root)
        {
            return 0;
        }

        size_t count = 0;
        collectMp3InDir(root, nullptr, paths, maxCount, count, 8);
        root.close();
        return count;
    }

    bool testSdFileRead(const String &path, size_t &bytesRead, String &status, size_t probeBytes)
    {
        bytesRead = 0;
        status = "not started";

        if (path.isEmpty())
        {
            status = "empty path";
            return false;
        }

        if (!wxv::storage::isMounted() && !wxv::storage::begin())
        {
            status = "sd mount failed";
            return false;
        }

        File file = SD.open(path, FILE_READ);
        if (!file)
        {
            status = "open failed";
            return false;
        }

        uint8_t buffer[256];
        size_t remaining = probeBytes;

        while (remaining > 0)
        {
            const size_t chunk = min(remaining, sizeof(buffer));
            const size_t n = file.read(buffer, chunk);
            if (n == 0)
            {
                break;
            }
            bytesRead += n;
            remaining -= n;
        }

        file.close();

        if (bytesRead == 0)
        {
            status = "read 0 bytes";
            return false;
        }

        status = (bytesRead >= probeBytes) ? "probe ok" : "short read";
        return true;
    }

    bool findFirstSdMp3(String &path)
    {
        path = "";
        Mp3PathList paths;
        if (listSdMp3Files(paths, 1) == 0)
        {
            return false;
        }

        path = paths.front();
        return true;
    }

    bool startSdMp3(const String &path,
                    int volumePercent,
                    uint32_t startMs,
                    uint32_t referenceDurationMs,
                    uint32_t resumeFilePos,
                    uint32_t resumeFileSize)
    {
        if (wxv::announce::isActive())
        {
            wxv::announce::stop();
        }

        stopSdMp3();

        g_lastMp3Status = "start";
        g_lastMp3Path = path;
        g_lastMp3FrameCount = 0;
        g_volumePercent = constrain(volumePercent, 0, 100);
        g_lastKnownFileSize = 0;
        g_playbackElapsedBaseMs = startMs;
        g_resumeSeekOffset = 0;
        g_referenceDurationMs = referenceDurationMs;

        if (path.isEmpty())
        {
            g_lastMp3Status = "empty path";
            showSectionHeading("NO SD MP3", nullptr, 1200);
            return false;
        }

        if (!wxv::storage::isMounted() && !wxv::storage::begin())
        {
            g_lastMp3Status = "sd mount failed";
            showSectionHeading("SD MOUNT ERR", nullptr, 1200);
            return false;
        }

        File probe = SD.open(path, FILE_READ);
        if (!probe)
        {
            g_lastMp3Status = "open failed";
            showSectionHeading("MP3 OPEN ERR", nullptr, 1200);
            return false;
        }
        probe.close();

        releaseSpeaker();

        g_file.reset(new (std::nothrow) AudioFileSourceSD(path.c_str()));
        g_visualizerOut = new (std::nothrow) VisualizerAudioOutputI2S();
        g_out.reset(g_visualizerOut);

        if (!g_file || !g_out || !g_file->isOpen())
        {
            g_lastMp3Status = "alloc/open failed";
            cleanupPlayback(true);
            showSectionHeading("MP3 INIT ERR", nullptr, 1200);
            return false;
        }

        g_lastKnownFileSize = g_file->getSize();
        clearVisualizer();
        resetTrackEstimates();
        g_seedDurationMs = estimateDurationMs(g_lastKnownFileSize, defaultBitrateForPath(path));
        if (referenceDurationMs > 0)
        {
            const uint32_t minPlausibleReferenceMs =
                (g_seedDurationMs > 0) ? max<uint32_t>(10000UL, g_seedDurationMs / 4U) : 0U;
            if (minPlausibleReferenceMs == 0 || referenceDurationMs >= minPlausibleReferenceMs)
            {
                g_stableTotalEstimateMs = referenceDurationMs;
                g_stableTotalEstimateLocked = true;
            }
        }
        if (g_stableTotalEstimateMs == 0)
        {
            g_stableTotalEstimateMs = g_seedDurationMs;
        }

        uint32_t discardMs = 0;
        uint32_t targetOffset = 0;
        if (resumeFilePos > 0 && g_lastKnownFileSize > kSeekMinOffsetBytes)
        {
            const uint32_t effectiveFileSize =
                (resumeFileSize > 0) ? resumeFileSize : g_lastKnownFileSize;
            targetOffset = min(resumeFilePos, effectiveFileSize > 0 ? (effectiveFileSize - 1U) : resumeFilePos);
        }
        else if (startMs > 0 && referenceDurationMs > 0 && g_lastKnownFileSize > kSeekMinOffsetBytes)
        {
            const uint64_t targetOffset64 =
                (static_cast<uint64_t>(g_lastKnownFileSize) * static_cast<uint64_t>(startMs)) /
                static_cast<uint64_t>(referenceDurationMs);
            targetOffset =
                static_cast<uint32_t>(min<uint64_t>(targetOffset64, static_cast<uint64_t>(g_lastKnownFileSize - 1U)));
        }

        if (targetOffset > kSeekMinOffsetBytes)
        {
            const uint32_t backtrack = min<uint32_t>(kSeekBacktrackBytes, targetOffset / 2U);
            const uint32_t seekOffset = targetOffset - backtrack;
            if (g_file->seek(static_cast<int32_t>(seekOffset), SEEK_SET))
            {
                g_resumeSeekOffset = seekOffset;
                discardMs = startMs;
                if (targetOffset > 0 && startMs > 0)
                {
                    discardMs = startMs -
                                static_cast<uint32_t>((static_cast<uint64_t>(startMs) * seekOffset) / targetOffset);
                }
            }
            else
            {
                g_file->seek(0, SEEK_SET);
            }
        }

        bool usedPsram = false;
        size_t streamBufferBytes = 0;
        g_streamBuffer.reset(allocateStreamBuffer(kMp3StreamBufferPreferredBytes, streamBufferBytes, usedPsram));
        if (!g_streamBuffer)
        {
            g_lastMp3Status = "buffer alloc failed";
            cleanupPlayback(true);
            showSectionHeading("MP3 BUF ERR", nullptr, 1200);
            return false;
        }
        g_streamBufferBytes = streamBufferBytes;

        bool usedPsramDecoder = false;
        size_t decoderWorkspaceBytes = 0;
        g_decoderWorkspace.reset(allocateStreamBuffer(kMp3DecoderWorkspaceBytes, decoderWorkspaceBytes, usedPsramDecoder));
        if (!g_decoderWorkspace || decoderWorkspaceBytes < kMp3DecoderWorkspaceBytes)
        {
            g_lastMp3Status = "decoder alloc failed";
            cleanupPlayback(true);
            showSectionHeading("MP3 INIT ERR", nullptr, 1200);
            return false;
        }

        g_bufferedFile.reset(new (std::nothrow) AudioFileSourceBuffer(g_file.get(), g_streamBuffer.get(), g_streamBufferBytes));
        if (!g_bufferedFile)
        {
            g_lastMp3Status = "buffer alloc failed";
            cleanupPlayback(true);
            showSectionHeading("MP3 INIT ERR", nullptr, 1200);
            return false;
        }

        g_id3.reset(new (std::nothrow) AudioFileSourceID3(g_bufferedFile.get()));
        if (!g_id3 || !g_bufferedFile->isOpen())
        {
            g_lastMp3Status = "id3 alloc failed";
            cleanupPlayback(true);
            showSectionHeading("MP3 INIT ERR", nullptr, 1200);
            return false;
        }

        g_mp3.reset(new (std::nothrow) TrackingAudioGeneratorMP3(g_decoderWorkspace.get(),
                                                                 static_cast<int>(kMp3DecoderWorkspaceBytes)));
        if (!g_mp3)
        {
            g_lastMp3Status = "decoder alloc failed";
            cleanupPlayback(true);
            showSectionHeading("MP3 INIT ERR", nullptr, 1200);
            return false;
        }

        g_out->SetPinout(I2S_BCLK_PIN, I2S_LRC_PIN, I2S_DOUT_PIN);
        g_out->SetBuffers(kI2sDmaBufferCount, kI2sDmaBufferBytes);
#if SOC_CLK_APLL_SUPPORTED
        g_out->SetUseAPLL();
#endif
        // The MAX98357A path is a single-speaker output, so downmix stereo
        // content instead of dropping one side or relying on board strapping.
        g_out->SetOutputModeMono(true);
        g_targetGain = volumePercentToGain(effectiveAudioVolumePercent(g_volumePercent));
        g_gainRampStartMs = millis();
        g_out->SetGain(0.0f);
        if (g_visualizerOut != nullptr)
        {
            g_visualizerOut->setDiscardMs(discardMs);
        }

        if (!g_mp3->begin(g_id3.get(), g_out.get()))
        {
            g_lastMp3Status = "begin failed";
            cleanupPlayback(true);
            showSectionHeading("MP3 BEGIN ERR", nullptr, 1200);
            return false;
        }

        g_lastMp3Status = (usedPsram || usedPsramDecoder) ? "playing psram" : "playing heap";
        g_playbackStartMs = millis();
        g_active = true;
        g_lastMp3ServiceUs = micros();
        applyCurrentOutputGain();
        return true;
    }

    void tickSdMp3()
    {
        if (!g_active || !g_mp3)
        {
            return;
        }

        if (!g_mp3->isRunning())
        {
            g_lastMp3Status = "done";
            cleanupPlayback(true);
            return;
        }

        const uint32_t burstStartUs = micros();
        const uint32_t sinceLastServiceUs =
            (g_lastMp3ServiceUs == 0) ? 0 : (burstStartUs - g_lastMp3ServiceUs);
        const bool catchupMode = sinceLastServiceUs >= kMp3CatchupGapUs;
        const uint8_t burstIterations = catchupMode ? kMp3CatchupBurstCount : kMp3LoopBurstCount;
        const uint32_t burstBudgetUs = catchupMode ? kMp3CatchupBudgetUs : kMp3LoopBurstBudgetUs;
        uint8_t iterations = 0;
        while (g_active && g_mp3 && g_mp3->isRunning())
        {
            if (!g_mp3->loop())
            {
                g_lastMp3Status = (g_lastMp3FrameCount == 0) ? "decode err" : "done";
                cleanupPlayback(true);
                return;
            }

            ++g_lastMp3FrameCount;
            ++iterations;

            if (iterations >= burstIterations || (micros() - burstStartUs) >= burstBudgetUs)
            {
                break;
            }
        }
        g_lastMp3ServiceUs = micros();
        if (g_visualizerWindowReady)
        {
            updateVisualizerFromWindow();
            g_visualizerWindowCount = 0;
        }
        applyCurrentOutputGain();
    }

    void stopSdMp3()
    {
        if (!g_active && !g_mp3 && !g_out && !g_id3 && !g_file)
        {
            return;
        }

        g_lastMp3Status = "stopped";
        cleanupPlayback(true);
    }

    bool isSdMp3Active()
    {
        return g_active;
    }

    bool pauseSdMp3ForInterruption(SdMp3ResumeState &state)
    {
        state = SdMp3ResumeState{};
        if (!isSdMp3Active())
        {
            return false;
        }

        const SdMp3PlaybackState playbackState = getSdMp3PlaybackState();
        const char *activePath = playbackState.path;
        if (activePath == nullptr || activePath[0] == '\0')
        {
            return false;
        }

        state.valid = true;
        state.path = String(activePath);
        state.elapsedMs = playbackState.elapsedMs;
        state.estimatedTotalMs = playbackState.estimatedTotalMs;
        state.filePos = playbackState.filePos;
        state.fileSize = playbackState.fileSize;
        state.volumePercent = playbackState.volumePercent;
        stopSdMp3();
        return true;
    }

    bool resumeSdMp3AfterInterruption(const SdMp3ResumeState &state)
    {
        if (!state.valid || state.path.isEmpty())
        {
            return false;
        }
        return startSdMp3(state.path,
                          state.volumePercent,
                          state.elapsedMs,
                          state.estimatedTotalMs,
                          state.filePos,
                          state.fileSize);
    }

    bool setSdMp3VolumePercent(int volumePercent)
    {
        g_volumePercent = constrain(volumePercent, 0, 100);
        g_targetGain = volumePercentToGain(effectiveAudioVolumePercent(g_volumePercent));
        if (g_out)
        {
            applyCurrentOutputGain();
            return true;
        }
        return true;
    }

    int sdMp3VolumePercent()
    {
        return g_volumePercent;
    }

    SdMp3EqPreset cycleSdMp3EqPreset()
    {
        const uint8_t next = (static_cast<uint8_t>(g_eqPreset) + 1U) % 5U;
        g_eqPreset = static_cast<SdMp3EqPreset>(next);
        return g_eqPreset;
    }

    SdMp3EqPreset sdMp3EqPreset()
    {
        return g_eqPreset;
    }

    const char *sdMp3EqPresetName(SdMp3EqPreset preset)
    {
        return eqPresetNameInternal(preset);
    }

    bool playSdMp3(const String &path)
    {
        if (!startSdMp3(path, g_volumePercent))
        {
            return false;
        }

        showSectionHeading("PLAYING MP3", path.c_str(), 1000);
        while (isSdMp3Active())
        {
            tickSdMp3();
            delay(0);
        }

        if (g_lastMp3FrameCount == 0)
        {
            showSectionHeading("MP3 DECODE ERR", nullptr, 1200);
            return false;
        }

        showSectionHeading("MP3 DONE", path.c_str(), 1000);
        return true;
    }

    bool playFirstSdMp3(String *playedPath)
    {
        String path;
        if (!findFirstSdMp3(path))
        {
            g_lastMp3Status = "no mp3 found";
            showSectionHeading("NO SD MP3", nullptr, 1200);
            return false;
        }

        if (playedPath != nullptr)
        {
            *playedPath = path;
        }

        return playSdMp3(path);
    }

    const char *lastMp3Status()
    {
        return g_lastMp3Status.c_str();
    }

    const char *lastMp3Path()
    {
        return g_lastMp3Path.c_str();
    }

    unsigned int lastMp3FrameCount()
    {
        return g_lastMp3FrameCount;
    }

    SdMp3PlaybackState getSdMp3PlaybackState()
    {
        SdMp3PlaybackState state;
        state.active = g_active;
        state.fileSize = g_lastKnownFileSize;
        state.volumePercent = g_volumePercent;
        state.frameCount = g_lastMp3FrameCount;
        state.path = g_lastMp3Path.c_str();
        state.status = g_lastMp3Status.c_str();
        state.vizLevels = g_visualizerLevels;
        state.vizPeaks = g_visualizerPeaks;
        state.vizLastUpdateMs = g_visualizerLastUpdateMs;

        if (!g_active)
        {
            return state;
        }

        state.elapsedMs = g_playbackElapsedBaseMs + (millis() - g_playbackStartMs);
        if (g_id3)
        {
            state.filePos = g_id3->getPos();
            if (state.fileSize == 0)
            {
                state.fileSize = g_id3->getSize();
            }
        }
        else if (g_file)
        {
            state.filePos = g_file->getPos();
            if (state.fileSize == 0)
            {
                state.fileSize = g_file->getSize();
            }
        }

        if (g_bufferedFile)
        {
            const uint32_t bufferedAhead = g_bufferedFile->getFillLevel();
            state.filePos = (state.filePos > bufferedAhead) ? (state.filePos - bufferedAhead) : 0U;
        }

        uint32_t candidateEstimateMs = 0;
        if (state.fileSize > 0 && state.filePos > 0)
        {
            const uint32_t effectivePos = min(state.filePos, state.fileSize);
            const uint32_t minProbePos = min<uint32_t>(24576UL, max<uint32_t>(4096UL, state.fileSize / 100U));
            if (effectivePos >= minProbePos)
            {
                const uint64_t projectedMs =
                    (static_cast<uint64_t>(state.elapsedMs) * static_cast<uint64_t>(state.fileSize)) /
                    static_cast<uint64_t>(effectivePos);
                if (projectedMs > 0 && projectedMs <= (24ULL * 60ULL * 60ULL * 1000ULL))
                {
                    candidateEstimateMs = static_cast<uint32_t>(projectedMs);
                }
            }
        }
        if (candidateEstimateMs == 0 && g_decoderBitrate > 0)
        {
            candidateEstimateMs = estimateDurationMs(state.fileSize, g_decoderBitrate);
        }
        if (candidateEstimateMs == 0)
        {
            candidateEstimateMs = g_seedDurationMs;
        }

        if (g_referenceDurationMs > 0)
        {
            g_stableTotalEstimateMs = g_referenceDurationMs;
            g_stableTotalEstimateLocked = true;
        }
        else if (candidateEstimateMs > 0)
        {
            if (g_stableTotalEstimateMs == 0)
            {
                g_stableTotalEstimateMs = candidateEstimateMs;
            }
            else
            {
                // Bias toward the newer position-based estimate so the displayed
                // total can converge downward when the initial seed was too long.
                g_stableTotalEstimateMs =
                    static_cast<uint32_t>((static_cast<uint64_t>(g_stableTotalEstimateMs) + (2ULL * candidateEstimateMs)) / 3ULL);
            }
        }

        if (candidateEstimateMs > 0 &&
            state.fileSize > 0 &&
            state.filePos >= (state.fileSize * 95ULL) / 100ULL)
        {
            g_stableTotalEstimateMs = max(state.elapsedMs, candidateEstimateMs);
        }

        state.estimatedTotalMs = max(state.elapsedMs, g_stableTotalEstimateMs);

        return state;
    }
}
