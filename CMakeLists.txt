cmake_minimum_required(VERSION 3.22)
project(ConsoleLink VERSION 1.7.1 LANGUAGES C CXX)

set(JUCE_PATH "" CACHE PATH "Optional local JUCE 8 checkout")
if(JUCE_PATH)
    add_subdirectory("${JUCE_PATH}" "${CMAKE_BINARY_DIR}/JUCE")
    set(CONSOLE_LINK_JUCE_ROOT "${JUCE_PATH}")
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.16-security
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
    set(CONSOLE_LINK_JUCE_ROOT "${juce_SOURCE_DIR}")
endif()
get_directory_property(JUCE_VERSION DIRECTORY "${CONSOLE_LINK_JUCE_ROOT}" DEFINITION JUCE_VERSION)
if(NOT JUCE_VERSION VERSION_GREATER_EQUAL 8.0 OR NOT JUCE_VERSION VERSION_LESS 9.0)
    message(FATAL_ERROR "CONSOLE LINK requires JUCE 8.x")
endif()

juce_add_plugin(ConsoleLink
    COMPANY_NAME "papielguapo"
    BUNDLE_ID "com.papielguapo.consolelink"
    PLUGIN_MANUFACTURER_CODE Piel
    PLUGIN_CODE Cnlk
    PRODUCT_NAME "CONSOLE LINK"
    FORMATS VST3
    VST3_CATEGORIES Fx Tools
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(ConsoleLink PRIVATE
    Source/PluginProcessor.h Source/PluginProcessor.cpp Source/AnalogDrift.h
    Source/PluginEditor.h Source/PluginEditor.cpp
    Source/FLResamplingEngine.h Source/FLResamplingEngine.cpp)
juce_add_binary_data(ConsoleLinkSkin HEADER_NAME ConsoleLinkSkinData.h
    NAMESPACE ConsoleLinkSkinData SOURCES Assets/HeatMetal.jpg)
target_compile_features(ConsoleLink PRIVATE cxx_std_17)
target_compile_definitions(ConsoleLink PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(ConsoleLink PRIVATE
    juce::juce_audio_utils ConsoleLinkSkin
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)

option(CONSOLE_LINK_BUILD_TESTS "Build DSP regression checks" OFF)
if(CONSOLE_LINK_BUILD_TESTS)
    enable_testing()
    juce_add_console_app(ConsoleLinkTests PRODUCT_NAME "Console Link DSP Checks")
    target_sources(ConsoleLinkTests PRIVATE Tests/DspChecks.cpp Tests/AnalogChecks.cpp)
    target_include_directories(ConsoleLinkTests PRIVATE Source)
    target_compile_features(ConsoleLinkTests PRIVATE cxx_std_17)
    target_link_libraries(ConsoleLinkTests PRIVATE ConsoleLink juce::juce_audio_utils)
    add_test(NAME ConsoleLinkDSP COMMAND ConsoleLinkTests)
    juce_add_console_app(ConsoleLinkEvidence PRODUCT_NAME "CONSOLE LINK Audio Evidence")
    target_sources(ConsoleLinkEvidence PRIVATE Tests/AudioEvidence.cpp)
    target_include_directories(ConsoleLinkEvidence PRIVATE Source)
    target_compile_features(ConsoleLinkEvidence PRIVATE cxx_std_17)
    target_link_libraries(ConsoleLinkEvidence PRIVATE ConsoleLink juce::juce_audio_utils juce::juce_dsp)
endif()
