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
# nothing changes the pictures: the video is kept whole, or lossless
transcode(0 "copied" ${input} ${second}.mkv -y)
# decoded in another order than shown, which AVI does not hold
transcode(0 "written" ${input} ${second}.b.mkv -y -c:v libx264)
transcode(0 "with ffv1" ${second}.b.mkv ${second}.avi -y)
transcode(0 "copied" ${second}.avi ${second}.mkv -y)
transcode(0 "${pictures} pictures written.*copied" ${first} ${second} -y)
transcode(0 "copied" ${second} ${second}.mkv -y -c:v copy)
transcode(0 "copied" ${second} ${second}.ts -y)
transcode(0 "copied" ${second}.ts ${second}.mkv -y)
transcode(0 "with libx265" ${input} ${second}.ts -y)
# what cannot be done as asked is done without loss
transcode(0 "cannot hold ffv1.*with libx265" ${input} ${second}.ts -y -c:v ffv1)
transcode(0 "as it is.*with libx265" ${input} ${second}.ts -y -c:v copy)
transcode(0 "cannot hold ffv1.*, copied" ${second}.ts ${second}.again.ts -y -c:v ffv1)
# where nothing is, the user decides; without a console, vvi stops
transcode(1 "the video.*cannot be kept whole.*-fallback mkv" ${input} ${second}.webm -y)
transcode(1 "the video.*cannot be kept whole" ${input} ${second}.webm -y -fallback stop)
file(REMOVE ${second}.mkv)
transcode(0 "written to ${second}.mkv, copied" ${input} ${second}.webm -y -fallback mkv)
transcode(1 "exists" ${input} ${second}.webm -fallback mkv)
# a container that vvi knows nothing about is not trusted with the pictures
transcode(1 "cannot be kept whole in flac" ${input} ${second}.flac -y)
# H.264 is laid out in another way in AVI
transcode(0 "with libx264" ${input} ${first} -y -c:v libx264 -preset ultrafast)
transcode(0 "copied" ${first} ${second}.avi -y)
transcode(1 "copy leaves the pictures" ${first} ${second} -y -c:v copy -crf 20)
transcode(0 "written" ${first} ${second} -y -preset ultrafast)
# to another program: nothing is said but the video, and no file is called "-"
execute_process(COMMAND ${VVI} ${first} - WORKING_DIRECTORY ${WORK}
                OUTPUT_FILE ${second}.piped.mkv RESULT_VARIABLE result ERROR_VARIABLE errors)
if(result OR NOT errors MATCHES "written to pipe:1, copied" OR EXISTS ${WORK}/-)
    message(FATAL_ERROR "vvi to a pipe: ${result}\n${errors}")
endif()
# what is encoded on the way is for a player
execute_process(COMMAND ${VVI} ${first} - -depth 10 OUTPUT_FILE ${second}.piped.mkv
                RESULT_VARIABLE result ERROR_VARIABLE errors)
if(result OR NOT errors MATCHES "written to pipe:1 with libx264")
    message(FATAL_ERROR "vvi to a player: ${result}\n${errors}")
endif()
transcode(0 "30 pictures written.*copied" ${second}.piped.mkv ${second}.b.mkv -y)
# another depth
transcode(0 "with libx264" ${input} ${first} -y -c:v libx264 -preset ultrafast -depth 10)
transcode(0 "with ffv1" ${input} ${first} -y -c:v ffv1 -depth 9 -precision 64)
transcode(1 "does not take 4:2:0, 12 bits.*is 4:2:0, 10 bits.*-fallback convert" ${input} ${second}
          -y -c:v libx264 -depth 12)
transcode(0 "with some loss.*with libx264" ${input} ${second} -y -c:v libx264 -depth 12
          -fallback convert)
# another pixel format, in the lossless codec of the source, and then the same: nothing is left to change
foreach(pixels yuv422p10 yuv444p gbrp gbrp12 gray yuv420p16)
    transcode(0 "written.*with rawvideo" ${input} ${first} -y -pix_fmt ${pixels})
    transcode(0 "copied" ${first} ${second}.mkv -y -pix_fmt ${pixels})
