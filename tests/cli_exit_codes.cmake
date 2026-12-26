# SPDX-License-Identifier: GPL-3.0-or-later
# Exit codes of the program (AGENTS.md section 4.4)
function(expect code)
    execute_process(COMMAND ${VVI} ${ARGN} RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
    if(NOT result STREQUAL code)
        message(FATAL_ERROR "vvi ${ARGN}: exit ${result}, expected ${code}")
    endif()
endfunction()

expect(0 --help)
expect(0 --version)
expect(2)
expect(2 --no-such-option)
