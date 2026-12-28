#include "../../src/dsp/ExactComparison.h"
#include "../../src/dsp/Envelope.h"
#include "../../src/dsp/Lfo.h"
#include "../../src/dsp/SynthEngine.h"
#include "../../src/voice/Voice.h"
#include "../../src/voice/VoiceAllocator.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace
{
bool testEnvelope()
{
    synth::Envelope env;
    env.prepare(1000.0);
    env.setSettings({ 10.0f, 10.0f, 0.5f, 10.0f });
    env.noteOn();

    for (int i = 0; i < 10; ++i)
        env.process();

    if (env.getValue() < 0.99f)
        return false;

    env.noteOff();
    for (int i = 0; i < 12; ++i)
        env.process();

    return !env.isActive() && synth::exactlyEqual(env.getValue(), 0.0f);
}

bool testReleaseAutomation()
{
    for (int rate : { 44100, 48000, 96000 })
    {
        synth::Envelope env;
        env.prepare(rate);
        env.setSettings({ 0.0f, 0.0f, 1.0f, 1000.0f });
        env.noteOn();
        env.process();
        env.noteOff();
        for (int i = 0; i < rate * 9 / 10; ++i)
            env.process();
        if (std::abs(env.getValue() - 0.1f) > 0.0001f)
            return false;

        for (float duration : { 10000.0f, 100.0f })
        {
            env.setSettings({ 0.0f, 0.0f, 1.0f, duration });
            const auto before = env.getValue();
            const auto after = env.process();
            if (after > before || before - after > 0.001f)
                return false;
        }
        for (int i = 0; i < rate && env.isActive(); ++i)
        {
            const auto before = env.getValue();
            if (env.process() > before)
                return false;
        }
        if (env.isActive() || !synth::exactlyEqual(env.getValue(), 0.0f))
            return false;
    }
    return true;
}

bool testHeldSustainAutomation()
{
    for (int rate : { 44100, 48000, 96000 })
    {
        synth::Envelope env;
        env.prepare(rate);
        env.setSettings({ 0.0f, 0.0f, 1.0f, 1.0f });
        env.noteOn();
        env.process();
        for (float target : { 0.0f, 1.0f })
        {
            env.setSettings({ 0.0f, 0.0f, target, 1.0f });
            for (int i = 0; i < rate / 100; ++i)
            {
                const auto previous = env.getValue();
                const auto value = env.process();
                if (std::abs(value - previous) > 0.02f
                    || std::abs(value - target) > std::abs(previous - target))
                    return false;
            }
            if (env.getStage() != synth::EnvelopeStage::Sustain || !synth::exactlyEqual(env.getValue(), target))
                return false;
        }
        env.noteOff();
        for (int i = 0; i < rate / 100; ++i)
            env.process();
        if (env.isActive() || !synth::exactlyEqual(env.getValue(), 0.0f))
            return false;
    }
    return true;
}

bool testLfoReset()
{
    synth::Lfo lfo;
    lfo.prepare(1000.0);
    lfo.setShape(synth::LfoShape::SawDown);
    lfo.setRateHz(1.0f);
    lfo.resetPhase();
    const auto first = lfo.getValue();

    for (int i = 0; i < 50; ++i)
        lfo.process();

    lfo.resetPhase();
    return std::abs(lfo.getValue() - first) < 0.0001f;
}

bool testBassRetrigger()
{
    for (int rate : { 44100, 48000, 96000 })
    {
        synth::SynthParameters parameters;
        parameters.layers[0].oscillators[0].waveform = synth::OscillatorSlotWaveform::Sine;
        parameters.layers[0].ampEnv.attackMs = 100.0f;
        parameters.layers[0].ampEnv.sustain = 1.0f;
        parameters.layers[1].mute = true;
        synth::Voice voice;
        voice.prepare(rate);
        voice.noteOn(28, 1.0f, 0.0f, 0, 1, parameters, false, true);
        auto previous = voice.renderSample(parameters);
        for (int i = 0; i < rate / 4; ++i)
        {
            previous = voice.renderSample(parameters);
            if (i > rate / 8 && std::abs(previous.left) > 0.18f)
                break;
        }
        if (std::abs(previous.left) < 0.18f)
            return false;
        // A note-off and the next attack share a sample in a monophonic bass line.
        voice.noteOff();
        voice.noteOn(40, 0.6f, 0.0f, 0, 1, parameters, false, true);
        float peak = 0.0f;
        for (int i = 0; i < rate / 100; ++i)
        {
            const auto next = voice.renderSample(parameters);
            if (!std::isfinite(next.left) || !std::isfinite(next.right)
                || std::abs(next.left - previous.left) > 0.02f
                || std::abs(next.right - previous.right) > 0.02f)
                return false;
            if (i > rate / 300 && std::abs(next.left) > peak)
                peak = std::abs(next.left);
            previous = next;
        }
        if (peak < 0.05f)
            return false;

        // A hard stop must discard an unfinished transition.
        voice.noteOn(28, 1.0f, 0.0f, 0, 1, parameters, false, true);
        voice.renderSample(parameters);
        voice.stopWithFade(4);
        for (int i = 0; i < 4; ++i)
            voice.renderSample(parameters);
        const auto silent = voice.renderSample(parameters);
        if (voice.isActive() || silent.left != 0.0f || silent.right != 0.0f)
            return false;
    }
    return true;
}

bool testSharedFilterTravel()
{
    for (const bool resonance : { false, true })
    {
        const auto render = [resonance](float control, bool tracking) {
            synth::SynthParameters parameters;
            parameters.layers[1].mute = true;
            auto& filter = parameters.layers[0].filter;
            filter.cutoffSemitones = resonance ? 56.0f : 96.0f;
            filter.resonance = resonance ? 0.45f : 0.1f;
            parameters.filterControl.trackingFilter = tracking;
            parameters.filterControl.cutoffSemitones = resonance ? 0.0f : (control - 0.5f) * 144.0f;
            parameters.filterControl.resonance = resonance ? control : 0.0f;
            synth::Voice voice;
            voice.prepare(48000.0);
            voice.noteOn(45, 0.75f, 0.0f, 0, 1, parameters, false, true);
            std::vector<float> samples(4096);
            for (auto& sample : samples)
                sample = voice.renderSample(parameters).left;
            return samples;
        };
        if (render(0.8f, false) != render(1.0f, false))
            return false;
        auto previous = render(0.8f, true);
        for (const auto next : { 0.85f, 0.90f, 0.95f, 1.0f })
        {
            auto current = render(next, true);
            double difference = 0.0;
            for (std::size_t i = 0; i < current.size(); ++i)
                difference += std::abs(current[i] - previous[i]);
            if (!std::isfinite(difference) || difference < 0.001)
                return false;
            previous = std::move(current);
        }
    }
    return true;
}

bool testHeldFilterSweep()
{
    for (const int rate : { 44100, 48000, 96000 })
    {
        synth::SynthParameters parameters;
        parameters.layers[1].mute = true;
        parameters.layers[0].filter.cutoffSemitones = 40.0f;
        parameters.filterControl.trackingFilter = true;
        synth::Voice held, reference;
        for (auto* voice : { &held, &reference })
        {
            voice->prepare(rate);
            voice->noteOn(45, 0.75f, 0.0f, 0, 1, parameters, false, true);
            for (int i = 0; i < rate / 10; ++i)
                voice->renderSample(parameters);
        }

        auto changed = parameters;
        changed.filterControl.cutoffSemitones = 60.0f;
        changed.filterControl.resonance = 0.4f;
        double early = 0.0, late = 0.0;
        for (int i = 0; i < rate / 20; ++i)
        {
            if (i % 64 == 0)
                held.syncModulators(changed);
            const auto delta = std::abs(held.renderSample(changed).left - reference.renderSample(parameters).left);
            if (!std::isfinite(delta))
                return false;
            if (i < rate / 1000)
                early += delta;
            if (i >= rate / 25 && i < rate / 25 + rate / 1000)
                late += delta;
        }
        if (late < 0.01 || early > late * 0.15)
            return false;

        // Both attacks must use the new target once the 2 ms retrigger blend ends.
        reference.syncModulators(changed);
        for (int i = 0; i < 64; ++i)
            reference.renderSample(changed);
        for (auto* voice : { &held, &reference })
            voice->noteOn(48, 0.75f, 0.0f, 0, 1, changed, false, true);
        for (int i = 0; i < rate / 100; ++i)
        {
            const auto delta = std::abs(held.renderSample(changed).left - reference.renderSample(changed).left);
            if (i > rate / 300 && delta > 0.00001f)
                return false;
        }
    }
    return true;
}

bool testAllocator()
{
    synth::VoiceAllocator allocator(4);
    allocator.prepare(48000.0);
    synth::SynthParameters parameters;
    const auto first = allocator.noteOn(60, 1.0f, parameters);
    const auto second = allocator.noteOn(64, 0.5f, parameters);

    if (first == second || allocator.activeVoiceCount() != 2)
        return false;

    allocator.noteOff(60);
    allocator.process(48000);

    if (allocator.activeVoiceCount() != 1)
        return false;

    allocator.panic();
    return allocator.activeVoiceCount() == 0;
}

bool testForcedStopFadeNormalizationWeight()
{
    synth::Voice voice;
    voice.prepare(48000.0);

    synth::SynthParameters parameters;
    voice.noteOn(60, 1.0f, 0.0f, 0, 1, parameters, false, true);
    if (std::abs(voice.normalizationPowerWeight() - 1.0f) > 0.0001f)
        return false;

    voice.stopWithFade(4);
    if (std::abs(voice.normalizationPowerWeight() - 1.0f) > 0.0001f)
        return false;

    voice.renderSample(parameters);
    const auto firstFadedWeight = voice.normalizationPowerWeight();
    if (std::abs(firstFadedWeight - 0.5625f) > 0.0001f)
        return false;

    voice.renderSample(parameters);
    const auto secondFadedWeight = voice.normalizationPowerWeight();
    if (std::abs(secondFadedWeight - 0.25f) > 0.0001f)
        return false;

    voice.renderSample(parameters);
    const auto thirdFadedWeight = voice.normalizationPowerWeight();
    if (std::abs(thirdFadedWeight - 0.0625f) > 0.0001f)
        return false;

    voice.renderSample(parameters);
    return !voice.isActive() && synth::exactlyEqual(voice.normalizationPowerWeight(), 0.0f);
}

bool testUnisonAndSustain()
{
    synth::VoiceAllocator allocator(8);
    allocator.prepare(48000.0);
    synth::SynthParameters parameters;
    parameters.unisonCount = 2;
    parameters.polyphony = 2;

    allocator.noteOn(60, 1.0f, parameters);
    if (allocator.activeVoiceCount() != 2)
        return false;

    allocator.setSustainPedal(true, parameters);
    allocator.noteOff(60);
    allocator.process(48000);
    if (allocator.activeVoiceCount() != 2)
        return false;

    allocator.setSustainPedal(false, parameters);
    allocator.process(48000);
    return allocator.activeVoiceCount() == 0;
}

bool testEngine()
{
    synth::SynthEngine engine;
    engine.prepare(48000.0, 128);
    engine.noteOn(60, 1.0f);

    std::vector<float> left(128);
    std::vector<float> right(128);
    auto stats = engine.process(left.data(), right.data(), static_cast<int>(left.size()));

    if (stats.activeVoices != 1 || stats.invalidSamples != 0)
        return false;

    engine.noteOff(60);
    for (int i = 0; i < 200; ++i)
        stats = engine.process(left.data(), right.data(), static_cast<int>(left.size()));

    return stats.activeVoices == 0;
}
} // namespace

