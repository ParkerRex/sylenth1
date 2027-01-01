#pragma once

#include "SynthParameters.h"
#include <algorithm>
#include <cmath>
#include <random>

namespace synth
{
// Slow, seeded pitch and partial motion for free-running unison.
// One bank per oscillator slot, prepared outside the audio callback.
class OscillatorSpectrum
{
    using Wave = OscillatorSlotWaveform;
    struct Motion
    {
        std::mt19937 random;
        double slow[8] {}, value[8] {};

        explicit Motion(unsigned seed) : random(seed) {}

        void move(int count) noexcept
        {
            for (int i = 0; i < count; ++i)
            {
                const double r = static_cast<double>(random()) / 2147483648.0 - 1.0;
                slow[i] = 0.994 * slow[i] + 0.006 * r;
                value[i] = 0.98 * value[i] + 0.02 * slow[i];
            }
        }
    };

    // Four consecutive harmonics per group. Fold the phase offsets into
    // quadrature weights once per control tick instead of once per sample.
    struct alignas(16) Group
    {
        float midSin[4], midCos[4], sideSin[4], sideCos[4];
    };
    struct PartialBank
    {
        Group groups[18] {};
        double colour {}, glow {}, spatial {};
        float tuning = 1.0f, lastIncrement = 0.0f;
        Wave lastWave = Wave::Saw;
        int length = 0;
        bool dirty = true;
    };
    PartialBank banks[8];
    Motion pitch, tone, shimmer, width;
    float rate;
    double untilTick = 0.0;
    bool first = true;
    int previousCount = 0;

    static float unit(float x) noexcept { return std::clamp(x, 0.0f, 1.0f); }

    static float rounded(int h, Wave wave, float colour) noexcept
    {
        constexpr float saw[] {0, 0, -.068f, .052f, -.036f, .024f, -.018f, .015f,
                               -.013f, .012f, -.011f, .010f, -.009f, .008f, -.007f, .006f, -.005f};
        constexpr float sine[] {0, 0, .162f, .046f, .015f, .005f};
        constexpr float triangle[] {0, 0, .095f, 0, .022f, 0, .009f, 0, .004f};
        if (wave == Wave::Saw)
            return h <= 16 ? (.48f + .28f * colour) * saw[h] : 0.f;
        const float amount = .42f + .34f * colour;
        if (wave == Wave::Triangle)
            return h <= 8 ? amount * triangle[h] : 0.f;
        return h <= 5 ? amount * sine[h] : 0.f;
    }

    void update(PartialBank& b, int index, float increment, Wave wave, float orient) noexcept
    {
        b.lastIncrement = increment;
        b.lastWave = wave;
        b.dirty = false;
        const float colour = .66f + .6f * static_cast<float>(std::tanh(31 * b.colour));
        const float glow = static_cast<float>(std::tanh(31 * b.glow));
        const float spatial = static_cast<float>(std::tanh(32 * b.spatial));
        const float light = .96f * (1.f + .39f * glow);
        const float spread = 1.24f * (.90f + .27f * spatial);
        constexpr float tau = 6.28318530718f;
        float sn[3], cs[3], sweepSin[3], sweepCos[3];
        for (int j = 0; j < 3; ++j)
        {
            const float a = tau * (static_cast<float>(j - 1) * .042f * glow + .02f * spatial);
            sn[j] = std::sin(a);
            cs[j] = std::cos(a);
            sweepSin[j] = std::sin(a + tau * .085f * spatial);
            sweepCos[j] = std::cos(a + tau * .085f * spatial);
        }
        const bool saw = wave == Wave::Saw, tri = wave == Wave::Triangle;
        const float hz = rate * increment;
        const int limit = std::min(saw ? 72 : (tri ? 24 : 18), static_cast<int>(.46f / std::max(increment, 1.0e-7f)));
        b.length = (limit + 2) / 4;
        for (int k = 0; k < b.length; ++k)
        {
            auto& group = b.groups[k];
            group = {};
            for (int lane = 0; lane < 4; ++lane)
            {
                const int h = 2 + 4 * k + lane;
                if (h > limit) break;
                const float harmonic = static_cast<float>(h);
                const float freq = harmonic * hz;
                group.midSin[lane] = rounded(h, wave, colour) * unit((.46f - harmonic * increment) * 20.f);
                const float body = unit((freq - 330.f) / 720.f);
                const float cap = unit((.45f - harmonic * increment) * 16.f) * unit((15500.f - freq) / 5300.f);
                if (body <= 0.f || cap <= 0.f) continue;
                const float high = unit((freq - 2000.f) / 2600.f);
                const float mid = unit((freq - 330.f) / 290.f) * unit((2400.f - freq) / 1100.f);
                const float weight = (saw ? .63662f : (tri ? .22f : .15f)) / harmonic;
                const float soft = (saw ? .48f : .72f) * unit((freq - 620.f) / 750.f) * (1.f - .35f * high);
                const float sign = (h % 2 || !saw) ? 1.f : -1.f;
                const float a = sign * cap * body * weight * (1.f - soft);
                const float direction = (h + index) % 4 < 2 ? 1.f : -1.f;
                const float center = a * light * (saw ? (.10f + .37f * high) : (.46f + .26f * high));
                const float side = spread * a * (saw ? .22f : .30f) * orient;
                const float quad = spread * a * (saw ? .44f : .80f) * direction;
                const float sweep = 1.24f * cap * mid * direction * weight * .67f * (saw ? .39f : (tri ? .92f : 1.04f));
                const int j = h % 3;
                group.midSin[lane] += center * cs[j];
                group.midCos[lane] = center * sn[j];
                group.sideSin[lane] = side * cs[j] - quad * sn[j] - sweep * sweepSin[j];
                group.sideCos[lane] = side * sn[j] + quad * cs[j] + sweep * sweepCos[j];
            }
        }
    }

public:
    OscillatorSpectrum(double sampleRate, int slot, int voice)
        : pitch(static_cast<unsigned>(76371 + 863 * slot + 1093 * voice)),
          tone(static_cast<unsigned>(57605 + 31 * slot + 143 * voice)),
          shimmer(static_cast<unsigned>(951367 + 13 * slot + 67 * voice)),
          width(static_cast<unsigned>(198331 + 113 * slot + 3221 * voice)),
          rate(static_cast<float>(sampleRate)) {}

