#pragma once

#include "SynthParameters.h"

#include <array>

namespace synth
{
class Filter
{
public:
    void prepare(double newSampleRate) noexcept;
    void reset() noexcept;
    float process(float input, float midiNote, const SynthParameters& parameters,
                  float cutoffModSemitones) noexcept;
    void prepareBlock(const SynthParameters& parameters) noexcept;
    float processPrepared(float input, float midiNote, const SynthParameters& parameters,
                          float cutoffModSemitones) noexcept;
    void processPreparedBlock(float* samples, const float* midiNote, const SynthParameters& parameters,
                              const float* cutoffModSemitones, int numSamples) noexcept;

    void prepareBlock(const FilterParameters& parameters) noexcept;
    float processPrepared(float input, float midiNote, const FilterParameters& parameters,
                          float cutoffModSemitones) noexcept;

    // For channels prepared, reset and modulated as a stereo pair by Voice.
    void processStereo(Filter& right, float& leftInput, float& rightInput, float note,
                       const FilterParameters& settings, float modulation) noexcept;
    static float cutoffSemitonesToHz(float semitones) noexcept;

private:
    void updateCutoff(float midiNote, const FilterParameters& parameters, float cutoffModSemitones) noexcept;
    float processChannel(float input) noexcept;
    float driveInput(float input, float feedback, float driveGain) const noexcept;
    void processStages(float drivenInput, float coefficient, bool flushState) noexcept;
    float processCoreL4(float input, float coefficient, float feedback, float driveGain) noexcept;
    float processCore(float input, float coefficient, float feedback, float driveGain,
                      FilterMode mode) noexcept;

    double sampleRate = 44100.0;
    std::array<float, 4> stage {};
    std::array<float, 4> clippedStage {};
    float previousInput = 0.0f;
    float cachedCutoffSemitones = -1.0f;
    float cachedEffectiveSampleRate = 0.0f;
    float cachedCoefficient = 0.0f;
    float feedbackScale = 1.0f;
    float cachedDriveAmount = -1.0f;
    float cachedResonance = -1.0f;
    float cachedDriveGain = 1.0f;
    float cachedFeedback = 0.0f;
    bool preparedEnabled = false;
    bool preparedWarmDrive = false;
    bool preparedNativeTopology = false;
    bool trackingFilter = false;
    bool cachedSelfOscillation = false;
    float currentMix = 0.0f;
    float saturateStage(float value) const noexcept;
    bool preparedUseL4 = false;
    FilterMode preparedMode = FilterMode::L4;
    int preparedOversampling = 1;
    float preparedKeytrack = 0.0f;
    float preparedEffectiveSampleRate = 0.0f;
};
} // namespace synth
