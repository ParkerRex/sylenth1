#include "Envelope.h"
#include "ExactComparison.h"

#include <algorithm>
#include <cmath>

namespace synth
{
void Envelope::prepare(double newSampleRate) noexcept
{
    sampleRate = std::isfinite(newSampleRate) && newSampleRate > 0.0 ? newSampleRate : 44100.0;
    updateCachedRates();
    reset();
}

void Envelope::setSettings(EnvelopeSettings newSettings) noexcept
{
    newSettings.attackMs = std::max(0.0f, newSettings.attackMs);
    newSettings.decayMs = std::max(0.0f, newSettings.decayMs);
    newSettings.sustain = std::clamp(newSettings.sustain, 0.0f, 1.0f);
    newSettings.releaseMs = std::max(0.0f, newSettings.releaseMs);
    if (newSettings.curved == settings.curved
        && std::abs(newSettings.attackMs - settings.attackMs) <= 0.000001f
        && std::abs(newSettings.decayMs - settings.decayMs) <= 0.000001f
        && std::abs(newSettings.sustain - settings.sustain) <= 0.000001f
        && std::abs(newSettings.releaseMs - settings.releaseMs) <= 0.000001f)
    {
        return;
    }

    if (stage == EnvelopeStage::Sustain && !exactlyEqual(newSettings.sustain, settings.sustain))
        sustainSamplesRemaining = static_cast<int>(samplesForMs(3.0f));

    const auto previousSegment = stage == EnvelopeStage::Attack ? attackSamples : decaySamples;
    const auto previousReleaseSamples = releaseSamples;
    settings = newSettings;
    updateCachedRates();
    if (stage == EnvelopeStage::Attack || stage == EnvelopeStage::Decay)
    {
        const auto duration = stage == EnvelopeStage::Attack ? attackSamples : decaySamples;
        if (!exactlyEqual(duration, previousSegment))
            segmentElapsed *= duration / previousSegment;
    }
    // Keep the completed fraction of the release when its duration changes.
    if (stage == EnvelopeStage::Release && !exactlyEqual(releaseSamples, previousReleaseSamples))
        releaseSamplesElapsed *= releaseSamples / previousReleaseSamples;
}

void Envelope::reset() noexcept
{
    stage = EnvelopeStage::Idle;
    segmentElapsed = 0.0f;
    sustainSamplesRemaining = 0;
    value = 0.0f;
    releaseStart = 0.0f;
    releaseSamplesElapsed = 0.0f;
}

void Envelope::noteOn() noexcept
{
    segmentElapsed = 0.0f;
    sustainSamplesRemaining = 0;
    releaseSamplesElapsed = 0.0f;
    stage = settings.attackMs <= 0.0f ? EnvelopeStage::Decay : EnvelopeStage::Attack;
    if (settings.attackMs <= 0.0f)
        value = 1.0f;
}

void Envelope::noteOff() noexcept
{
    if (stage == EnvelopeStage::Idle)
        return;

    releaseStart = value;
    releaseSamplesElapsed = 0.0f;
    stage = settings.releaseMs <= 0.0f ? EnvelopeStage::Idle : EnvelopeStage::Release;
    if (stage == EnvelopeStage::Idle)
        value = 0.0f;
}

float Envelope::process() noexcept
{
    if (stage == EnvelopeStage::Idle)
        return value;

    if (settings.curved && (stage == EnvelopeStage::Attack || stage == EnvelopeStage::Decay))
    {
        const bool rising = stage == EnvelopeStage::Attack;
        const auto duration = rising ? attackSamples : decaySamples;
        const auto target = rising ? 1.0f : settings.sustain;
        const auto remaining = duration - segmentElapsed;
        if (remaining <= 1.0f)
        {
            value = target;
            segmentElapsed = 0.0f;
            stage = rising ? EnvelopeStage::Decay : EnvelopeStage::Sustain;
        }
        else
        {
            // Ratio of consecutive residuals of a cubic charging curve.
            // Use the finite difference directly to avoid subtracting two
            // almost equal levels on long sweeps. Retriggers stay continuous.
            const auto k = rising ? 0.40f : 0.20f;
            const auto bend = rising ? 0.09f : 0.065f;
            const auto t = remaining / duration;
            const auto h = 1.0f / duration;
            const auto linear = 1.0f - k - bend;
            const auto slope = linear + k * (2.0f * t - h)
                + bend * (3.0f * t * (t - h) + h * h);
            const auto step = slope / (remaining * (linear + t * (k + bend * t)));
            value += (target - value) * step;
            segmentElapsed += 1.0f;
        }
    }
    else if (stage == EnvelopeStage::Attack)
    {
        value += attackIncrement;
        if (value >= 1.0f)
        {
            value = 1.0f;
            stage = EnvelopeStage::Decay;
        }
    }
    else if (stage == EnvelopeStage::Decay)
    {
        if (settings.decayMs <= 0.0f)
        {
            value = settings.sustain;
            stage = EnvelopeStage::Sustain;
        }
        else
        {
            value -= decayDecrement;
            if (value <= settings.sustain)
            {
                value = settings.sustain;
                stage = EnvelopeStage::Sustain;
            }
        }
    }
    else if (stage == EnvelopeStage::Sustain && sustainSamplesRemaining > 0)
    {
        value += (settings.sustain - value) / static_cast<float>(sustainSamplesRemaining);
        if (--sustainSamplesRemaining == 0)
            value = settings.sustain;
    }
    else if (stage == EnvelopeStage::Release)
    {
        releaseSamplesElapsed += 1.0f;
        const auto progress = std::min(1.0f, releaseSamplesElapsed / releaseSamples);
        const auto remaining = 1.0f - progress;
        value = releaseStart * (settings.curved ? remaining * remaining : remaining);
        if (progress >= 1.0f)
        {
            value = 0.0f;
            stage = EnvelopeStage::Idle;
        }
    }

    return value;
}

float Envelope::samplesForMs(float ms) const noexcept
{
    return std::max(1.0f, static_cast<float>(sampleRate) * ms / 1000.0f);
}

void Envelope::updateCachedRates() noexcept
{
    attackSamples = samplesForMs(settings.attackMs);
    decaySamples = samplesForMs(settings.decayMs);
    releaseSamples = samplesForMs(settings.releaseMs);
    attackIncrement = settings.attackMs <= 0.0f ? 1.0f : 1.0f / attackSamples;
    decayDecrement = settings.decayMs <= 0.0f ? 1.0f : (1.0f - settings.sustain) / decaySamples;
}
} // namespace synth