    static bool supports(Wave wave) noexcept
    {
        return wave == Wave::Saw || wave == Wave::Sine || wave == Wave::Triangle;
    }
    float ratio(int index) const noexcept { return banks[index].tuning; }

    void advance(int count) noexcept
    {
        if (untilTick <= 0.0 || count != previousCount)
        {
            if (first) pitch.move(count);
            pitch.move(count);
            tone.move(count);
            shimmer.move(count);
            width.move(count);
            double mean = 0;
            for (int i = 0; i < count; ++i) mean += pitch.value[i] / count;
            for (int i = 0; i < count; ++i)
            {
                // Mostly shared motion. Only the small differential term changes beating.
                const double cents = count > 1 ? 33.0 * mean + 2.0 * (pitch.value[i] - mean) : 0.0;
                auto& b = banks[i];
                b.tuning = static_cast<float>(std::exp2(cents / 1200.0));
                b.dirty = true;
                // Integrate the 48 kHz prototype's one-poles over one millisecond.
                b.colour += colourStep * (tone.value[i] - b.colour);
                b.glow += glowStep * (shimmer.value[i] - b.glow);
                b.spatial += spatialStep * (width.value[i] - b.spatial);
            }
            first = false;
            if (count != previousCount) untilTick = 0;
            previousCount = count;
            untilTick += rate * .001;
        }
        untilTick -= 1.0;
    }

    struct Stereo { float left, right; };
    Stereo sample(int index, float note, float phase, float increment, Wave wave,
                  float left, float right, float pan, float spread) noexcept
    {
        auto& b = banks[index];
        if (b.dirty || b.lastWave != wave || std::abs(increment - b.lastIncrement) > .005f * b.lastIncrement)
        {
            const float orient = right > left ? 1.f : (right < left || note <= 54.f ? -1.f : 1.f);
            update(b, index, increment, wave, orient);
        }
        if (b.length == 0) return {};
        // Rotate four consecutive partials together, starting at harmonic two.
        const float angle = 6.28318530718f * phase;
        const float s = std::sin(angle), c = std::cos(angle);
        const float s2 = 2*s*c, c2 = c*c-s*s;
        const float s4 = 2*s2*c2, c4 = c2*c2-s2*s2;
        float sinH[4] {s2, s2*c+c2*s, s4, s4*c+c4*s};
        float cosH[4] {c2, c2*c-s2*s, c4, c4*c-s4*s};
        float mid[4] {}, side[4] {};
        for (int k = 0; k < b.length; ++k)
        {
            const auto& group = b.groups[k];
            for (int i = 0; i < 4; ++i)
            {
                const float x = sinH[i], y = cosH[i];
                mid[i] += x * group.midSin[i] + y * group.midCos[i];
                side[i] += x * group.sideSin[i] + y * group.sideCos[i];
                sinH[i] = x*c4 + y*s4;
                cosH[i] = y*c4 - x*s4;
            }
        }
        const float center = mid[0]+mid[1]+mid[2]+mid[3];
        const float stereo = (side[0]+side[1]+side[2]+side[3]) * spread * .70710678f * unit(1.f-std::abs(pan));
        return {center * left - stereo, center * right + stereo};
    }

private:
    static constexpr double colourStep = 0.015245057520740568, glowStep = 0.011929769491589748, spatialStep = 0.009555018057218145;
};
} // namespace synth
