# TuneX - Copyright (C) 2026 Keinoaza
# Part of TuneX, a modified version of PitchNet. Licensed under the GNU
# Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#
# V5 (D-405): guardia contra tests vacuos.
#
# `assert()` compila a nada con NDEBUG, que toda configuracion Release define.
# Un test escrito con `assert()` pasa sin comprobar nada: en V1 se midieron 82
# de esos en cinco ficheros (AraRegionSliceTests 33, AraRegionMergeTests 22,
# PitchDriftTests 10, NoteGainCurveTests 10, VisualWaveformEnvelopeTests 7) y
# los cinco "pasaban" en Release sin haber comprobado una sola linea.
#
# Regla: en tests/ solo se comprueba con CHECK (tests/TestAssert.h), que es un
# `if` y se comporta igual en todas las configuraciones.
#
#   cmake -DTEST_DIR=<repo>/tests -P TestGuard.cmake
#
# Excepcion documentada: V1ReleaseFlagsCharTests.cpp usa `assert(false)` a
# proposito para MEDIR la vacuidad del baseline de V1. Es la unica linea
# permitida y vive en un fichero de caracterizacion, no de verificacion.

if(NOT TEST_DIR)
    message(FATAL_ERROR "TestGuard: pass -DTEST_DIR=<repo>/tests")
endif()

file(GLOB test_files "${TEST_DIR}/*.cpp" "${TEST_DIR}/*.h")

# Ficheros con `assert()` permitido, con su motivo.
set(allowed
    "V1ReleaseFlagsCharTests.cpp" # mide la vacuidad del baseline de V1
    "TestAssert.h")               # define el macro y lo explica

set(violations "")
foreach(file IN LISTS test_files)
    get_filename_component(name "${file}" NAME)
    if(name IN_LIST allowed)
        continue()
    endif()

    file(READ "${file}" content)
    # Una entrada por linea, con su numero exacto.
    string(REPLACE "\r\n" "\n" content "${content}")
    string(REPLACE "\n" ";" lines "${content}")
    set(number 0)
    foreach(line IN LISTS lines)
        math(EXPR number "${number} + 1")
        # Comentarios y cadenas fuera: un `assert` mencionado no es una llamada.
        string(REGEX REPLACE "\"([^\"\\\\]|\\\\.)*\"" "\"\"" code "${line}")
        string(REGEX REPLACE "//.*$" "" code "${code}")
        # `static_assert` queda fuera: el caracter anterior es `_`.
        if(code MATCHES "(^|[^A-Za-z0-9_])assert[ \t]*\\(")
            string(STRIP "${line}" shown)
            string(APPEND violations "  ${name}:${number}: ${shown}\n")
        endif()
    endforeach()
endforeach()

if(violations)
    message(FATAL_ERROR
        "TestGuard (no-bare-assert): tests/ tiene assert() estandar, que en Release compila a nada:\n"
        "${violations}"
        "Usa CHECK de tests/TestAssert.h: es un `if`, no depende de NDEBUG y falla el proceso con codigo distinto de cero (ver D-405).")
endif()

message(STATUS "TestGuard (no-bare-assert): passed")
