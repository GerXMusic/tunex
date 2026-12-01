# TuneX - Copyright (C) 2026 Keinoaza
# Part of TuneX, a modified version of PitchNet. Licensed under the GNU
# Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

cmake_minimum_required(VERSION 3.22)
project(TuneXSpy VERSION 0.1.0 LANGUAGES CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR CMAKE_GENERATOR_PLATFORM MATCHES "[Aa][Rr][Mm]")
    message(FATAL_ERROR "El espía de C0 se construye para Windows x64.")
endif()

set(vst3_sdk "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/JUCE/modules/juce_audio_processors_headless/format_types/VST3_SDK")
if(NOT EXISTS "${vst3_sdk}/pluginterfaces/vst/ivstaudioprocessor.h")
    message(FATAL_ERROR "Falta el submódulo local de JUCE (cabeceras VST3).")
endif()

find_package(Threads REQUIRED)
add_library(TuneXSpy MODULE SpyVst3.cpp SpyLog.cpp)
target_compile_features(TuneXSpy PRIVATE cxx_std_17)
target_compile_definitions(TuneXSpy PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_include_directories(TuneXSpy SYSTEM PRIVATE "${vst3_sdk}")
target_link_libraries(TuneXSpy PRIVATE Threads::Threads)
set_target_properties(TuneXSpy PROPERTIES
    PREFIX ""
    SUFFIX ".vst3"
    LIBRARY_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_BINARY_DIR}/TuneXSpy.vst3/Contents/x86_64-win>")
