#pragma once

#include "../dsp/SynthEngine.h"
#include <juce_audio_basics/juce_audio_basics.h>

#include <atomic>
#include <future>

// One preview at a time. Only the worker writes sample storage. The host
// callback may claim a ready clip, but never waits for or frees the buffer.
class PresetAudition final
{
public:
    ~PresetAudition()
    {
        stop();
        if (worker.valid()) worker.wait();
    }

    bool active() const noexcept { return requested.load(); }
    void stop() noexcept { requested.store(false); }

    // Message thread only. A cancelled render must retire before reuse.
    template<class Snapshot>
    bool start(double rate, Snapshot makeSnapshot)
    {
        if (!(rate >= 8000.0 && rate <= 384000.0) || active()
            || (worker.valid() && worker.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
            return false;
        auto available = state.load();
        if ((available != State::ready && available != State::empty)
            || !state.compare_exchange_strong(available, State::preparing))
            return false;
        requested.store(true);
        auto snapshot = makeSnapshot();
        if (!snapshot || !active())
        {
            stop();
            state.store(State::empty);
            return false;
        }
        worker = std::async(std::launch::async, [this, rate, parameters = *snapshot] {
            if (render(rate, parameters))
                state.store(State::ready);
            else
            {
                stop();
                state.store(State::empty);
            }
        });
        return true;
    }

    void mix(juce::AudioBuffer<float>& output) noexcept
    {
        auto ready = State::ready;
        if (!active() || !state.compare_exchange_strong(ready, State::reading)) return;
        const auto count = std::min(output.getNumSamples(), clip.getNumSamples() - offset);
        if (active() && count > 0)
        {
            for (int ch = 0; ch < std::min(2, output.getNumChannels()); ++ch)
                output.addFrom(ch, 0, clip, ch, offset, count);
            offset += count;
        }
        if (offset == clip.getNumSamples() || !active())
        {
            stop();
            state.store(State::empty);
        }
        else state.store(State::ready);
    }

private:
    bool render(double rate, const synth::SynthParameters& parameters)
    {
        juce::ScopedNoDenormals guard;
        auto engine = std::make_unique<synth::SynthEngine>();
        engine->prepare(rate, 256);
        engine->setParameters(parameters);
        const auto length = static_cast<int>(rate * 0.8);
        const auto release = static_cast<int>(rate * 0.65);
        clip.setSize(2, length);
        offset = 0;
        engine->noteOn(60, 96.0f / 127.0f);
        for (int i = 0; i < length;)
        {
            if (!active()) return false;
            if (i == release) engine->noteOff(60, false);
            const auto n = std::min(256, (i < release ? release : length) - i);
            if (engine->process(clip.getWritePointer(0, i), clip.getWritePointer(1, i), n).invalidSamples != 0)
                return false;
            i += n;
        }
        const auto peak = clip.getMagnitude(0, length);
        if (peak > 0.35f) clip.applyGain(0.35f / peak);
        const auto fade = static_cast<int>(rate * 0.01);
        clip.applyGainRamp(length - fade, fade, 1.0f, 0.0f);
        return active();
    }

    enum class State { empty, preparing, ready, reading };
    std::atomic<State> state { State::empty };
    std::atomic<bool> requested { false };
    juce::AudioBuffer<float> clip;
    int offset = 0;
    std::future<void> worker;
};
