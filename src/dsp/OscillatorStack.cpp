#include "OscillatorStack.h"
#include "ExactComparison.h"

#include <algorithm>
#include <cmath>

namespace synth
{
namespace
{
constexpr float pi = 3.14159265358979323846f;

#if defined(__clang__) || defined(__GNUC__)
#define SYNTHIA_ALWAYS_INLINE inline __attribute__((always_inline))
#else
#define SYNTHIA_ALWAYS_INLINE inline
#endif

float wrapUnit(float value) noexcept
{
    value -= std::floor(value);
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

// Only for values proven finite by construction (e.g. derived from an
// already-clamped cached base frequency); skips the isfinite guard.
SYNTHIA_ALWAYS_INLINE float clampKnownFinite(float value, float minimum, float maximum) noexcept
{
    if (value < minimum)
        return minimum;

    if (value > maximum)
        return maximum;

    return value;
}

float clampUnitFast(float value) noexcept
{
    return clampFast(value, 0.0f, 1.0f);
}

int clampIntFast(int value, int minimum, int maximum) noexcept
{
    if (value < minimum)
        return minimum;

    if (value > maximum)
        return maximum;

    return value;
}
// A shared Fourier bank, built before processing. Both tables in each
// crossfade contain only partials below Nyquist, even during pitch bends.
struct SawBank
{
    static constexpr int length = 8192;
    static constexpr int limits[] {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24,
        28, 32, 36, 40, 44, 48, 56, 64, 72, 80, 88, 96, 112, 128, 144,
        160, 176, 192, 224, 256, 288, 320, 352, 384, 448, 512, 576, 640, 704, 768
    };
    static constexpr int rows = static_cast<int>(std::size(limits));
    float waves[rows][length + 1] {};
    int rowForCount[limits[rows - 1] + 1] {};

    SawBank()
    {
        double sine[length];
        for (int i = 0; i < length; ++i)
            sine[i] = -2.0 * std::sin(6.283185307179586 * i / length) / 3.141592653589793;
        double sum[length] {};
        int harmonic = 1;
        for (int row = 0; row < rows; ++row)
        {
            for (; harmonic <= limits[row]; ++harmonic)
            {
                rowForCount[harmonic] = harmonic == limits[row] ? row : row - 1;
                const double weight = 1.0 / harmonic;
                for (int i = 0; i < length; ++i)
                    sum[i] += sine[(i * harmonic) % length] * weight;
            }
            for (int i = 0; i < length; ++i)
                waves[row][i] = static_cast<float>(sum[i]);
        }
    }

    void select(float increment, int& row, float& fade) const noexcept
    {
        const auto count = 0.5f / std::max(1.0e-9f, increment);
        row = count >= limits[rows - 1] ? rows - 1
            : std::max(1, rowForCount[static_cast<int>(count)]);
        const auto next = row == rows - 1 ? 832 : limits[row + 1];
        fade = std::clamp((count - static_cast<float>(limits[row]))
            / static_cast<float>(next - limits[row]), 0.0f, 1.0f);
    }

    float read(float phase, int row, float fade) const noexcept
    {
        const auto x = std::isfinite(phase) ? phase * length : 0.0f;
        const auto i = static_cast<int>(x) & (length - 1);
        const auto f = x - static_cast<int>(x);
        const auto sample = [&](const float* wave) { return wave[i] + f * (wave[i + 1] - wave[i]); };
        const auto lo = sample(waves[row - 1]);
        return lo + fade * (sample(waves[row]) - lo);
    }
};

const SawBank& sawBank()
{
    static const SawBank bank;
    return bank;
}
} // namespace

void OscillatorStack::prepare(double newSampleRate) noexcept
{
    sampleRate = std::isfinite(newSampleRate) && newSampleRate > 0.0 ? newSampleRate : 44100.0;
    cachedBaseFrequencyValid = false;
    nativePitchValid = false;
    (void) sawBank();
    reset(0.0f);
}

void OscillatorStack::prepareNative(double newSampleRate, int slot, int voice)
{
    prepare(newSampleRate);
    spectrum = std::make_unique<OscillatorSpectrum>(sampleRate, slot, voice);
}

void OscillatorStack::reset(float randomOnNote) noexcept
{
    const auto basePhase = wrapUnit((randomOnNote + 1.0f) * 0.5f);
    resetState(basePhase);
}

void OscillatorStack::resetToPhase(float normalizedPhase) noexcept
{
    resetState(wrapUnit(normalizedPhase));
}

void OscillatorStack::resetState(float basePhase) noexcept
{
    for (int i = 0; i < maxStackCount; ++i)
        phases[static_cast<std::size_t>(i)] = wrapUnit(basePhase + 0.173f * static_cast<float>(i));

    subPhase = wrapUnit(basePhase * 0.5f);
    syncMasterPhase = basePhase;
    noiseState = 0x76543210u ^ static_cast<unsigned int>((basePhase * 16777215.0f) + 1.0f);
    cachedBaseFrequencyValid = false;
    cachedDetunedIncrementStackCount = -1;
    cachedDetunedMasterIncrement = -1.0f;
}

void OscillatorStack::resetNativePhase(float normalizedPhase) noexcept
{
    resetState(wrapUnit(std::isfinite(normalizedPhase) ? normalizedPhase : 0.0f));
    phases.fill(wrapUnit(std::isfinite(normalizedPhase) ? normalizedPhase : 0.0f));
}

OscillatorStack::StereoSample OscillatorStack::renderNative(float midiNote,
                                                            const LayerOscillatorParameters& parameters,
                                                            float pitchModSemitones, float phaseModDegrees,
                                                            int copyIndex, int copies, bool fourier, bool spreadCopies) noexcept
{
    StereoSample output;
    const auto count = clampIntFast(parameters.voices, 0, maxStackCount);
    if (count == 0)
        return output;

    const auto rate = static_cast<float>(sampleRate);
    const auto note = midiNote + static_cast<float>(parameters.octave * 12 + parameters.note)
        + parameters.fineCents * 0.01f + pitchModSemitones;
    if (!nativePitchValid || !exactlyEqual(nativePitch, note))
    {
        nativePitch = note;
        nativePitchValid = std::isfinite(note);
        nativeBaseIncrement = clampFast(midiNoteToHz(note), 1.0f, rate * 0.45f) / rate;
    }
    const auto detune = clampUnitFast(parameters.detune);
    // Interleave the copies within one pitch and stereo span, as for a single larger stack.
    copies = clampIntFast(copies, 1, maxStackCount);
    copyIndex = clampIntFast(copyIndex, 0, copies - 1);
    const int total = count * copies;
    updateDetuneRatios(count, detune, copyIndex, copies);
    auto gain = 0.7f * clampFast(parameters.level, 0.0f, 4.0f) * inverseSqrtForCount(count);
    if (copies > 1)
    {
        // The allocator already normalizes independent voices. At zero spread the copies
        // sum coherently. Fade out the extra compensation over the first cent per side.
        const auto coherence = 1.0f - std::min(1.0f, detuneOffsetCents(1, 2, detune));
        gain *= 1.0f + coherence * (inverseSqrtForCount(copies) - 1.0f);
    }
    const auto spread = clampUnitFast(parameters.stereo);
    const auto phaseOffset = clampFast(phaseModDegrees, -720.0f, 720.0f) / 360.0f;
    if (cachedNativePanCount != count || !exactlyEqual(cachedNativePan, parameters.pan)
        || !exactlyEqual(cachedNativeStereo, spread) || cachedSpanPan != spreadCopies)
    {
        cachedNativePanCount = count;
        cachedSpanPan = spreadCopies;
        cachedNativePan = parameters.pan;
        cachedNativeStereo = spread;
        for (int index = 0; index < count; ++index)
        {
            const auto position = index * copies + copyIndex;
            const auto voicePan = total > 1
                ? (2.0f * static_cast<float>(position) / static_cast<float>(total - 1) - 1.0f) * spread
                : 0.0f;
            const auto centre = clampFast(parameters.pan, -1.0f, 1.0f);
            const auto pan = spreadCopies ? centre + voicePan * (1.0f - std::abs(centre))
                                          : clampFast(parameters.pan + voicePan, -1.0f, 1.0f);
            const auto angle = (pan + 1.0f) * pi * 0.25f;
            nativePanLeft[static_cast<std::size_t>(index)] = pan >= 1.0f ? 0.0f : std::cos(angle);
            nativePanRight[static_cast<std::size_t>(index)] = pan <= -1.0f ? 0.0f : std::sin(angle);
        }
    }
    const auto* bank = fourier ? &sawBank() : nullptr;
    // Keep retriggers phase-locked and interleaved copies equivalent to a
    // single wider stack. Fade in the motion over the first cent of detune.
    const bool moving = spreadCopies && !parameters.retrigger && copies == 1 && count > 1
        && detune > 0.0f && std::isfinite(nativeBaseIncrement)
        && OscillatorSpectrum::supports(parameters.waveform);
    auto* colour = moving ? spectrum.get() : nullptr;
    const auto depth = colour ? std::min(1.0f, detuneOffsetCents(1, 2, detune)) : 0.0f;
    if (colour)
        colour->advance(count);
    for (int index = 0; index < count; ++index)
    {
        auto& storedPhase = phases[static_cast<std::size_t>(index)];
        auto phase = exactlyEqual(phaseOffset, 0.0f) ? storedPhase : wrapUnit(storedPhase + phaseOffset);
        const auto i = static_cast<std::size_t>(index);
        const auto base = nativeBaseIncrement * detuneRatios[i];
        const auto ratio = colour ? 1.0f + depth * (colour->ratio(index) - 1.0f) : 1.0f;
        const auto increment = clampFast(base * ratio, 1.0f / rate, 0.45f);
        if (colour && count == 4 && index >= 2)
            phase = wrapUnit(phase + (index == 2 ? -0.125f : 0.125f) * depth);
        const auto triangle = [increment](float position) noexcept {
            const auto correction = [increment](float value) noexcept {
                if (value >= 1.0f) value -= 1.0f;
                const auto distance = std::min(value, 1.0f - value);
                if (distance >= increment)
                    return 0.0f;
                const auto remainder = 1.0f - distance / increment;
                return increment * remainder * remainder * remainder / 3.0f;
            };
            return 1.0f - 4.0f * std::abs(position - 0.5f)
                + 4.0f * correction(position) - 4.0f * correction(position + 0.5f);
        };
        auto value = 0.0f;
        // The increment includes pitch modulation, sample rate and detune.
        // Match it exactly. Phase and the two sample interpolations stay live.
        auto& blend = sawBlends[static_cast<std::size_t>(index)];
        const auto saw = [&](float position) noexcept {
            if (bank == nullptr)
                return renderSaw(position, increment);
            if (!exactlyEqual(blend.increment, increment))
            {
                bank->select(increment, blend.row, blend.fade);
                blend.increment = increment;
            }
            return bank->read(position, blend.row, blend.fade);
        };
        // The difference between two ramp phases is a DC-free pulse.
        const auto pulse = [&](float width) noexcept {
            if (bank == nullptr)
                return renderPulse(phase, increment, width) + (1.0f - 2.0f * width);
            const auto shifted = phase < width ? phase + (1.0f - width) : phase - width;
            return saw(shifted) - saw(phase);
        };
        switch (parameters.waveform)
        {
            case OscillatorSlotWaveform::Saw: value = saw(phase); break;
            case OscillatorSlotWaveform::Pulse: value = pulse(0.5f); break;
            case OscillatorSlotWaveform::HalfPulse: value = pulse(0.25f); break;
            case OscillatorSlotWaveform::QuarterPulse: value = pulse(0.125f); break;
            case OscillatorSlotWaveform::Noise: value = renderNoise(); break;
            case OscillatorSlotWaveform::Sine: value = std::sin(2.0f * pi * phase); break;
            case OscillatorSlotWaveform::Triangle: value = triangle(phase); break;
            case OscillatorSlotWaveform::SawTriangle:
                value = 0.5f * (saw(phase) + triangle(phase));
                break;
        }
        if (colour)
        {
            const auto extra = colour->sample(index, note, phase, increment, parameters.waveform,
                                              nativePanLeft[i], nativePanRight[i], parameters.pan, spread);
            const auto scale = parameters.invert ? -gain * depth : gain * depth;
            output.left += scale * extra.left;
            output.right += scale * extra.right;
        }
        advancePhase(storedPhase, increment);
        const auto sample = value * gain * (parameters.invert ? -1.0f : 1.0f);
        output.left += sample * nativePanLeft[static_cast<std::size_t>(index)];
        output.right += sample * nativePanRight[static_cast<std::size_t>(index)];
    }
    output.left = std::isfinite(output.left) ? output.left : 0.0f;
    output.right = std::isfinite(output.right) ? output.right : 0.0f;
    return output;
}

float OscillatorStack::renderSample(float midiNote, const SynthParameters& parameters,
                                    float pitchModSemitones, float pulseWidthMod) noexcept
{
    return renderSample(midiNote, parameters.osc, pitchModSemitones, pulseWidthMod);
}

float OscillatorStack::renderSample(float midiNote, const OscillatorParameters& osc,
                                    float pitchModSemitones, float pulseWidthMod) noexcept
{
    const auto stackCount = clampIntFast(osc.stackCount, 1, maxStackCount);
    const auto sampleRateFloat = static_cast<float>(sampleRate);
    const auto maxOscFrequency = sampleRateFloat * 0.45f;
    const auto minOscIncrement = 1.0f / sampleRateFloat;
    const auto maxOscIncrement = maxOscFrequency / sampleRateFloat;
    const auto basePitch = midiNote
        + osc.pitchSemitones
        + osc.fineCents / 100.0f
        + pitchModSemitones;
    auto baseFrequency = cachedBaseFrequency;
    if (!cachedBaseFrequencyValid
        || !std::isfinite(basePitch)
        || std::abs(cachedBasePitch - basePitch) > 0.000001f
        || std::abs(cachedMaxFrequency - maxOscFrequency) > 0.001f)
    {
        baseFrequency = clampFast(midiNoteToHz(basePitch), 1.0f, maxOscFrequency);
        cachedBaseFrequency = baseFrequency;
        cachedBasePitch = basePitch;
        cachedMaxFrequency = maxOscFrequency;
        cachedBaseFrequencyValid = std::isfinite(basePitch);
    }
    const auto syncAmount = clampUnitFast(osc.syncAmount);
    const auto masterIncrement = clampKnownFinite(baseFrequency / sampleRateFloat, minOscIncrement, maxOscIncrement);
    const auto previousMaster = syncMasterPhase;
    advancePhase(syncMasterPhase, masterIncrement);
    const auto syncWrapped = syncAmount > 0.001f && syncMasterPhase < previousMaster;

    const auto stackDetune = clampUnitFast(osc.stackDetune);
    const auto sawLevel = clampUnitFast(osc.sawLevel);
    const auto pulseLevel = clampUnitFast(osc.pulseLevel);
    const auto subLevel = clampUnitFast(osc.subLevel);
    const auto noiseLevel = clampUnitFast(osc.noiseLevel);
    if (cachedDetuneStackCount != stackCount || std::abs(cachedDetuneAmount - stackDetune) > 0.000001f)
        updateDetuneRatios(stackCount, stackDetune);

    if (sawLevel > 0.0f && pulseLevel <= 0.0f && subLevel <= 0.0f
        && noiseLevel <= 0.0f && syncAmount <= 0.001f)
    {
        auto stackedSaw = 0.0f;
        for (int i = 0; i < stackCount; ++i)
        {
            const auto increment = clampFast(masterIncrement * detuneRatios[static_cast<std::size_t>(i)],
                                             minOscIncrement, maxOscIncrement);
            auto& phase = phases[static_cast<std::size_t>(i)];
            stackedSaw += renderSaw(phase, increment);
            advancePhase(phase, increment);
        }

        const auto compensation = 0.7f / std::max(1.0f, sawLevel);
        return clampFast(stackedSaw * inverseSqrtForCount(stackCount) * sawLevel * compensation,
                         -1.2f, 1.2f);
    }

    auto stacked = 0.0f;
    const auto syncSlaveRatio = 1.0f + syncAmount * 4.0f;
    const auto pulseWidth = clampFast(osc.pulseWidth + pulseWidthMod * 0.45f, 0.05f, 0.95f);

    for (int i = 0; i < stackCount; ++i)
    {
        if (syncWrapped)
            phases[static_cast<std::size_t>(i)] = syncMasterPhase;

        const auto increment = clampFast(masterIncrement * detuneRatios[static_cast<std::size_t>(i)] * syncSlaveRatio,
                                         minOscIncrement, maxOscIncrement);

        auto& phase = phases[static_cast<std::size_t>(i)];
        auto voice = 0.0f;
        if (sawLevel > 0.0f)
            voice += sawLevel * renderSaw(phase, increment);

        if (pulseLevel > 0.0f)
        {
            auto pulsePhase = phase;
            voice += pulseLevel * renderPulse(pulsePhase, increment, pulseWidth);
        }

        advancePhase(phase, increment);
        stacked += voice;
    }

    stacked *= inverseSqrtForCount(stackCount);

    auto sub = 0.0f;
    if (subLevel > 0.0f)
    {
        const auto octave = clampIntFast(osc.subOctave, 1, 3);
        const auto subIncrement = clampFast((baseFrequency / static_cast<float>(1 << octave)) / sampleRateFloat,
                                            0.0f, 0.49f);
        sub = subLevel * renderSub(subPhase, osc.subWave, osc.subPulseWidth);
        advancePhase(subPhase, subIncrement);
    }

    const auto noise = noiseLevel > 0.0f ? noiseLevel * renderNoise() : 0.0f;
    const auto levelSum = sawLevel + pulseLevel + subLevel + noiseLevel;
    const auto compensation = 0.7f / std::max(1.0f, levelSum);
    return clampFast((stacked + sub + noise) * compensation, -1.2f, 1.2f);
}

float OscillatorStack::renderSawStack(float midiNote, const OscillatorParameters& osc,
                                      float pitchModSemitones, float outputGain) noexcept
{
    const auto stackCount = clampIntFast(osc.stackCount, 1, maxStackCount);
    const auto sampleRateFloat = static_cast<float>(sampleRate);
    const auto maxOscFrequency = sampleRateFloat * 0.45f;
    const auto minOscIncrement = 1.0f / sampleRateFloat;
    const auto maxOscIncrement = maxOscFrequency / sampleRateFloat;
    const auto basePitch = midiNote
        + osc.pitchSemitones
        + osc.fineCents / 100.0f
        + pitchModSemitones;
    auto baseFrequency = cachedBaseFrequency;
    if (!cachedBaseFrequencyValid
        || !std::isfinite(basePitch)
        || std::abs(cachedBasePitch - basePitch) > 0.000001f
        || std::abs(cachedMaxFrequency - maxOscFrequency) > 0.001f)
    {
        baseFrequency = clampFast(midiNoteToHz(basePitch), 1.0f, maxOscFrequency);
        cachedBaseFrequency = baseFrequency;
        cachedBasePitch = basePitch;
        cachedMaxFrequency = maxOscFrequency;
        cachedBaseFrequencyValid = std::isfinite(basePitch);
    }

    const auto masterIncrement = clampKnownFinite(baseFrequency / sampleRateFloat, minOscIncrement, maxOscIncrement);
    advancePhase(syncMasterPhase, masterIncrement);

    const auto stackDetune = clampUnitFast(osc.stackDetune);
    if (cachedDetuneStackCount != stackCount || std::abs(cachedDetuneAmount - stackDetune) > 0.000001f)
        updateDetuneRatios(stackCount, stackDetune);
    if (cachedDetunedIncrementStackCount != stackCount
        || std::abs(cachedDetunedMasterIncrement - masterIncrement) > 0.000000001f)
    {
        updateDetunedIncrements(stackCount, masterIncrement, minOscIncrement, maxOscIncrement);
    }

    const auto renderDetunedSaw = [this](int index) noexcept {
        const auto arrayIndex = static_cast<std::size_t>(index);
        const auto increment = detunedIncrements[arrayIndex];
        auto& phase = phases[arrayIndex];
        const auto sample = renderSaw(phase, increment);
        advancePhase(phase, increment);
        return sample;
    };

    auto stackedSaw = 0.0f;
    switch (stackCount)
    {
        case 1:
            stackedSaw = renderDetunedSaw(0);
            break;
        case 2:
            stackedSaw = renderDetunedSaw(0) + renderDetunedSaw(1);
            break;
        case 3:
            stackedSaw = renderDetunedSaw(0) + renderDetunedSaw(1) + renderDetunedSaw(2);
            break;
        case 4:
            stackedSaw = renderDetunedSaw(0) + renderDetunedSaw(1) + renderDetunedSaw(2) + renderDetunedSaw(3);
            break;
        default:
            for (int i = 0; i < stackCount; ++i)
                stackedSaw += renderDetunedSaw(i);
            break;
    }

    return clampFast(stackedSaw * outputGain, -1.2f, 1.2f);
}

// Block variant of renderSawStack: identical per-sample math and cache logic so
// results stay bit-exact with the scalar entry; only the block-constant detune
// ratio check is hoisted, and phases stay register-resident across the loop.
void OscillatorStack::renderSawStackBlock(const float* midiNote, const float* pitchModSemitones,
                                          float analogPitchMod, const OscillatorParameters& osc,
                                          float outputGain, float* out, int numSamples) noexcept
{
    const auto stackCount = clampIntFast(osc.stackCount, 1, maxStackCount);
    const auto sampleRateFloat = static_cast<float>(sampleRate);
    const auto maxOscFrequency = sampleRateFloat * 0.45f;
    const auto minOscIncrement = 1.0f / sampleRateFloat;
    const auto maxOscIncrement = maxOscFrequency / sampleRateFloat;

    const auto stackDetune = clampUnitFast(osc.stackDetune);
    if (cachedDetuneStackCount != stackCount || std::abs(cachedDetuneAmount - stackDetune) > 0.000001f)
        updateDetuneRatios(stackCount, stackDetune);

    for (int sampleIndex = 0; sampleIndex < numSamples; ++sampleIndex)
    {
        const auto effectivePitchMod = pitchModSemitones[sampleIndex] + analogPitchMod;
        const auto basePitch = midiNote[sampleIndex]
            + osc.pitchSemitones
            + osc.fineCents / 100.0f
            + effectivePitchMod;
        auto baseFrequency = cachedBaseFrequency;
        if (!cachedBaseFrequencyValid
            || !std::isfinite(basePitch)
            || std::abs(cachedBasePitch - basePitch) > 0.000001f
            || std::abs(cachedMaxFrequency - maxOscFrequency) > 0.001f)
        {
            baseFrequency = clampFast(midiNoteToHz(basePitch), 1.0f, maxOscFrequency);
            cachedBaseFrequency = baseFrequency;
            cachedBasePitch = basePitch;
            cachedMaxFrequency = maxOscFrequency;
            cachedBaseFrequencyValid = std::isfinite(basePitch);
        }

        const auto masterIncrement = clampKnownFinite(baseFrequency / sampleRateFloat,
                                                      minOscIncrement, maxOscIncrement);
        advancePhase(syncMasterPhase, masterIncrement);

        if (cachedDetunedIncrementStackCount != stackCount
            || std::abs(cachedDetunedMasterIncrement - masterIncrement) > 0.000000001f)
        {
            updateDetunedIncrements(stackCount, masterIncrement, minOscIncrement, maxOscIncrement);
        }

        const auto renderDetunedSaw = [this](int index) noexcept {
            const auto arrayIndex = static_cast<std::size_t>(index);
            const auto increment = detunedIncrements[arrayIndex];
            auto& phase = phases[arrayIndex];
            const auto sample = renderSaw(phase, increment);
            advancePhase(phase, increment);
            return sample;
        };

        auto stackedSaw = 0.0f;
        switch (stackCount)
        {
            case 1:
                stackedSaw = renderDetunedSaw(0);
                break;
            case 2:
                stackedSaw = renderDetunedSaw(0) + renderDetunedSaw(1);
                break;
            case 3:
                stackedSaw = renderDetunedSaw(0) + renderDetunedSaw(1) + renderDetunedSaw(2);
                break;
            case 4:
                stackedSaw = renderDetunedSaw(0) + renderDetunedSaw(1) + renderDetunedSaw(2) + renderDetunedSaw(3);
                break;
            default:
                for (int i = 0; i < stackCount; ++i)
                    stackedSaw += renderDetunedSaw(i);
                break;
        }

        out[sampleIndex] = clampFast(stackedSaw * outputGain, -1.2f, 1.2f);
    }
}

SYNTHIA_ALWAYS_INLINE float OscillatorStack::renderSaw(float& phase, float phaseIncrement) noexcept
{
    return 2.0f * phase - 1.0f - polyBlep(phase, phaseIncrement);
}

SYNTHIA_ALWAYS_INLINE float OscillatorStack::renderPulse(float& phase, float phaseIncrement, float pulseWidth) noexcept
{
    auto value = phase < pulseWidth ? 1.0f : -1.0f;
    value += polyBlep(phase, phaseIncrement);
    auto fallingEdgePhase = phase - pulseWidth;
    if (fallingEdgePhase < 0.0f)
        fallingEdgePhase += 1.0f;
    value -= polyBlep(fallingEdgePhase, phaseIncrement);
    return value;
}

SYNTHIA_ALWAYS_INLINE float OscillatorStack::renderSub(float phase, SubWave wave, float pulseWidth) const noexcept
{
    phase = wrapUnit(phase);
    switch (wave)
    {
        case SubWave::Sine:
            return std::sin(2.0f * pi * phase);
        case SubWave::Triangle:
            return 1.0f - 4.0f * std::abs(phase - 0.5f);
        case SubWave::Saw:
            return 2.0f * phase - 1.0f;
        case SubWave::Pulse:
            return phase < clampFast(pulseWidth, 0.05f, 0.95f) ? 1.0f : -1.0f;
    }

    return 0.0f;
}

float OscillatorStack::renderNoise() noexcept
{
    noiseState = noiseState * 1664525u + 1013904223u;
    return (static_cast<float>((noiseState >> 8) & 0x00ffffffu) / 8388607.5f) - 1.0f;
}

SYNTHIA_ALWAYS_INLINE float OscillatorStack::advancePhase(float& phase, float increment) noexcept
{
    phase += increment;
    if (phase >= 1.0f)
        phase -= 1.0f;

    return phase;
}

SYNTHIA_ALWAYS_INLINE float OscillatorStack::polyBlep(float phase, float phaseIncrement) noexcept
{
    if (phaseIncrement <= 0.0f)
        return 0.0f;

    if (phase < phaseIncrement)
    {
        phase /= phaseIncrement;
        return phase + phase - phase * phase - 1.0f;
    }

    if (phase > 1.0f - phaseIncrement)
    {
        phase = (phase - 1.0f) / phaseIncrement;
        return phase * phase + phase + phase + 1.0f;
    }

    return 0.0f;
}

float OscillatorStack::detuneOffsetCents(int index, int count, float detune) noexcept
{
    if (count <= 1)
        return 0.0f;

    const auto normalizedIndex = (2.0f * static_cast<float>(index) / static_cast<float>(count - 1)) - 1.0f;
    const auto shapedDetune = clampUnitFast(detune);
    // Retain fine tuning through the midpoint, then extend the range with a continuous slope.
    const auto upper = std::max(0.0f, 2.0f * shapedDetune - 1.0f);
    const auto cents = 45.0f * shapedDetune * shapedDetune + (332.0f - 45.0f) * upper * upper;
    return normalizedIndex * cents;
}

void OscillatorStack::updateDetuneRatios(int stackCount, float stackDetune, int copyIndex, int copies) noexcept
{
    if (cachedCopyIndex != copyIndex || cachedCopies != copies)
    {
        cachedCopies = copies;
        cachedCopyIndex = copyIndex;
        cachedDetuneStackCount = -1;
        cachedNativePanCount = -1;
    }
    if (cachedDetuneStackCount == stackCount
        && std::abs(cachedDetuneAmount - stackDetune) <= 0.000001f)
        return;

    cachedDetuneStackCount = stackCount;
    cachedDetuneAmount = stackDetune;
    cachedDetunedIncrementStackCount = -1;
    cachedDetunedMasterIncrement = -1.0f;
    for (int i = 0; i < stackCount; ++i)
    {
        const auto cents = detuneOffsetCents(i * copies + copyIndex, stackCount * copies, stackDetune);
        detuneRatios[static_cast<std::size_t>(i)] = std::pow(2.0f, cents / 1200.0f);
    }
}

void OscillatorStack::updateDetunedIncrements(int stackCount, float masterIncrement,
                                              float minIncrement, float maxIncrement) noexcept
{
    cachedDetunedIncrementStackCount = stackCount;
    cachedDetunedMasterIncrement = masterIncrement;
    for (int i = 0; i < stackCount; ++i)
    {
        const auto arrayIndex = static_cast<std::size_t>(i);
        detunedIncrements[arrayIndex] = clampFast(masterIncrement * detuneRatios[arrayIndex],
                                                  minIncrement, maxIncrement);
    }
}
} // namespace synth
