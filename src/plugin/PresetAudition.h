#pragma once

#include "../dsp/SynthEngine.h"
#include <juce_audio_basics/juce_audio_basics.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>

// One preview at a time. Only the worker writes sample storage. The host
// callback may claim a ready clip, but never waits for or frees the buffer.
class PresetAudition final
{
public:
    ~PresetAudition()
    {
        stop();
        if (worker.joinable())
        {
            {
                std::lock_guard lock(mutex);
                exiting = true;
            }
            wake.notify_one();
            worker.join();
        }
    }

    bool active() const noexcept { return requested.load() != 0; }
    void stop() noexcept { requested.store(0); }

    // Message thread only. One pending snapshot replaces any cancelled work.
    template<class Snapshot>
    bool start(double rate, Snapshot makeSnapshot)
    {
        if (!(rate >= 8000.0 && rate <= 384000.0) || active()) return false;
        const auto id = ++sequence;
        requested.store(id);
        auto snapshot = makeSnapshot();
        if (!snapshot || requested.load() != id)
        {
            stop();
            return false;
        }
        if (!worker.joinable()) worker = std::thread([this] { run(); });
        {
            std::lock_guard lock(mutex);
            pending.emplace(Request { id, rate, *snapshot });
        }
        wake.notify_one();
        return true;
    }

    void mix(juce::AudioBuffer<float>& output) noexcept
    {
        auto ready = State::ready;
        if (!active() || !state.compare_exchange_strong(ready, State::reading)) return;
        const auto count = std::min(output.getNumSamples(), clip.getNumSamples() - offset);
        if (requested.load() == clipId && count > 0)
        {
            for (int ch = 0; ch < std::min(2, output.getNumChannels()); ++ch)
                output.addFrom(ch, 0, clip, ch, offset, count);
            offset += count;
        }
        if (offset == clip.getNumSamples()) finish(clipId);
        state.store(requested.load() == clipId ? State::ready : State::empty);
    }

private:
    struct Request
    {
        std::uint64_t id;
        double rate;
        synth::SynthParameters parameters;
    };

    // Neither an old clip ending nor an old render failing can stop its successor.
    void finish(std::uint64_t id) noexcept { requested.compare_exchange_strong(id, 0); }

    void run()
    {
        for (;;)
        {
            std::unique_lock lock(mutex);
            wake.wait(lock, [this] { return exiting || pending.has_value(); });
            if (exiting) return;
            const auto job = *pending;
            pending.reset();
            lock.unlock();

            // Only the worker waits if the previous clip is still being mixed.
            while (requested.load() == job.id)
            {
                auto available = state.load();
                if (available != State::reading && state.compare_exchange_strong(available, State::empty))
                {
                    clipId = job.id;
                    if (render(job.rate, job.parameters)) state.store(State::ready);
                    else finish(job.id);
                    break;
                }
                std::this_thread::yield();
            }
        }
    }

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
            if (requested.load() != clipId) return false;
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
        return requested.load() == clipId;
    }

    enum class State { empty, ready, reading };
    std::atomic<State> state { State::empty };
    std::atomic<std::uint64_t> requested { 0 };
    std::uint64_t sequence = 0, clipId = 0;
    juce::AudioBuffer<float> clip;
    int offset = 0;
    std::mutex mutex;
    std::condition_variable wake;
    std::optional<Request> pending;
    bool exiting = false;
    std::thread worker;
};
