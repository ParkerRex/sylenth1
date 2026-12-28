cmake_minimum_required(VERSION 3.24)

if(APPLE AND (NOT DEFINED CMAKE_OSX_ARCHITECTURES OR CMAKE_OSX_ARCHITECTURES STREQUAL ""))
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS architectures" FORCE)
endif()

# A fixed deployment floor avoids inheriting the build machine's macOS version.
# macOS 11 is the first native Apple Silicon release; both slices use this floor.
if(APPLE AND (NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET STREQUAL ""))
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum supported macOS version" FORCE)
endif()

project(Synthia
    VERSION 0.1.0
    DESCRIPTION "Synthia lab instrument"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SYNTHIA_ENABLE_TESTS "Build synthia tests" ON)
option(SYNTHIA_ENABLE_COPY_AFTER_BUILD "Copy plugin bundles after build" OFF)
option(SYNTHIA_ENABLE_ASAN "Build with AddressSanitizer enabled" OFF)
option(SYNTHIA_ENABLE_UBSAN "Build with UndefinedBehaviorSanitizer enabled" OFF)
set(SYNTHIA_JUCE_GIT_TAG "8.0.18-security" CACHE STRING "JUCE git tag used when SYNTHIA_JUCE_PATH is not set")
set(SYNTHIA_JUCE_PATH "" CACHE PATH "Optional local JUCE checkout")

# CMake retains the old pin in existing build directories after a source update.
# Fail closed rather than silently compiling the pre-security dependency.
if(NOT SYNTHIA_JUCE_PATH AND SYNTHIA_JUCE_GIT_TAG STREQUAL "8.0.13")
    message(FATAL_ERROR "Cached JUCE 8.0.13 is retired; reconfigure with -U SYNTHIA_JUCE_GIT_TAG to restore the current default (8.0.18-security), or set SYNTHIA_JUCE_PATH explicitly for local development.")
endif()
if(NOT SYNTHIA_JUCE_PATH AND FETCHCONTENT_SOURCE_DIR_JUCE)
    message(FATAL_ERROR "FETCHCONTENT_SOURCE_DIR_JUCE bypasses the pinned JUCE fetch; clear it with -U FETCHCONTENT_SOURCE_DIR_JUCE, or use SYNTHIA_JUCE_PATH for an explicit local development checkout.")
endif()
if(NOT SYNTHIA_JUCE_PATH AND FETCHCONTENT_FULLY_DISCONNECTED)
    message(FATAL_ERROR "FETCHCONTENT_FULLY_DISCONNECTED can retain stale JUCE sources; clear it with -U FETCHCONTENT_FULLY_DISCONNECTED, or use SYNTHIA_JUCE_PATH for an explicit local development checkout.")
endif()

if(SYNTHIA_ENABLE_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address)
endif()

if(SYNTHIA_ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=undefined)
endif()

if(SYNTHIA_JUCE_PATH)
    message(STATUS "Synthia JUCE source: explicit local checkout ${SYNTHIA_JUCE_PATH}")
    add_subdirectory("${SYNTHIA_JUCE_PATH}" juce)
else()
    message(STATUS "Synthia JUCE source: fetched tag ${SYNTHIA_JUCE_GIT_TAG}")
    include(FetchContent)
    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG ${SYNTHIA_JUCE_GIT_TAG}
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
    # Even a populated FetchContent cache must resolve to the pinned commit.
    # This also catches updates-disconnected mode retaining an old checkout.
    find_package(Git REQUIRED)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${juce_SOURCE_DIR}" rev-parse HEAD
        RESULT_VARIABLE SYNTHIA_JUCE_GIT_RESULT
        OUTPUT_VARIABLE SYNTHIA_JUCE_RESOLVED_COMMIT
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT SYNTHIA_JUCE_GIT_RESULT EQUAL 0)
        message(FATAL_ERROR "Cannot verify resolved JUCE fetch; use a fresh build directory.")
    endif()
    if(SYNTHIA_JUCE_GIT_TAG STREQUAL "8.0.18-security" AND
       NOT SYNTHIA_JUCE_RESOLVED_COMMIT STREQUAL "e929d107f59a7d14d826236bbe66fcc4ee46fdc8")
        message(FATAL_ERROR "Resolved JUCE source is not the pinned 8.0.18-security commit; use a fresh build directory or re-enable FetchContent updates.")
    endif()
    message(STATUS "Synthia JUCE resolved commit: ${SYNTHIA_JUCE_RESOLVED_COMMIT}")
