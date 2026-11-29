# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Runs every tool of TOOL_LIST ("<name>|<path>" per line) with --help and --version: each must exit 0, the help
# must name the tool and the version must report VERSION. Lists every failure, then fails if there was one.

if(NOT TOOL_LIST OR NOT VERSION)
    message(FATAL_ERROR "usage: cmake -DTOOL_LIST=<file> -DVERSION=<x.y.z> -P run_tool_smoke.cmake")
endif()

file(STRINGS "${TOOL_LIST}" tool_lines)
list(LENGTH tool_lines tool_count)
if(tool_count EQUAL 0)
    message("MNE_TEST_SKIPPED: this configuration builds no command-line tools")
    return()
endif()

set(failures "")
foreach(line IN LISTS tool_lines)
    string(REPLACE "|" ";" fields "${line}")
    list(GET fields 0 name)
    list(GET fields 1 path)
    if(NOT EXISTS "${path}")
        list(APPEND failures "${name}: not built (${path})")
        continue()
    endif()
    foreach(option IN ITEMS --help --version)
        execute_process(COMMAND "${path}" ${option}
                        RESULT_VARIABLE result
                        OUTPUT_VARIABLE output
                        ERROR_VARIABLE output
                        TIMEOUT 60)
        if(option STREQUAL "--help")
            set(expected "${name}")
        else()
            set(expected "${VERSION}")
        endif()
        string(FIND "${output}" "${expected}" found)
        if(NOT result STREQUAL "0")
            list(APPEND failures "${name} ${option}: exit ${result}")
        elseif(found EQUAL -1)
            list(APPEND failures "${name} ${option}: the output does not contain '${expected}'")
        endif()
    endforeach()
endforeach()

if(failures)
    list(LENGTH failures failure_count)
    list(JOIN failures "\n  " failure_text)
    message(FATAL_ERROR "${failure_count} smoke check(s) of ${tool_count} tools fail:\n  ${failure_text}")
endif()
message(STATUS "${tool_count} tools: --help and --version exit 0")
