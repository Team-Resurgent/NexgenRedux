# Engine code: no exceptions, no RTTI, warnings are errors.
function(nx_options target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /wd4324 /permissive- /GR- /utf-8)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX _HAS_EXCEPTIONS=0)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror $<$<CXX_COMPILER_ID:GNU>:-Wno-format-truncation> -fno-exceptions $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-fno-rtti>)
  endif()
  if(XBOXOG)
    # The SDK's own headers change the packing and leave it changed for a moment.
    target_compile_options(${target} PRIVATE -Wno-pragma-pack)
  endif()
endfunction()

# Copies a media folder next to the executable on desktop. Consoles package it with the title.
function(nx_media target folder)
  if(NOT XBOXOG)
    get_target_property(_bundle ${target} MACOSX_BUNDLE)
    if(APPLE AND _bundle)
      set(_media "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Resources/media")
    else()
      set(_media "$<TARGET_FILE_DIR:${target}>/media")
    endif()
    # Every build, as scripts change without anything being compiled.
    add_custom_target(${target}_media COMMAND ${CMAKE_COMMAND} -E copy_directory "${folder}" "${_media}" VERBATIM)
    add_dependencies(${target} ${target}_media)
  endif()
endfunction()

# For third-party code compiled as part of one of our libraries.
function(nx_no_warnings file)
  if(MSVC)
    set_source_files_properties(${file} PROPERTIES COMPILE_OPTIONS "/W0;/wd4146;/wd4701;/wd4703")
  else()
    set_source_files_properties(${file} PROPERTIES COMPILE_OPTIONS "-w")
  endif()
endfunction()

# Makes an app package: its manifest, pictures and media, under the paths they will have in it.
function(nx_uwp_package target)
  set(_files ${CMAKE_CURRENT_SOURCE_DIR}/platform/uwp/Package.appxmanifest)
  # Each picture at the scales there are of it; the taskbar's and the Start list's icon also at the exact sizes they are
  # shown at, without the tile behind it (unplated), from the same frames as the desktop's nexgen.ico.
  file(GLOB _images CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/platform/uwp/images/*.png)
  foreach(_image IN LISTS _images)
    list(APPEND _files ${_image})
    set_source_files_properties(${_image} PROPERTIES VS_DEPLOYMENT_CONTENT 1 VS_DEPLOYMENT_LOCATION images)
  endforeach()
  file(GLOB_RECURSE _media CONFIGURE_DEPENDS RELATIVE ${NX_MEDIA} ${NX_MEDIA}/*)
  foreach(_file IN LISTS _media)
    get_filename_component(_folder ${_file} DIRECTORY)
    # A file at the top of the media has no folder, and "media/" with nothing after it is a path MakeAppx won't have.
    set(_to media)
    if(_folder)
      set(_to media/${_folder})
    endif()
    set_source_files_properties(${NX_MEDIA}/${_file} PROPERTIES VS_DEPLOYMENT_CONTENT 1 VS_DEPLOYMENT_LOCATION ${_to})
    list(APPEND _files ${NX_MEDIA}/${_file})
  endforeach()
  target_sources(${target} PRIVATE ${_files})
  set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE ON VS_GLOBAL_AppxPackageSigningEnabled false)
  # The system starts the app and calls this; see platform_uwp.cpp.
  target_compile_definitions(${target} PRIVATE main=nxAppMain)
endfunction()