endif()

set(SYNTHIA_COMMON_SOURCES
    src/dsp/Arpeggiator.cpp
    src/dsp/Arpeggiator.h
    src/dsp/Envelope.cpp
    src/dsp/Envelope.h
    src/dsp/Filter.cpp
    src/dsp/Filter.h
    src/dsp/Lfo.cpp
    src/dsp/Lfo.h
    src/dsp/OscillatorStack.cpp
    src/dsp/OscillatorStack.h
    src/dsp/Ramp.cpp
    src/dsp/Ramp.h
    src/dsp/SynthEngine.cpp
    src/dsp/SynthEngine.h
    src/dsp/SynthParameters.h
    src/dsp/fx/FxChain.cpp
    src/dsp/fx/FxChain.h
    src/midi/MidiControllerMap.cpp
    src/midi/MidiControllerMap.h
    src/modulation/ModulationRouteModel.cpp
    src/modulation/ModulationRouteModel.h
    src/plugin/ParameterRegistry.cpp
    src/plugin/ParameterRegistry.h
    src/presets/PresetManager.cpp
    src/presets/PresetManager.h
    src/presets/PresetValidator.cpp
    src/presets/PresetValidator.h
    src/voice/Voice.cpp
    src/voice/Voice.h
    src/voice/VoiceAllocator.cpp
    src/voice/VoiceAllocator.h)

if(APPLE)
    set(SYNTHIA_PLUGIN_FORMATS AU VST3 Standalone)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(SYNTHIA_PLUGIN_FORMATS VST3)
else()
    set(SYNTHIA_PLUGIN_FORMATS VST3 Standalone)
endif()

juce_add_plugin(SynthiaPlugin
    COMPANY_NAME "ParkerX"
    BUNDLE_ID "com.parkerx.synthia"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD ${SYNTHIA_ENABLE_COPY_AFTER_BUILD}
    PLUGIN_MANUFACTURER_CODE PkRx
    PLUGIN_CODE SynA
    FORMATS ${SYNTHIA_PLUGIN_FORMATS}
    PRODUCT_NAME "Synthia")

target_sources(SynthiaPlugin
    PRIVATE
        ${SYNTHIA_COMMON_SOURCES}
        src/plugin/PluginEditor.cpp
        src/plugin/PluginEditor.h
        src/plugin/PluginProcessor.cpp
        src/plugin/PluginProcessor.h)

