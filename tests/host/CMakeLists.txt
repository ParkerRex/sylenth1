cmake_minimum_required(VERSION 3.24)
project(SynthiaVst3Host LANGUAGES C CXX)

# Build an independent host with the same JUCE checkout as the instrument.
set(JUCE_MODULES_ONLY ON CACHE BOOL "Build just the JUCE modules")
add_subdirectory("${SYNTHIA_JUCE_PATH}" juce)

add_executable(SynthiaVst3Host LinuxVst3Test.cpp)
target_compile_features(SynthiaVst3Host PRIVATE cxx_std_20)
target_compile_definitions(SynthiaVst3Host PRIVATE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(SynthiaVst3Host PRIVATE juce::juce_audio_processors)