endforeach()
transcode(0 "with rawvideo" ${input} ${first} -y -pix_fmt yuv444p10)
transcode(0 "with rawvideo" ${first} ${second}.mkv -y -pix_fmt yuv420p)
transcode(0 "ffv1 does not take nv12, it gets yuv420p" ${input} ${first} -y -c:v ffv1 -pix_fmt nv12)
transcode(0 "with libx264" ${input} ${first} -y -c:v libx264 -pix_fmt nv12)
transcode(1 "does not take 4:4:4, 12 bits.*-fallback convert" ${input} ${second}
          -y -c:v libx264 -pix_fmt yuv444p12)
transcode(1 "copy leaves the pictures" ${input} ${second} -y -c:v copy -pix_fmt yuv444p)
transcode(0 "warning: HDR in 8 bits" ${input} ${first} -y -hdr -pix_fmt yuv444p)
transcode(0 "with rawvideo" ${input} ${first} -y -hdr -pix_fmt yuv422p12)
# colours the encoder does not have: better ones, or worse ones if the user accepts them
string(REPEAT "A" 8192 picture)
foreach(layout IN ITEMS 422 411)
    set(video "YUV4MPEG2 W64 H64 F25:1 Ip A1:1 C${layout}\n")
    foreach(i RANGE 1 5)
        if(layout EQUAL 422)
            string(APPEND video "FRAME\n${picture}")
        else()
            string(SUBSTRING "${picture}" 0 6144 smaller)
            string(APPEND video "FRAME\n${smaller}")
        endif()
    endforeach()
    file(WRITE ${WORK}/transcode-${layout}.y4m "${video}")
endforeach()
transcode(0 "with ffv1" ${WORK}/transcode-411.y4m ${first} -y -c:v ffv1)
transcode(0 "libx265 does not take 4:1:1, 8 bits, it gets 4:2:2, 8 bits" ${WORK}/transcode-411.y4m
          ${first} -y -crf 20)
transcode(0 "prores_ks does not take 4:2:0, 8 bits, it gets 4:2:2, 10 bits" ${input} ${first} -y
          -c:v prores_ks)
transcode(1 "mpeg4 does not take 4:2:2, 8 bits, the closest it takes is 4:2:0, 8 bits.*convert"
          ${WORK}/transcode-422.y4m ${first} -y -c:v mpeg4)
transcode(0 "with mpeg4" ${WORK}/transcode-422.y4m ${first} -y -c:v mpeg4 -fallback convert)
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

# the container: Matroska unless the name or -f says otherwise, whatever the source
function(starts_with file pattern)
    file(READ ${file} head LIMIT 12 HEX)
    if(NOT head MATCHES "^${pattern}")
        message(FATAL_ERROR "${file} is not in the expected container: ${head}")
    endif()
endfunction()
set(matroska "1a45dfa3")
set(iso "........66747970")
set(name ${WORK}/transcode-container)
file(COPY_FILE ${input} ${name}.y4m)
transcode(0 "written to ${name}.vvi.mkv" ${name}.y4m -y -preset ultrafast)
starts_with(${name}.vvi.mkv ${matroska})
transcode(0 "written to ${name}.vvi.mp4" ${name}.y4m -y -f mp4 -preset ultrafast)
starts_with(${name}.vvi.mp4 ${iso})
# from MP4 it is Matroska again
transcode(0 "written to ${name}.vvi.vvi.mkv" ${name}.vvi.mp4 -y -preset ultrafast)
starts_with(${name}.vvi.vvi.mkv ${matroska})
transcode(0 "written to ${name}.vvi.ts" ${name}.y4m -y -f mpegts -preset ultrafast)
starts_with(${name}.vvi.ts "47")
transcode(0 "written" ${name}.y4m ${name} -y -preset ultrafast)
starts_with(${name} ${matroska})
transcode(0 "written" ${name}.y4m ${name}.mp4 -y -f matroska -preset ultrafast)
starts_with(${name}.mp4 ${matroska})