set(SYNTHIA_FACTORY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/presets/factory")
if(APPLE)
    foreach(format IN LISTS SYNTHIA_PLUGIN_FORMATS)
        if(TARGET SynthiaPlugin_${format})
            juce_add_bundle_resources_directory(SynthiaPlugin_${format} "${SYNTHIA_FACTORY_DIR}")
        endif()
    endforeach()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET SynthiaPlugin_VST3)
    # Relink on edits and changes to the file list, including preset deletions.
    file(GLOB_RECURSE factory_files CONFIGURE_DEPENDS "${SYNTHIA_FACTORY_DIR}/*")
    set(factory_manifest "${CMAKE_CURRENT_BINARY_DIR}/factory-files.txt")
    file(GENERATE OUTPUT "${factory_manifest}" CONTENT "${factory_files}")
    set_property(TARGET SynthiaPlugin_VST3 APPEND PROPERTY LINK_DEPENDS "${factory_manifest}" ${factory_files})

    # Stage before JUCE generates the manifest and optionally copies the VST3.
    get_target_property(vst3_bundle SynthiaPlugin_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
    set(factory_destination "${vst3_bundle}/Contents/Resources/factory")
    add_custom_command(TARGET SynthiaPlugin_VST3 PRE_LINK
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${factory_destination}"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${SYNTHIA_FACTORY_DIR}" "${factory_destination}"
        VERBATIM)
endif()

target_compile_definitions(SynthiaPlugin
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_DISABLE_CAUTIOUS_PARAMETER_ID_CHECKING=1
        JUCE_VST3_CAN_REPLACE_VST2=0
        SYNTHIA_PROJECT_VERSION="${PROJECT_VERSION}")

target_link_libraries(SynthiaPlugin
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

juce_generate_juce_header(SynthiaPlugin)

# Strict JSON framing for the offline renderer only. Accept a local source
# checkout via FETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON for offline builds.
include(FetchContent)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(nlohmann_json)

add_executable(SynthiaRender
    src/validation/Control.cpp
    src/validation/ControlFiles.cpp
    ${SYNTHIA_COMMON_SOURCES}
    src/validation/SynthRender.cpp)

target_link_libraries(SynthiaRender
    PRIVATE
        nlohmann_json::nlohmann_json
        juce::juce_core
        juce::juce_audio_basics
        juce::juce_audio_processors
        juce::juce_dsp
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

target_compile_definitions(SynthiaRender
    PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_DISABLE_CAUTIOUS_PARAMETER_ID_CHECKING=1
        SYNTHIA_PROJECT_VERSION="${PROJECT_VERSION}")

if(SYNTHIA_ENABLE_TESTS)
    enable_testing()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    add_executable(SynthiaNativeProcessorTest tests/smoke/NativeProcessorTest.cpp)
    target_include_directories(SynthiaNativeProcessorTest
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}"
            $<TARGET_PROPERTY:SynthiaPlugin,JUCE_GENERATED_SOURCES_DIRECTORY>)
    target_link_libraries(SynthiaNativeProcessorTest
        PRIVATE
            SynthiaPlugin
            juce::juce_audio_utils
            juce::juce_dsp)
    add_test(NAME SynthiaNativeProcessorTest COMMAND SynthiaNativeProcessorTest)
    set_tests_properties(SynthiaNativeProcessorTest PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    add_test(NAME SynthiaReferenceComparisonTest
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/ReferenceComparisonTest.py")
    set_tests_properties(SynthiaReferenceComparisonTest PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    add_executable(SynthiaSmokeTest
        ${SYNTHIA_COMMON_SOURCES}
        tests/smoke/SynthSmokeTest.cpp)

    target_link_libraries(SynthiaSmokeTest
        PRIVATE
            juce::juce_core
            juce::juce_audio_basics
            juce::juce_audio_processors
            juce::juce_dsp
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    target_compile_definitions(SynthiaSmokeTest
        PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_DISABLE_CAUTIOUS_PARAMETER_ID_CHECKING=1
            SYNTHIA_PROJECT_VERSION="${PROJECT_VERSION}")

    add_test(NAME SynthiaSmokeTest COMMAND SynthiaSmokeTest)
    set_tests_properties(SynthiaSmokeTest PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    add_executable(SynthiaContractTest
        ${SYNTHIA_COMMON_SOURCES}
        tests/smoke/SynthContractTest.cpp)

    target_link_libraries(SynthiaContractTest
        PRIVATE
            juce::juce_core
            juce::juce_audio_basics
            juce::juce_audio_processors
            juce::juce_dsp
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    target_compile_definitions(SynthiaContractTest
        PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_DISABLE_CAUTIOUS_PARAMETER_ID_CHECKING=1
            SYNTHIA_PROJECT_VERSION="${PROJECT_VERSION}")

    add_test(NAME SynthiaContractTest COMMAND SynthiaContractTest)
    set_tests_properties(SynthiaContractTest PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    add_executable(SynthiaVoiceCoreTest
        ${SYNTHIA_COMMON_SOURCES}
        tests/smoke/SynthVoiceCoreTest.cpp)

    target_link_libraries(SynthiaVoiceCoreTest
        PRIVATE
            juce::juce_core
            juce::juce_audio_basics
            juce::juce_audio_processors
            juce::juce_dsp
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    target_compile_definitions(SynthiaVoiceCoreTest
        PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_DISABLE_CAUTIOUS_PARAMETER_ID_CHECKING=1
            SYNTHIA_PROJECT_VERSION="${PROJECT_VERSION}")

    add_test(NAME SynthiaVoiceCoreTest COMMAND SynthiaVoiceCoreTest)
    set_tests_properties(SynthiaVoiceCoreTest PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    add_executable(SynthiaDspCoreTest
        ${SYNTHIA_COMMON_SOURCES}
        tests/smoke/SynthDspCoreTest.cpp)

    target_link_libraries(SynthiaDspCoreTest
        PRIVATE
            juce::juce_core
            juce::juce_audio_basics
            juce::juce_audio_processors
            juce::juce_dsp
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    target_compile_definitions(SynthiaDspCoreTest
        PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_DISABLE_CAUTIOUS_PARAMETER_ID_CHECKING=1
            SYNTHIA_PROJECT_VERSION="${PROJECT_VERSION}")

    add_test(NAME SynthiaDspCoreTest COMMAND SynthiaDspCoreTest)
    set_tests_properties(SynthiaDspCoreTest PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Record configured versions, including local dependency overrides.
        get_directory_property(control_juce_version DIRECTORY "${JUCE_SOURCE_DIR}" DEFINITION JUCE_VERSION)
        get_directory_property(control_json_version DIRECTORY "${nlohmann_json_SOURCE_DIR}" DEFINITION nlohmann_json_VERSION)
        file(GENERATE OUTPUT "$<TARGET_FILE_DIR:SynthiaRender>/control-build.json" CONTENT
"{
  \"configuration\": \"$<CONFIG>\",
  \"compiler\": \"${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\",
  \"cmake\": \"${CMAKE_VERSION}\",
  \"juce\": \"${control_juce_version}\",
  \"nlohmann_json\": \"${control_json_version}\"
}
")
        add_test(NAME SynthiaAgentControl
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/AgentControlTest.py" $<TARGET_FILE:SynthiaRender>)
        set_tests_properties(SynthiaAgentControl PROPERTIES TIMEOUT 120)
    endif()

    add_test(NAME SynthiaRenderCoreSuite
        COMMAND SynthiaRender --suite core --output-dir "${CMAKE_CURRENT_BINARY_DIR}/reports/ctest-core")
    set_tests_properties(SynthiaRenderCoreSuite PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    add_test(NAME SynthiaRandomizeRenderTest
        COMMAND SynthiaRender --randomize-test --output "${CMAKE_CURRENT_BINARY_DIR}/reports/ctest-randomize.json")
    set_tests_properties(SynthiaRandomizeRenderTest PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    add_test(NAME SynthiaModulationRouteRenderTest
        COMMAND SynthiaRender --modulation-route-render-test --output "${CMAKE_CURRENT_BINARY_DIR}/reports/ctest-modulation-route-render.json")
    set_tests_properties(SynthiaModulationRouteRenderTest PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    add_test(NAME SynthiaOfflineRealtimeCompareTest
        COMMAND SynthiaRender --offline-realtime-compare-test --output "${CMAKE_CURRENT_BINARY_DIR}/reports/ctest-offline-realtime-compare.json")
    set_tests_properties(SynthiaOfflineRealtimeCompareTest PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    add_test(NAME SynthiaPatchRecreationSuite
        COMMAND SynthiaRender --suite patch-recreation --output-dir "${CMAKE_CURRENT_BINARY_DIR}/reports/ctest-patch-recreation")
    set_tests_properties(SynthiaPatchRecreationSuite PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
