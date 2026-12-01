# TuneX - Copyright (C) 2026 Keinoaza
# Part of TuneX, a modified version of PitchNet. Licensed under the GNU
# Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

cmake_minimum_required(VERSION 3.22)
project(TuneXIdentityProbe VERSION 0.1.0 LANGUAGES C CXX)

set(deps "${CMAKE_CURRENT_SOURCE_DIR}/../../../third_party")
add_subdirectory("${deps}/JUCE" JUCE)
juce_set_ara_sdk_path("${deps}/ARA_SDK")

option(TUNEX_C1_PROBE_SOURCE "Build the plain VST3 sender instead of the ARA receiver" OFF)
if(TUNEX_C1_PROBE_SOURCE)
    set(product "TuneX Identity Emitter")
    set(bundle_id "com.keinoaza.tunexidentityemitter")
    set(plugin_code TxIe)
    set(has_ara FALSE)
else()
    set(product "TuneX Identity Probe")
    set(bundle_id "com.keinoaza.tunexidentityprobe")
    set(plugin_code TxIp)
    set(has_ara TRUE)
endif()

juce_add_plugin(TuneXIdentityProbe
    PRODUCT_NAME "${product}"
    COMPANY_NAME "Keinoaza"
    BUNDLE_ID "${bundle_id}"
    PLUGIN_MANUFACTURER_CODE TunD
    PLUGIN_CODE ${plugin_code}
    FORMATS VST3
    IS_ARA_EFFECT ${has_ara}
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(TuneXIdentityProbe PRIVATE IdentityProbe.cpp)
target_include_directories(TuneXIdentityProbe SYSTEM PRIVATE
    "${deps}/JUCE/examples/Plugins/extern"
    "${deps}/JUCE/modules/juce_audio_processors_headless/format_types/VST3_SDK")
target_compile_definitions(TuneXIdentityProbe PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(TuneXIdentityProbe PRIVATE juce::juce_audio_processors)
