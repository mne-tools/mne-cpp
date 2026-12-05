# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# Runs ex_mri_closed_loop and checks its exit code and the key facts of its telemetry. The scan is deterministic
# (fixed noise seed, the engine waits for the feedback of each TR); latencies are printed, never checked.
#
#   cmake -DEXAMPLE=<path of ex_mri_closed_loop> -P check_telemetry.cmake

if(NOT EXAMPLE)
    message(FATAL_ERROR "pass -DEXAMPLE=<path of ex_mri_closed_loop>")
endif()

execute_process(COMMAND "${EXAMPLE}" RESULT_VARIABLE exit_code OUTPUT_VARIABLE output ERROR_VARIABLE errors)
message("${output}${errors}")
if(NOT exit_code EQUAL 0)
    message(FATAL_ERROR "ex_mri_closed_loop exited with ${exit_code}")
endif()

# The first number after <pattern> in the output
function(read_number pattern variable)
    if(NOT output MATCHES "${pattern}([-+0-9.e]+)")
        message(FATAL_ERROR "the output has no '${pattern}'")
    endif()
    set(${variable} "${CMAKE_MATCH_1}" PARENT_SCOPE)
endfunction()

function(expect condition what)
    if(NOT ${condition})
        message(FATAL_ERROR "${what}")
    endif()
endfunction()

if(NOT output MATCHES "trajectory verification: 24 of 24 lines")
    message(FATAL_ERROR "not every trajectory was verified")
endif()

read_number("reactive graph: " first)
read_number("nodes computed for TR 1, " plain)
read_number("recomputed on a plain TR, " pose)
read_number("at TR 8 \\(pose\\), " trigger)
if(NOT (plain LESS pose AND pose LESS first AND trigger LESS first))
    message(FATAL_ERROR "feedback recomputed more than its downstream nodes: ${first} ${plain} ${pose} ${trigger}")
endif()

read_number("relative to the still head " corrected)
if(corrected LESS 0.99 OR corrected GREATER 1.01)
    message(FATAL_ERROR "the signal after prospective motion correction is ${corrected}, not 1")
endif()

read_number("signal boost after the EEG trigger \\(TR 16-24\\): " boost)
if(NOT boost GREATER 1)
    message(FATAL_ERROR "the signal boost after TR 16 is ${boost}, not above 1")
endif()

read_number("fidelity after motion correction: " fidelity)
read_number("without correction " uncorrected)
if(NOT fidelity GREATER 0.99 OR NOT uncorrected LESS fidelity)
    message(FATAL_ERROR "fidelity ${fidelity} after motion correction, ${uncorrected} without")
endif()

if(NOT output MATCHES "all checks passed")
    message(FATAL_ERROR "a check of the example failed")
endif()