int main()
{
    if (!testEnvelope())
    {
        std::cerr << "Envelope test failed.\n";
        return 1;
    }

    if (!testReleaseAutomation())
    {
        std::cerr << "Release time edit broke envelope continuity.\n";
        return 1;
    }

    if (!testHeldSustainAutomation())
    {
        std::cerr << "Held envelope ignored sustain automation.\n";
        return 1;
    }

    if (!testLfoReset())
    {
        std::cerr << "LFO reset test failed.\n";
        return 1;
    }

    if (!testBassRetrigger())
    {
        std::cerr << "Discontinuous or silent bass retrigger.\n";
        return 1;
    }

    if (!testSharedFilterTravel())
    {
        std::cerr << "Shared cutoff or resonance lost upper travel or changed classic mode.\n";
        return 1;
    }

    if (!testHeldFilterSweep())
    {
        std::cerr << "Shared filter edit jumped or stalled on a sustained note.\n";
        return 1;
    }

    if (!testAllocator())
    {
        std::cerr << "Voice allocator test failed.\n";
        return 1;
    }

    if (!testForcedStopFadeNormalizationWeight())
    {
        std::cerr << "Forced stop fade normalization test failed.\n";
        return 1;
    }

    if (!testUnisonAndSustain())
    {
        std::cerr << "Unison/sustain test failed.\n";
        return 1;
    }

    if (!testEngine())
    {
        std::cerr << "Engine voice test failed.\n";
        return 1;
    }

    return 0;
}
