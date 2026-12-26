# SPDX-License-Identifier: GPL-3.0-or-later
# A small video goes through the program, then its own output does.
set(input ${WORK}/transcode-input.y4m)
set(first ${WORK}/transcode-first.mkv)
set(second ${WORK}/transcode-second.mp4)
set(pictures 30)

# 64x64 4:2:0 pictures of one grey: 6144 bytes each
string(REPEAT "A" 6144 picture)
set(video "YUV4MPEG2 W64 H64 F25:1 Ip A1:1 C420jpeg\n")
foreach(i RANGE 1 ${pictures})
    string(APPEND video "FRAME\n${picture}")
endforeach()
file(WRITE ${input} "${video}")
file(REMOVE ${first} ${second})

function(transcode code pattern)
    execute_process(COMMAND ${VVI} ${ARGN} RESULT_VARIABLE result ERROR_VARIABLE errors)
    if(NOT result STREQUAL code OR NOT errors MATCHES "${pattern}")
        message(FATAL_ERROR "vvi ${ARGN}: exit ${result}, expected ${code} and '${pattern}'\n${errors}")
    endif()
endfunction()

transcode(0 "${pictures} pictures written" ${input} ${first} -preset ultrafast)
transcode(0 "${pictures} pictures written" ${first} ${second} -c:v libx264 -preset ultrafast)
# another depth
transcode(0 "with libx264" ${input} ${first} -y -c:v libx264 -preset ultrafast -depth 10)
transcode(0 "with ffv1" ${input} ${first} -y -c:v ffv1 -depth 9 -precision 64)
transcode(1 "does not take" ${input} ${second} -y -c:v libx264 -depth 12)
transcode(0 "${pictures} pictures written" ${input} ${first} -y -preset ultrafast)
# an existing output is only replaced on demand, and never the input
transcode(1 "exists" ${input} ${first})
transcode(0 "${pictures} pictures written" ${input} ${first} -y -preset ultrafast)
transcode(1 "input file" ${first} ${first} -y)
# a failure leaves no half-written file
file(REMOVE ${second})
transcode(1 "no encoder" ${input} ${second} -c:v no-such-encoder)
if(EXISTS ${second})
    message(FATAL_ERROR "a failed run left ${second}")
endif()

# timestamps that restart in the middle of a stream, as on DVD, are repaired
set(part ${WORK}/transcode-part.ts)
set(joined ${WORK}/transcode-joined.ts)
transcode(0 "${pictures} pictures written" ${input} ${part} -y -c:v libx264 -preset ultrafast)
execute_process(COMMAND ${CMAKE_COMMAND} -E cat ${part} ${part}
                OUTPUT_FILE ${joined} RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "cannot join ${part}")
endif()
transcode(0 "60 pictures written.*1 timestamp jumps" ${joined} ${second} -y -preset ultrafast)
