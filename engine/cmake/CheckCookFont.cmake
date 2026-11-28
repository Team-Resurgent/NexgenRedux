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
