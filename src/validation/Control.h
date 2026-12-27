#pragma once

#include "../dsp/SynthParameters.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <iosfwd>
#include <string>
#include <vector>

namespace synth::control
{
bool applyPreparedStateParameters(const juce::ValueTree& state, SynthParameters& parameters, std::string& error);
void encodeWav16(std::ostream& out, const std::vector<float>& left, const std::vector<float>& right, int sampleRate);

int run(int argc, char* argv[], juce::AudioProcessorValueTreeState& parameters);
} // namespace synth::control
