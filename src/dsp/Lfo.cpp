#include "Lfo.h"
#include "ExactComparison.h"

#include <algorithm>
#include <cmath>

namespace synth
{
namespace
{
constexpr float twoPi = 6.28318530717958647692f;
}

void Lfo::prepare(double newSampleRate) noexcept
{
    sampleRate = std::isfinite(newSampleRate) && newSampleRate > 0.0 ? newSampleRate : 44100.0;
    updatePhaseIncrement();
    resetPhase();
}

void Lfo::setRateHz(float newRateHz) noexcept
{
    const auto clampedRate = std::isfinite(newRateHz) ? std::clamp(newRateHz, 0.01f, 100.0f) : 0.01f;
    if (std::abs(clampedRate - rateHz) <= 0.000001f)
        return;

    rateHz = clampedRate;
    updatePhaseIncrement();
}

void Lfo::setShape(LfoShape newShape) noexcept
{
    if (shape == newShape)
        return;

    shape = newShape;
}

void Lfo::setSteps(const float* stepValues, int count, float smooth) noexcept
{
    stepCount = std::clamp(count, 1, lfoMaxSteps);
    stepSmooth = std::isfinite(smooth) ? std::clamp(smooth, 0.0f, 1.0f) : 0.0f;
    if (stepValues == nullptr)
        return;

    for (int i = 0; i < stepCount; ++i)
    {
        const auto raw = stepValues[i];
        steps[static_cast<std::size_t>(i)] = std::isfinite(raw) ? std::clamp(raw, -1.0f, 1.0f) : 0.0f;
    }
}

void Lfo::setPhaseDegrees(float degrees) noexcept
{
    degrees = std::isfinite(degrees) ? std::clamp(degrees, 0.0f, 360.0f) : 0.0f;
    if (exactlyEqual(cachedPhaseDegrees, degrees)) return;
    cachedPhaseDegrees = degrees;
    const auto newPhaseOffset = degrees >= 360.0f ? 0.0f : degrees / 360.0f;
    if (std::abs(newPhaseOffset - phaseOffset) <= 0.000001f)
        return;

    phaseOffset = newPhaseOffset;
}

void Lfo::resetPhase() noexcept
{
    phase = phaseOffset;
    value = valueForPhase(phase);
}

void Lfo::setNormalizedPhase(float normalizedPhase) noexcept
{
    const auto previousPhase = phase;
    phase = std::isfinite(normalizedPhase) ? normalizedPhase - std::floor(normalizedPhase) : 0.0f;
    updateValue(previousPhase);
}

float Lfo::process() noexcept
{
    const auto previousPhase = phase;
    phase += phaseIncrement;
    if (phase >= 1.0f)
        phase -= std::floor(phase);

    updateValue(previousPhase);
    return value;
}

void Lfo::updateValue(float previousPhase) noexcept
{
    // Free-running voices receive their effective phase from the shared clock.
    if (shape == LfoShape::Noise || (shape == LfoShape::SampleHold && phase < previousPhase))
    {
        randomState = randomState * 1664525u + 1013904223u;
        heldRandom = (static_cast<float>((randomState >> 8) & 0x00ffffffu) / 8388607.5f) - 1.0f;
    }
    value = valueForPhase(phase);
}

float Lfo::valueForPhase(float phaseValue) noexcept
{
    phaseValue -= std::floor(phaseValue);

    switch (shape)
    {
        case LfoShape::Sine:
            return std::sin(twoPi * phaseValue);
        case LfoShape::Triangle:
            return 1.0f - 4.0f * std::abs(phaseValue - 0.5f);
        case LfoShape::SawUp:
            return 2.0f * phaseValue - 1.0f;
        case LfoShape::SawDown:
            return 1.0f - 2.0f * phaseValue;
        case LfoShape::Square:
            return phaseValue < 0.5f ? 1.0f : -1.0f;
        case LfoShape::SampleHold:
        case LfoShape::Noise:
            return heldRandom;
        case LfoShape::Step: {
            const auto count = static_cast<float>(stepCount);
            const auto position = phaseValue * count;
            const auto index = std::min(static_cast<int>(position), stepCount - 1);
            const auto current = steps[static_cast<std::size_t>(index)];
            if (stepSmooth <= 0.0001f)
                return current;

            // Crossfade only inside the trailing `stepSmooth` fraction of the
            // step so low smooth values keep the gated stepper character.
            const auto fraction = position - static_cast<float>(index);
            const auto blendStart = 1.0f - stepSmooth;
            if (fraction <= blendStart)
                return current;

            const auto nextIndex = index + 1 < stepCount ? index + 1 : 0;
            const auto next = steps[static_cast<std::size_t>(nextIndex)];
            const auto blend = (fraction - blendStart) / stepSmooth;
            return current + (next - current) * blend;
        }
    }

    return 0.0f;
}

void Lfo::updatePhaseIncrement() noexcept
{
    phaseIncrement = rateHz / static_cast<float>(sampleRate);
}
} // namespace synth
