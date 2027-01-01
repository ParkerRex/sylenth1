#include "Filter.h"
#include "ExactComparison.h"

#include <algorithm>
#include <cmath>

namespace synth
{
namespace
{
constexpr float twoPi = 6.28318530717958647692f;

#if defined(__clang__) || defined(__GNUC__)
#define SYNTHIA_ALWAYS_INLINE inline __attribute__((always_inline))
#else
#define SYNTHIA_ALWAYS_INLINE inline
#endif

// Normalize the pole current so its monotonic range is [-1, 1].
// The same saturation in the local feedback and feed-forward paths keeps
// the small-signal slope at unity and the maximum current at 0.6.
SYNTHIA_ALWAYS_INLINE float poleCurrent(float value) noexcept
{
    const auto x = std::clamp(value / 1.2f, -1.0f, 1.0f);
    return 1.2f * x / (1.0f + x * x);
}

SYNTHIA_ALWAYS_INLINE float softClip(float value) noexcept
{
    if (value < -64.0f)
        value = -64.0f;
    else if (value > 64.0f)
        value = 64.0f;

    return value >= 0.0f ? value / (1.0f + value)
                         : value / (1.0f - value);
}

// softClip(softClip(x)) collapses algebraically to clamp(x)/(1 + 2*|clamp(x)|):
// softClip is sign-preserving and maps into (-1, 1), so the outer clamp never
// engages and the two divisions fuse into one.
SYNTHIA_ALWAYS_INLINE float doubleSoftClip(float value) noexcept
{
    if (value < -64.0f)
        value = -64.0f;
    else if (value > 64.0f)
        value = 64.0f;

    return value >= 0.0f ? value / (1.0f + 2.0f * value)
                         : value / (1.0f - 2.0f * value);
}

SYNTHIA_ALWAYS_INLINE float clampKnownFinite(float value, float minimum, float maximum) noexcept
{
    if (value < minimum)
        return minimum;

    if (value > maximum)
        return maximum;

    return value;
}

float clampFast(float value, float minimum, float maximum) noexcept
{
    if (!std::isfinite(value))
        return minimum;

    if (value < minimum)
        return minimum;

    if (value > maximum)
        return maximum;

    return value;
}

SYNTHIA_ALWAYS_INLINE float flushTiny(float value) noexcept
{
    return value > -1.0e-20f && value < 1.0e-20f ? 0.0f : value;
}

SYNTHIA_ALWAYS_INLINE bool isTiny(float value) noexcept
{
    return value > -1.0e-15f && value < 1.0e-15f;
}
} // namespace

void Filter::prepare(double newSampleRate) noexcept
{
    sampleRate = std::isfinite(newSampleRate) && newSampleRate > 0.0 ? newSampleRate : 44100.0;
    reset();
}

void Filter::reset() noexcept
{
    stage.fill(0.0f);
    clippedStage.fill(0.0f);
    previousInput = 0.0f;
    cachedCutoffSemitones = -1.0f;
    cachedEffectiveSampleRate = 0.0f;
    cachedCoefficient = 0.0f;
    feedbackScale = 1.0f;
    cachedDriveAmount = -1.0f;
    cachedResonance = -1.0f;
    cachedDriveGain = 1.0f;
    cachedFeedback = 0.0f;
}

float Filter::process(float input, float midiNote, const SynthParameters& parameters,
                      float cutoffModSemitones) noexcept
{
    preparedNativeTopology = false;
    if (trackingFilter)
    {
        trackingFilter = false;
        currentMix = 0.0f;
        feedbackScale = 1.0f;
        cachedDriveAmount = -1.0f;
        cachedEffectiveSampleRate = 0.0f;
    }
    const auto& filter = parameters.filter;
    if (!filter.enabled)
        return input;

    const auto keytrack = clampKnownFinite(filter.keytrack, -1.0f, 2.0f);
    const auto keytrackSemitones = (midiNote - 60.0f) * keytrack;
    const auto cutoffSemitones = clampKnownFinite(filter.cutoffSemitones + keytrackSemitones + cutoffModSemitones,
                                                  0.0f, 136.0f);
    const auto oversampling = oversamplingFactor(filter.oversampling);
    const auto effectiveSampleRate = static_cast<float>(sampleRate) * static_cast<float>(oversampling);
    const auto driveAmount = clampKnownFinite(filter.drive, 0.0f, 1.0f);
    const auto resonance = clampKnownFinite(filter.resonance, 0.0f, 1.0f);
    const auto useL4FastPath = filter.mode == FilterMode::L4;

    if (std::abs(cachedCutoffSemitones - cutoffSemitones) > 0.000001f
        || std::abs(cachedEffectiveSampleRate - effectiveSampleRate) > 0.001f)
    {
        const auto cutoffHz = clampFast(cutoffSemitonesToHz(cutoffSemitones), 8.0f, 0.45f * effectiveSampleRate);
        const auto safeSampleRate = effectiveSampleRate > 1000.0f ? effectiveSampleRate : 1000.0f;
        const auto normalizedCutoff = twoPi * cutoffHz / safeSampleRate;
        cachedCoefficient = clampFast(normalizedCutoff / (1.0f + normalizedCutoff), 0.00001f, 0.99f);
        cachedCutoffSemitones = cutoffSemitones;
        cachedEffectiveSampleRate = effectiveSampleRate;
    }

    if (std::abs(cachedDriveAmount - driveAmount) > 0.000001f
        || std::abs(cachedResonance - resonance) > 0.000001f)
    {
        cachedDriveGain = 1.0f + driveAmount * 9.0f;
        cachedFeedback = resonance * (3.85f / (1.0f + driveAmount * 1.35f));
        cachedDriveAmount = driveAmount;
        cachedResonance = resonance;
    }

    if (oversampling <= 1)
    {
        previousInput = input;
        const auto value = useL4FastPath
            ? processCoreL4(input, cachedCoefficient, cachedFeedback, cachedDriveGain)
            : processCore(input, cachedCoefficient, cachedFeedback, cachedDriveGain, filter.mode);
        return std::isfinite(value) ? value : 0.0f;
    }

    auto value = 0.0f;
    for (int i = 0; i < oversampling; ++i)
    {
        const auto t = static_cast<float>(i + 1) / static_cast<float>(oversampling);
        const auto subInput = previousInput + (input - previousInput) * t;
        value += useL4FastPath
            ? processCoreL4(subInput, cachedCoefficient, cachedFeedback, cachedDriveGain)
            : processCore(subInput, cachedCoefficient, cachedFeedback, cachedDriveGain, filter.mode);
    }
    previousInput = input;
    value /= static_cast<float>(oversampling);

    return std::isfinite(value) ? value : 0.0f;
}

// Per-block snapshot of every parameter-derived value that is constant within a
// host block. processPrepared() then only re-derives the cutoff-dependent
// coefficient, which can change per sample under modulation.
void Filter::prepareBlock(const SynthParameters& parameters) noexcept
{
    prepareBlock(parameters.filter);
}

void Filter::prepareBlock(const FilterParameters& filter) noexcept
{
    preparedEnabled = filter.enabled;
    preparedWarmDrive = filter.warmDrive;
    preparedNativeTopology = filter.nativeTopology;
    currentMix = 0.0f;
    if (trackingFilter != filter.trackingFilter)
    {
        trackingFilter = filter.trackingFilter;
        cachedDriveAmount = -1.0f;
        cachedEffectiveSampleRate = 0.0f;
    }
    if (!preparedEnabled)
        return;

    preparedKeytrack = clampKnownFinite(filter.keytrack, -1.0f, 2.0f);
    preparedOversampling = oversamplingFactor(filter.oversampling);
    preparedEffectiveSampleRate = static_cast<float>(sampleRate) * static_cast<float>(preparedOversampling);
    preparedMode = filter.mode;
    preparedUseL4 = filter.mode == FilterMode::L4;

    const auto driveAmount = clampKnownFinite(filter.drive, 0.0f, 1.0f);
    const auto resonance = clampKnownFinite(filter.resonance, 0.0f, 1.0f);
    if (trackingFilter && preparedWarmDrive && (preparedUseL4 || preparedMode == FilterMode::L2))
    {
        // Ease into pole current limiting under drive, returning to the
        // tuned ringing path as the loop approaches self-oscillation.
        currentMix = clampFast((driveAmount - 0.5f) * 7.0f, 0.0f, 1.0f)
                   * clampFast((0.9f - resonance) * 2.5f, 0.0f, 1.0f);
    }
    if (std::abs(cachedDriveAmount - driveAmount) > 0.000001f
        || std::abs(cachedResonance - resonance) > 0.000001f
        || cachedSelfOscillation != filter.selfOscillation)
    {
        cachedDriveGain = 1.0f + driveAmount * 9.0f;
        // The native drive controls the input level without multiplying loop gain.
        const auto compensation = trackingFilter ? cachedDriveGain : 1.0f + driveAmount * 1.35f;
        // Ease the upper half of the travel. Keep the low end and full
        // feedback intact, with oscillation near the top of the control.
        auto amount = resonance;
        if (trackingFilter && filter.selfOscillation && resonance > 0.5f)
        {
            const auto upper = 2.0f * resonance - 1.0f;
            // Smooth the transition into ringing. Put more travel around
            // the 4.0 loop-gain threshold without raising maximum feedback.
            const auto ease = upper * upper * (1.0f - upper);
            amount -= (0.55f - 0.18f * upper * upper) * ease;
        }
        cachedFeedback = amount * ((filter.selfOscillation ? 4.35f : 3.85f) / compensation);
        cachedDriveAmount = driveAmount;
        cachedResonance = resonance;
        cachedSelfOscillation = filter.selfOscillation;
        if (filter.selfOscillation && resonance > 0.95f && isTiny(stage[0]) && isTiny(stage[3]))
            stage[0] = 0.00001f;
    }
}

float Filter::processPrepared(float input, float midiNote, const SynthParameters& parameters,
                              float cutoffModSemitones) noexcept
{
    return processPrepared(input, midiNote, parameters.filter, cutoffModSemitones);
}

float Filter::processPrepared(float input, float midiNote, const FilterParameters& parameters,
                              float cutoffModSemitones) noexcept
{
    if (!preparedEnabled)
        return input;

    updateCutoff(midiNote, parameters, cutoffModSemitones);
    return processChannel(input);
}

void Filter::processStereo(Filter& right, float& leftInput, float& rightInput, float note,
                           const FilterParameters& settings, float modulation) noexcept
{
    if (!preparedEnabled)
        return;

    // Only resonance and drive can change between block updates. A reset
    // invalidates cachedDriveAmount, forcing preparation on the next sample.
    if (!exactlyEqual(cachedDriveAmount, settings.drive) || !exactlyEqual(cachedResonance, settings.resonance))
    {
        prepareBlock(settings);
        right.prepareBlock(settings);
    }
    updateCutoff(note, settings, modulation);
    // Share coefficients, never the feedback history or delay samples.
    right.cachedCoefficient = cachedCoefficient;
    right.feedbackScale = feedbackScale;
    right.cachedCutoffSemitones = cachedCutoffSemitones;
    right.cachedEffectiveSampleRate = cachedEffectiveSampleRate;
    leftInput = processChannel(leftInput);
    rightInput = right.processChannel(rightInput);
}

void Filter::updateCutoff(float midiNote, const FilterParameters& parameters, float cutoffModSemitones) noexcept
{
    const auto keytrackSemitones = (midiNote - 60.0f) * preparedKeytrack;
    const auto cutoffSemitones = clampKnownFinite(parameters.cutoffSemitones + keytrackSemitones
                                                      + cutoffModSemitones,
                                                  0.0f, 136.0f);
    if (std::abs(cachedCutoffSemitones - cutoffSemitones) > 0.000001f
        || std::abs(cachedEffectiveSampleRate - preparedEffectiveSampleRate) > 0.001f)
    {
        const auto cutoffHz = clampFast(cutoffSemitonesToHz(cutoffSemitones), 8.0f,
                                        0.45f * preparedEffectiveSampleRate);
        const auto safeSampleRate = preparedEffectiveSampleRate > 1000.0f ? preparedEffectiveSampleRate : 1000.0f;
        const auto normalizedCutoff = twoPi * cutoffHz / safeSampleRate;
        if (trackingFilter)
        {
            // Four identical poles and one feedback sample reach -pi at w
            // when g/(1-g) = 2 sin(w/2). Critical gain is 4 (1 + sin(w/2))^2.
            const auto halfSine = std::sin(0.5f * normalizedCutoff);
            cachedCoefficient = 2.0f * halfSine / (1.0f + 2.0f * halfSine);
            feedbackScale = (1.0f + halfSine) * (1.0f + halfSine);
        }
        else
        {
            cachedCoefficient = clampFast(normalizedCutoff / (1.0f + normalizedCutoff), 0.00001f, 0.99f);
            feedbackScale = 1.0f;
        }
        cachedCutoffSemitones = cutoffSemitones;
        cachedEffectiveSampleRate = preparedEffectiveSampleRate;
    }
}

float Filter::processChannel(float input) noexcept
{
    const auto feedback = cachedFeedback * feedbackScale;
    if (preparedOversampling <= 1)
    {
        previousInput = input;
        const auto value = preparedUseL4
            ? processCoreL4(input, cachedCoefficient, feedback, cachedDriveGain)
            : processCore(input, cachedCoefficient, feedback, cachedDriveGain, preparedMode);
        return std::isfinite(value) ? value : 0.0f;
    }

    auto value = 0.0f;
    for (int i = 0; i < preparedOversampling; ++i)
    {
        const auto t = static_cast<float>(i + 1) / static_cast<float>(preparedOversampling);
        const auto subInput = previousInput + (input - previousInput) * t;
        value += preparedUseL4
            ? processCoreL4(subInput, cachedCoefficient, feedback, cachedDriveGain)
            : processCore(subInput, cachedCoefficient, feedback, cachedDriveGain, preparedMode);
    }
    previousInput = input;
    value /= static_cast<float>(preparedOversampling);

    return std::isfinite(value) ? value : 0.0f;
}

// Block variant: identical per-sample calls so results stay bit-exact with the
// scalar prepared entry; batching keeps filter state hot across the loop.
void Filter::processPreparedBlock(float* samples, const float* midiNote, const SynthParameters& parameters,
                                  const float* cutoffModSemitones, int numSamples) noexcept
{
    if (!preparedEnabled)
        return;

    for (int i = 0; i < numSamples; ++i)
        samples[i] = processPrepared(samples[i], midiNote[i], parameters, cutoffModSemitones[i]);
}

float Filter::cutoffSemitonesToHz(float semitones) noexcept
{
    return semitonesToHz(clampFast(semitones, 0.0f, 136.0f));
}

SYNTHIA_ALWAYS_INLINE float Filter::saturateStage(float value) const noexcept
{
    if (!preparedWarmDrive)
    {
        if (!trackingFilter)
            return softClip(value);

        // A shallow, smooth curve leaves the low-level oscillation in tune.
        return value / (1.0f + .14f * value * value);
    }
    if (currentMix >= 1.0f)
        return poleCurrent(value);
    const auto raw = value;
    // Let each pole saturate earlier with drive, retaining unit slope at zero
    // so the pitch of a ringing filter stays independent of the drive setting.
    const auto scale = trackingFilter ? 1.0f + 0.55f * cachedDriveAmount : 1.0f;
    value = clampFast(value * scale, -3.0f, 3.0f);
    const auto squared = value * value;
    const auto clipped = value * (27.0f + squared) / ((27.0f + 9.0f * squared) * scale);
    return currentMix > 0.0f ? clipped + currentMix * (poleCurrent(raw) - clipped) : clipped;
}

void Filter::processStages(float drivenInput, float coefficient, bool flushState) noexcept
{
    auto previous = drivenInput;
    stage[0] += coefficient * (previous - clippedStage[0]);
    if (flushState)
        stage[0] = flushTiny(stage[0]);
    clippedStage[0] = saturateStage(stage[0]);

    previous = clippedStage[0];
    stage[1] += coefficient * (previous - clippedStage[1]);
    if (flushState)
        stage[1] = flushTiny(stage[1]);
    clippedStage[1] = saturateStage(stage[1]);

    previous = clippedStage[1];
    stage[2] += coefficient * (previous - clippedStage[2]);
    if (flushState)
        stage[2] = flushTiny(stage[2]);
    clippedStage[2] = saturateStage(stage[2]);

    previous = clippedStage[2];
    stage[3] += coefficient * (previous - clippedStage[3]);
    if (flushState)
        stage[3] = flushTiny(stage[3]);
    clippedStage[3] = saturateStage(stage[3]);
}

SYNTHIA_ALWAYS_INLINE float Filter::driveInput(float input, float feedback, float driveGain) const noexcept
{
    float current = 0.0f;
    if (currentMix > 0.0f)
    {
        // Reduce excitation only. Feedback keeps the same small-signal gain.
        current = poleCurrent(input * (1.0f + 3.0f * cachedDriveAmount) - feedback * driveGain * clippedStage[3]);
        if (currentMix >= 1.0f)
            return current;
    }

    // Shape the external signal inside the oversampling loop. Applying this
    // gain to the feedback signal would also detune a ringing filter.
    if (trackingFilter && preparedWarmDrive && cachedDriveAmount > 0.0f)
    {
        // Ease the pre-shaping as resonance rises. Keep the four stage
        // nonlinearities active instead of starving the resonant loop.
        const auto scale = (5.5f - 2.0f * cachedResonance) * cachedDriveAmount;
        const auto scaled = input * scale;
        if (std::abs(scaled) >= 3.0f)
            input = std::copysign(1.0f / scale, input);
        else
        {
            const auto squared = scaled * scaled;
            input *= (27.0f + squared) / (27.0f + 9.0f * squared);
        }
    }
    const auto clipped = doubleSoftClip((input - feedback * clippedStage[3]) * driveGain);
    return clipped + currentMix * (current - clipped);
}

SYNTHIA_ALWAYS_INLINE float Filter::processCoreL4(float input, float coefficient, float feedback, float driveGain) noexcept
{
    const auto drivenInput = driveInput(input, feedback, driveGain);
    processStages(drivenInput, coefficient, isTiny(input));
    return stage[3];
}

SYNTHIA_ALWAYS_INLINE float Filter::processCore(float input, float coefficient, float feedback, float driveGain,
                                                FilterMode mode) noexcept
{
    const auto drivenInput = driveInput(input, feedback, driveGain);
    processStages(drivenInput, coefficient, isTiny(input));

    switch (mode)
    {
        case FilterMode::L2:
            return stage[1];
        case FilterMode::L4:
            return stage[3];
        case FilterMode::B2:
            return (stage[0] - stage[1]) * 2.0f;
        case FilterMode::B4:
            return preparedNativeTopology ? (stage[1] - 2.0f * stage[2] + stage[3]) * 4.0f
                                          : (stage[2] - stage[3]) * 3.0f;
        case FilterMode::H2:
            if (trackingFilter)
                return drivenInput - 2.0f * clippedStage[0] + clippedStage[1];
            return preparedNativeTopology ? input - 2.0f * stage[0] + stage[1] : input - stage[1];
        case FilterMode::H4:
            if (trackingFilter)
                return drivenInput - 4.0f * clippedStage[0] + 6.0f * clippedStage[1]
                       - 4.0f * clippedStage[2] + clippedStage[3];
            return preparedNativeTopology ? input - 4.0f * stage[0] + 6.0f * stage[1] - 4.0f * stage[2] + stage[3]
                                          : input - stage[3];
        case FilterMode::Peak2:
            return stage[1] - (input - stage[1]);
        case FilterMode::Notch2:
            return stage[1] + (input - stage[1]);
        case FilterMode::Notch4:
            return stage[3] + (input - stage[3]);
    }

    return stage[3];
}
} // namespace synth