# interlaced pictures: the video says it, or the container, or the output becomes Matroska
set(woven ${WORK}/transcode-woven)
file(READ ${input} video)
string(REPLACE " Ip " " It " video "${video}")
file(WRITE ${woven}.y4m "${video}")
file(REMOVE ${woven}.mkv ${woven}.vvi.mkv)
transcode(0 "with libx264" ${woven}.y4m ${woven}.ts -y -c:v libx264 -preset ultrafast)
transcode(0 "with libx265" ${woven}.y4m ${woven}.mp4 -y -c:v libx265 -preset ultrafast)
transcode(1 "neither libx265 nor mpegts can say.*-fallback mkv" ${woven}.y4m ${woven}.b.ts -y
          -c:v libx265)
if(EXISTS ${woven}.b.ts)
    message(FATAL_ERROR "a refused output was written")
endif()
transcode(0 "written to ${woven}.mkv with libx265" ${woven}.y4m ${woven}.ts -y -c:v libx265
          -preset ultrafast -fallback mkv)
# copied: the container of the source was the only one to say it
transcode(1 "neither hevc nor mpegts can say" ${woven}.mkv ${woven}.b.ts -y)
transcode(0 "copied" ${woven}.mkv ${woven}.c.mkv -y)

# another shape is only said, and has to be
transcode(0 "copied" ${second}.b.mkv ${second}.shape.ts -y -aspect 16:9)
transcode(0 "with ffv1" ${second}.b.mkv ${second}.shape.mkv -y -aspect 2.39 -depth 10)
transcode(0 "with mpeg4" ${input} ${second}.shape.mkv -y -c:v mpeg4)
transcode(1 "neither mpeg4 nor mpegts can say.*-fallback mkv" ${second}.shape.mkv
          ${second}.shape.ts -y -aspect 16/9)

# HDR10 of an SDR source: 10 bits, in HEVC; not of an HDR one, nor quietly in 8 bits
set(hdr ${WORK}/transcode-hdr)
transcode(0 "with libx265" ${input} ${hdr}.mkv -y -hdr -preset ultrafast)
# without loss, unless a quality is asked for
transcode(0 "with rawvideo" ${input} ${hdr}.b.mkv -y -hdr)
transcode(0 "with ffv1" ${second}.b.mkv ${hdr}.b.mkv -y -hdr)
transcode(0 "with libx265" ${input} ${hdr}.b.ts -y -hdr)
transcode(0 "with libx265" ${input} ${hdr}.b.mkv -y -hdr -crf 30)
transcode(0 "with ffv1" ${second}.b.mkv ${hdr}.b.mkv -y -depth 10)
transcode(1 "cannot be kept whole" ${input} ${hdr}.b.webm -y -hdr)
transcode(1 "HDR already" ${hdr}.mkv ${hdr}.b.mkv -y -hdr)
# and back; an SDR source is refused. 12 bits become 14, which HEVC does not have
transcode(0 "with ffv1" ${hdr}.mkv ${hdr}.b.mkv -y -sdr)
transcode(0 "with libx265" ${input} ${hdr}.12.mkv -y -hdr -depth 12 -c:v libx265 -preset ultrafast)
transcode(0 "with ffv1" ${hdr}.12.mkv ${hdr}.b.mkv -y -sdr)
transcode(1 "does not take 4:2:0, 14 bits.*-fallback convert" ${hdr}.12.mkv ${hdr}.b.mkv -y -sdr
          -c:v libx265)
