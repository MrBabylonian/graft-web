# Loads Emscripten's own toolchain file from either layout EMSDK can
# point at: the SDK checkout (upstream/emscripten) or a distribution
# package, where EMSDK is the Emscripten directory itself.
foreach(emscripten_root IN ITEMS "$ENV{EMSDK}/upstream/emscripten" "$ENV{EMSDK}")
  set(emscripten_toolchain "${emscripten_root}/cmake/Modules/Platform/Emscripten.cmake")
  if(EXISTS "${emscripten_toolchain}")
    include("${emscripten_toolchain}")
    return()
  endif()
endforeach()
message(FATAL_ERROR "No Emscripten toolchain under EMSDK='$ENV{EMSDK}'")
