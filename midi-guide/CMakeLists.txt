# TuneX MIDI Guide - AGPL-3.0
cmake_minimum_required(VERSION 3.22)
project(TuneXMidiGuide VERSION 0.1.2 LANGUAGES C CXX)

if(NOT (WIN32 OR APPLE) OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "TuneX MIDI Guide requires Windows x64 or macOS 64-bit")
endif()
if(WIN32 AND CMAKE_GENERATOR_PLATFORM MATCHES "[Aa][Rr][Mm]")
    message(FATAL_ERROR "TuneX MIDI Guide C2 requires Windows x64")
endif()

set(root "${CMAKE_CURRENT_LIST_DIR}/..")
if(NOT TARGET juce::juce_audio_processors)
    add_subdirectory("${root}/third_party/JUCE" JUCE)
endif()

juce_add_plugin(TuneXMidiGuide
    PRODUCT_NAME "TuneX MIDI Guide"
    COMPANY_NAME "GerX"
    COMPANY_COPYRIGHT "Copyright 2026 Germán Aguirre (GerX)"
    BUNDLE_ID "com.keinoaza.tunexmidiguide"
    PLUGIN_MANUFACTURER_CODE TunD
    PLUGIN_CODE TxMg
    FORMATS VST3
    VST3_CATEGORIES Fx Tools
    IS_MIDI_EFFECT TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(TuneXMidiGuide PRIVATE MidiGuidePlugin.cpp PlaybackCapture.cpp
    "${root}/Source/Models/MidiGuideJson.cpp"
    "${root}/Source/Plugin/ReaperMidiGuideLink.cpp")
target_include_directories(TuneXMidiGuide SYSTEM PRIVATE
    "${root}/third_party/JUCE/modules/juce_audio_processors_headless/format_types/VST3_SDK")
target_compile_definitions(TuneXMidiGuide PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(TuneXMidiGuide PRIVATE juce::juce_audio_processors)