transcode(1 "does not take 4:2:0, 14 bits.*-fallback mkv" ${hdr}.12.mkv ${hdr}.b.ts -y -sdr)
transcode(0 "written to ${hdr}.b.mkv with ffv1" ${hdr}.12.mkv ${hdr}.b.ts -y -sdr -fallback mkv)
transcode(1 "does not say that it is in HDR" ${input} ${hdr}.b.mkv -y -sdr)
# it keeps the primaries of the source, BT.2020 here, also when narrower ones are asked for
transcode(0 "written" ${hdr}.mkv ${hdr}.b.mkv -y -sdr)
transcode(0 "bt2020 changes nothing" ${hdr}.b.mkv ${hdr}.c.mkv -y -gamut bt2020)
transcode(0 "written" ${hdr}.mkv ${hdr}.b.mkv -y -sdr -gamut p3)
transcode(0 "bt2020 changes nothing" ${hdr}.b.mkv ${hdr}.c.mkv -y -gamut bt2020)
# the same pictures in a file that cannot say it
transcode(0 "are written without saying it.*with ffv1" ${hdr}.mkv ${hdr}.b.avi -y -sdr -c:v ffv1)
# more saturated: the pictures are converted, and not copied
foreach(profile low medium high 1 2 3)
    transcode(0 "^[^:]*vvi: ${pictures} pictures written.*with" ${input} ${hdr}.b.mkv -y -boost ${profile})
    transcode(0 "boost changes nothing.*copied" ${hdr}.b.mkv ${hdr}.c.mkv -y -boost ${profile})
endforeach()
foreach(profile none 0)
    transcode(0 "^[^:]*vvi: ${pictures} pictures written.*copied" ${input} ${hdr}.b.mkv -y -boost ${profile})
endforeach()

# darker than black, which 9 bits hold: the bits of -boost are enough for it, in the same subsampling
string(REPEAT "\t" 4096 picture)
string(REPEAT "~" 2048 chroma)
set(dark ${WORK}/transcode-dark)
file(WRITE ${dark}.y4m "YUV4MPEG2 W64 H64 F25:1 Ip A1:1 C420mpeg2\nFRAME\n${picture}${chroma}")
transcode(0 "9 bits in the output" ${dark}.y4m ${dark}.mkv -y -c:v ffv1 -range limited)
transcode(0 "written" ${dark}.y4m ${dark}.mkv -y -c:v ffv1 -range limited -boost medium)
transcode(0 "copied" ${dark}.mkv ${dark}.b.mkv -y -pix_fmt yuv420p10)
# and without a range asked for, the overshoot is back before the boost: no full range is needed
transcode(0 "^[^:]*vvi: 1 pictures written" ${dark}.y4m ${dark}.mkv -y -c:v ffv1 -boost medium)
transcode(0 "copied" ${dark}.mkv ${dark}.b.mkv -y -pix_fmt yuv420p10)
transcode(0 "boost changes nothing.*copied" ${hdr}.mkv ${hdr}.b.mkv -y -boost medium)
# the colours first, then the light
transcode(0 "written" ${input} ${hdr}.b.mkv -y -boost medium -hdr -pix_fmt yuv420p12)
transcode(1 "HDR already" ${hdr}.b.mkv ${hdr}.c.mkv -y -hdr)
transcode(0 "boost changes nothing.*written" ${hdr}.b.mkv ${hdr}.c.mkv -y -boost medium -sdr)
transcode(0 "warning: HDR in 8 bits" ${input} ${hdr}.b.mkv -y -hdr -depth 8 -c:v libx264)
transcode(0 "with libx264" ${input} ${hdr}.b.mp4 -y -hdr -white 200 -gamut source -c:v libx264)

# the primaries stay those of the source, or are said to be others, once, in a file that can say it
transcode(0 "^[^:]*vvi: ${pictures} pictures written.*copied" ${input} ${hdr}.b.mkv -y)
transcode(0 "shown as p3.*copied" ${input} ${hdr}.b.mkv -y -gamut p3)
transcode(0 "^[^p]*vvi: ${pictures} pictures written.*copied" ${hdr}.b.mkv ${hdr}.c.mkv -y)
transcode(0 "shown as bt2020.*copied" ${hdr}.b.mkv ${hdr}.c.mkv -y -gamut bt2020)
transcode(0 "-gamut p3 changes nothing.*copied" ${hdr}.c.mkv ${hdr}.d.mkv -y -gamut p3)
transcode(0 "shown as p3.*with libx264" ${input} ${hdr}.b.mp4 -y -c:v libx264 -preset ultrafast -gamut p3)
transcode(1 "cannot say how saturated.*-fallback mkv" ${input} ${hdr}.b.avi -y -c:v ffv1 -gamut p3)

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
