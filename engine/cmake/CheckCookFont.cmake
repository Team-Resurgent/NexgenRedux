# cook font, end to end: an SSFN font made again keeps its grid, and characters can be chosen, copied and left out.
# cmake -DCOOK=<cook> -DFONT=<freesans.sfn> -DOUT=<folder> -P CheckCookFont.cmake
cmake_minimum_required(VERSION 3.21)

function(cook_info file want)
  execute_process(COMMAND ${COOK} font --info ${file} OUTPUT_VARIABLE _info RESULT_VARIABLE _result)
  if(NOT _result EQUAL 0)
    message(FATAL_ERROR "cook font --info ${file} failed")
  endif()
  string(FIND "${_info}" "${want}" _at)
  if(_at EQUAL -1)
    message(FATAL_ERROR "${file}: wanted \"${want}\" in:\n${_info}")
  endif()
endfunction()

function(cook_font)
  execute_process(COMMAND ${COOK} font -q ${ARGN} RESULT_VARIABLE _result ERROR_VARIABLE _error)
  if(NOT _result EQUAL 0)
    message(FATAL_ERROR "cook font ${ARGN} failed: ${_error}")
  endif()
endfunction()

file(MAKE_DIRECTORY ${OUT})

# All of it, again: the same grid, and every character.
cook_font(-U ${FONT} ${OUT}/whole.sfn)
cook_info(${OUT}/whole.sfn "grid 255 by 192, baseline 148, underline 176")
cook_info(${OUT}/whole.sfn "FreeSans")

# Some of it: A to Y, with A again in the private use area, and its own name.
cook_font(-r 65 90 -S U+005A -c U+0041=U+E000 -n "Test" ${FONT} ${OUT}/some.sfn)
cook_info(${OUT}/some.sfn "26 characters")
cook_info(${OUT}/some.sfn "U+0041-0059 U+E000")
cook_info(${OUT}/some.sfn "name      Test")
cook_info(${OUT}/some.sfn "(gzipped)")

# A bitmap 16 pixels high.
cook_font(-B 16 -r "Basic Latin" ${FONT} ${OUT}/bitmap.sfn)
cook_info(${OUT}/bitmap.sfn "by 16,")

# Asked wrongly: 2.
execute_process(COMMAND ${COOK} font -r "No such block" ${FONT} ${OUT}/x.sfn RESULT_VARIABLE _result OUTPUT_QUIET ERROR_QUIET)
if(NOT _result EQUAL 2)
  message(FATAL_ERROR "an unknown block should be asked wrongly, not ${_result}")
endif()

# Bitmap fonts: a BDF of two letters, and the same as Unifont's .hex. They keep their own pixels: a grid 16 high.
file(WRITE ${OUT}/two.bdf "STARTFONT 2.1\nFONT -test-two\nSIZE 16 75 75\nFONTBOUNDINGBOX 8 16 0 -4\nSTARTPROPERTIES 2\nFONT_ASCENT 12\nFONT_DESCENT 4\nENDPROPERTIES\nCHARS 2\n"
  "STARTCHAR A\nENCODING 65\nDWIDTH 8 0\nBBX 8 16 0 -4\nBITMAP\n00\n00\n00\n18\n24\n42\n42\n7E\n42\n42\n42\n42\n00\n00\n00\n00\nENDCHAR\n"
  "STARTCHAR B\nENCODING 66\nDWIDTH 8 0\nBBX 8 16 0 -4\nBITMAP\n00\n00\n00\n7C\n42\n42\n7C\n42\n42\n42\n42\n7C\n00\n00\n00\n00\nENDCHAR\nENDFONT\n")
cook_font(${OUT}/two.bdf ${OUT}/two-bdf.sfn)
cook_info(${OUT}/two-bdf.sfn "grid 8 by 16, baseline 12")
cook_info(${OUT}/two-bdf.sfn "U+0041-0042")
file(WRITE ${OUT}/two.hex "0041:00000018244242427E424242420000000000\n0042:0000007C42427C424242427C0000000000\n")
cook_font(${OUT}/two.hex ${OUT}/two-hex.sfn)
cook_info(${OUT}/two-hex.sfn "2 characters")
# With outlines, bitmaps are scaled to their grid.
cook_font(-r 97 122 ${FONT} ${OUT}/two.bdf ${OUT}/mixed.sfn)
cook_info(${OUT}/mixed.sfn "U+0041-0042 U+0061-007A")
# Pixels drawn by hand, in the BDF's own pixels: C, two by two, of two colours. It is a pixel map, and the grid stays.
file(WRITE ${OUT}/drawn.txt "67 0.5 bitmap 0.0625 0.5 0.0625 2 2 FFFF0000FF00FF0000000000FFFF0000\n")
cook_font(--edits ${OUT}/drawn.txt ${OUT}/two.bdf ${OUT}/drawn.sfn)
cook_info(${OUT}/drawn.sfn "grid 8 by 16, baseline 12")
cook_info(${OUT}/drawn.sfn "U+0041-0043")
# A bitmap fitted to its pixels, as hinting does: the same grid as one not fitted.
cook_font(-B 16 --fit -r "Basic Latin" ${FONT} ${OUT}/fitted.sfn)
cook_info(${OUT}/fitted.sfn "by 16,")
# Kerning by hand: a pair added, kept in the font.
file(WRITE ${OUT}/kerning.txt "65 86 -0.1\n")
cook_font(-r "Basic Latin" --kerning ${OUT}/kerning.txt ${FONT} ${OUT}/kerned.sfn)
cook_info(${OUT}/kerned.sfn ", 1 with kerning")
