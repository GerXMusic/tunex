# TuneX - Copyright (C) 2026 Keinoaza
# Part of TuneX, a modified version of PitchNet. Licensed under the GNU
# Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#
# Removes absolute rpaths from a macOS binary and fails if one is left.
#
# Linking against the ONNX Runtime library in the build tree records that
# folder (an absolute path of the build machine, including the user name) as
# an rpath. Shipped bundles find the library in Contents/Frameworks through
# @loader_path / @executable_path, so absolute rpaths are only a leak.
#
# Universal 2: otool -l lists the load commands of every slice, so the same
# rpath appears once per architecture and install_name_tool -delete_rpath
# fails on the second pass (or when a slice does not carry it). The binary is
# thinned per architecture, stripped slice by slice and recombined, which also
# handles asymmetric rpaths. lipo invalidates the signature, so the result is
# signed ad hoc (the workflow signs the bundle again anyway).
#
#   cmake -DBINARY=<bundle>/Contents/MacOS/<name> -P StripBuildRpaths.cmake

if(NOT BINARY OR NOT EXISTS "${BINARY}")
    message(FATAL_ERROR "StripBuildRpaths: BINARY not found: '${BINARY}'")
endif()

function(read_rpaths binary out_var)
    execute_process(COMMAND otool -l "${binary}"
                    OUTPUT_VARIABLE load_commands
                    RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "StripBuildRpaths: otool failed on ${binary}")
    endif()
    string(REGEX MATCHALL "cmd LC_RPATH\n[^\n]*\n[ \t]*path [^\n]+ \\(offset [0-9]+\\)"
           entries "${load_commands}")
    set(paths "")
    foreach(entry IN LISTS entries)
        string(REGEX REPLACE ".*path ([^\n]+) \\(offset [0-9]+\\)$" "\\1" path "${entry}")
        list(APPEND paths "${path}")
    endforeach()
    if(paths)
        list(REMOVE_DUPLICATES paths)
    endif()
    set(${out_var} "${paths}" PARENT_SCOPE)
endfunction()

function(strip_absolute_rpaths binary)
    read_rpaths("${binary}" rpaths)
    foreach(path IN LISTS rpaths)
        if(path MATCHES "^/")
            execute_process(COMMAND install_name_tool -delete_rpath "${path}" "${binary}"
                            RESULT_VARIABLE result ERROR_VARIABLE error)
            if(NOT result EQUAL 0)
                message(FATAL_ERROR "StripBuildRpaths: could not delete rpath ${path}: ${error}")
            endif()
        endif()
    endforeach()
endfunction()

execute_process(COMMAND lipo -archs "${BINARY}"
                OUTPUT_VARIABLE archs
                OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE lipo_result)
if(lipo_result EQUAL 0 AND archs)
    separate_arguments(arch_list UNIX_COMMAND "${archs}")
else()
    set(arch_list "")
endif()

list(LENGTH arch_list arch_count)
if(arch_count GREATER 1)
    set(thinned "")
    foreach(arch IN LISTS arch_list)
        set(thin "${BINARY}.strip-${arch}")
        file(REMOVE "${thin}")
        execute_process(COMMAND lipo -thin "${arch}" -output "${thin}" "${BINARY}"
                        RESULT_VARIABLE result ERROR_VARIABLE error)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "StripBuildRpaths: could not thin ${arch}: ${error}")
        endif()
        strip_absolute_rpaths("${thin}")
        list(APPEND thinned "${thin}")
    endforeach()
    execute_process(COMMAND lipo -create -output "${BINARY}" ${thinned}
                    RESULT_VARIABLE result ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "StripBuildRpaths: could not recombine ${BINARY}: ${error}")
    endif()
    foreach(thin IN LISTS thinned)
        file(REMOVE "${thin}")
    endforeach()
    execute_process(COMMAND codesign --force --sign - "${BINARY}"
                    RESULT_VARIABLE result ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(WARNING "StripBuildRpaths: ad-hoc re-sign failed: ${error}")
    endif()
else()
    strip_absolute_rpaths("${BINARY}")
endif()

read_rpaths("${BINARY}" rpaths)
foreach(path IN LISTS rpaths)
    if(path MATCHES "^/")
        message(FATAL_ERROR "StripBuildRpaths: absolute rpath left in ${BINARY}: ${path}")
    endif()
endforeach()
