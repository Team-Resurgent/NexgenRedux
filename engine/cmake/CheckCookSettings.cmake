# cook.json: some files left out, made smaller, kept as they are, or their sounds made otherwise; and everything done
# again when it changes. cmake -DCOOK=cook -DPICTURE=bricks.png -DOUT=folder -P CheckCookSettings.cmake
file(REMOVE_RECURSE "${OUT}")
set(media "${OUT}/media")
set(made "${OUT}/made")
file(MAKE_DIRECTORY "${media}/notes" "${media}/ui" "${media}/small" "${media}/music")
file(WRITE "${media}/notes/todo.txt" "left out")
file(WRITE "${media}/readme.txt" "copied")
configure_file("${PICTURE}" "${media}/a.png" COPYONLY)
configure_file("${PICTURE}" "${media}/ui/b.png" COPYONLY)
configure_file("${PICTURE}" "${media}/small/c.png" COPYONLY)
# A height map, by its name: kept a PNG, its heights not made blocky.
configure_file("${PICTURE}" "${media}/ground-height.png" COPYONLY)
execute_process(COMMAND "${COOK}" sound --preset coin "${media}/music/kept.wav" RESULT_VARIABLE code OUTPUT_QUIET)
execute_process(COMMAND "${COOK}" sound --preset coin "${media}/made.wav" RESULT_VARIABLE code2 OUTPUT_QUIET)
if(NOT code EQUAL 0 OR NOT code2 EQUAL 0)
  message(FATAL_ERROR "cook sound failed")
endif()
file(WRITE "${media}/cook.json" [[
{ "files": [
  { "match": "notes/**", "skip": true },
  { "match": "ui/*.png", "compress": false },
  { "match": "small/**", "size": 16 },
  { "match": "*.wav", "sounds": "adpcm" },
  { "match": "music/**", "sounds": "keep" }
] }
]])

function(cook_it want)
  execute_process(COMMAND "${COOK}" --json "${media}" "${made}" OUTPUT_VARIABLE out RESULT_VARIABLE code)
  if(NOT code EQUAL 0)
    message(FATAL_ERROR "cook failed: ${out}")
  endif()
  if(NOT out MATCHES "${want}")
    message(FATAL_ERROR "cook said ${out}, not ${want}")
  endif()
endfunction()

function(same a b should)
  file(SHA256 "${a}" ha)
  file(SHA256 "${b}" hb)
  if(should AND NOT ha STREQUAL hb)
    message(FATAL_ERROR "${b} isn't as ${a} was")
  elseif(NOT should AND ha STREQUAL hb)
    message(FATAL_ERROR "${b} is as ${a} was")
  endif()
endfunction()

cook_it("\"unchanged\":0")
foreach(gone "notes/todo.txt" "cook.json")
  if(EXISTS "${made}/${gone}")
    message(FATAL_ERROR "${gone} was made")
  endif()
endforeach()
same("${media}/readme.txt" "${made}/readme.txt" TRUE)
same("${media}/ui/b.png" "${made}/ui/b.png" TRUE)
same("${media}/a.png" "${made}/a.png" FALSE)
same("${media}/music/kept.wav" "${made}/music/kept.wav" TRUE)
same("${media}/made.wav" "${made}/made.wav" FALSE)
# Made 16 pixels a side, too small to compress: a PNG.
file(READ "${made}/small/c.png" head LIMIT 24 HEX)
string(SUBSTRING "${head}" 32 16 size)
if(NOT head MATCHES "^89504e47" OR NOT size STREQUAL "0000001000000010")
  message(FATAL_ERROR "small/c.png isn't a 16 by 16 PNG: ${head}")
endif()
file(READ "${made}/ground-height.png" head LIMIT 4 HEX)
if(NOT head STREQUAL "89504e47")
  message(FATAL_ERROR "ground-height.png was compressed: ${head}")
endif()

# The same again: nothing to do. Changed: everything again.
cook_it("\"unchanged\":7")
file(APPEND "${media}/cook.json" " ")
cook_it("\"unchanged\":0")

# Wrongly said: refused.
foreach(bad [[{ "files": [ { "skip": true } ] }]] [[{ "files": [ { "match": "*", "size": 9000 } ] }]]
            [[{ "files": [ { "match": "*", "sounds": "mp3" } ] }]] [[{ "files": [ { "match": "*", "colour": 1 } ] }]] "{ nope")
  file(WRITE "${media}/cook.json" "${bad}")
  execute_process(COMMAND "${COOK}" "${media}" "${made}" RESULT_VARIABLE code OUTPUT_QUIET ERROR_QUIET)
  if(code EQUAL 0)
    message(FATAL_ERROR "cook took ${bad}")
  endif()
endforeach()
message(STATUS "cook.json: as it says")
