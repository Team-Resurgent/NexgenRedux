# cook model: what a model has, and a face take made into an animation of its shapes.
# cmake -DCOOK=cook -DMODEL=face.glb -DOUT=folder -P CheckCookModel.cmake
file(REMOVE_RECURSE "${OUT}")
file(MAKE_DIRECTORY "${OUT}")

function(info file)
  execute_process(COMMAND "${COOK}" model info "${file}" --json OUTPUT_VARIABLE out RESULT_VARIABLE code)
  if(NOT code EQUAL 0)
    message(FATAL_ERROR "cook model info failed: ${out}")
  endif()
  foreach(w IN LISTS ARGN)
    if(NOT out MATCHES "${w}")
      message(FATAL_ERROR "cook model info said ${out}, not ${w}")
    endif()
  endforeach()
endfunction()

info("${MODEL}" "\"shapes\":.\"browDown_L\"" "\"jawOpen\"" "\"mouthSmile_L\"" "\"lit\":\"eye\"")

# Live Link Face's columns: its timecode, two of her shapes, and a head turn, which no shape is.
file(WRITE "${OUT}/talk.csv" "Timecode,BlendShapeCount,JawOpen,MouthSmileLeft,HeadYaw\n"
  "10:00:00:00.000,3,0.0,0.0,0.1\n10:00:00:30.000,3,1.0,0.5,0.2\n10:00:01:00.000,3,0.0,1.0,0.3\n")
execute_process(COMMAND "${COOK}" model face "${MODEL}" "${OUT}/talk.csv" --fps 60 --out "${OUT}/face.glb"
                OUTPUT_VARIABLE out ERROR_VARIABLE error RESULT_VARIABLE code)
if(NOT code EQUAL 0)
  message(FATAL_ERROR "cook model face failed: ${error}")
endif()
if(NOT out MATCHES "HeadYaw")
  message(FATAL_ERROR "cook model face didn't say HeadYaw moved nothing: ${out}")
endif()
info("${OUT}/face.glb" "\"name\":\"talk\",\"seconds\":1.00,\"shapes\":true")

# Again: the take replaces itself, not a second of the same name.
execute_process(COMMAND "${COOK}" model face "${OUT}/face.glb" "${OUT}/talk.csv" RESULT_VARIABLE code OUTPUT_QUIET)
execute_process(COMMAND "${COOK}" model info "${OUT}/face.glb" --json OUTPUT_VARIABLE out)
string(REGEX MATCHALL "\"name\":\"talk\"" takes "${out}")
list(LENGTH takes count)
if(NOT code EQUAL 0 OR NOT count EQUAL 1)
  message(FATAL_ERROR "a take added twice made ${count} of it")
endif()

# Not a take: refused.
file(WRITE "${OUT}/nothing.csv" "Timecode,Nothing\n10:00:00:00.000,1\n")
execute_process(COMMAND "${COOK}" model face "${MODEL}" "${OUT}/nothing.csv" --out "${OUT}/no.glb" RESULT_VARIABLE code OUTPUT_QUIET ERROR_QUIET)
if(code EQUAL 0)
  message(FATAL_ERROR "cook model face took a take that moves none of her shapes")
endif()
message(STATUS "cook model: as it says")
