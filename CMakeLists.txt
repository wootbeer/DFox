cmake_minimum_required(VERSION 3.16)
project(DFox C)

# ---------------------------------------------------------------- SDL3
# Uses an installed SDL3 if found, else builds SDL3 from source.
# Offline: -DDFOX_SDL3_SOURCE=/path/to/SDL (a checkout of libsdl-org/SDL).
set(DFOX_SDL3_SOURCE "" CACHE PATH "Local SDL3 source tree (optional)")
# Android loads SDL3 as its own libSDL3.so (SDLActivity), elsewhere it is
# linked in statically.
if(ANDROID)
  set(DFOX_SDL_SHARED ON)
  set(DFOX_SDL_STATIC OFF)
else()
  set(DFOX_SDL_SHARED OFF)
  set(DFOX_SDL_STATIC ON)
endif()
if(DFOX_SDL3_SOURCE)
  set(SDL_SHARED ${DFOX_SDL_SHARED} CACHE BOOL "" FORCE)
  set(SDL_STATIC ${DFOX_SDL_STATIC} CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  add_subdirectory(${DFOX_SDL3_SOURCE} SDL3 EXCLUDE_FROM_ALL)
else()
  find_package(SDL3 CONFIG QUIET)
  if(NOT SDL3_FOUND)
    include(FetchContent)
    set(SDL_SHARED ${DFOX_SDL_SHARED} CACHE BOOL "" FORCE)
    set(SDL_STATIC ${DFOX_SDL_STATIC} CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3
      GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
      GIT_TAG release-3.2.24
      GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(SDL3)
  endif()
endif()
if(ANDROID)
  # The engine draws with OpenGL ES 1 (it came from the Descent-Android port).
  add_library(DFOX_GL INTERFACE)
  target_link_libraries(DFOX_GL INTERFACE GLESv1_CM)
  add_library(OpenGL::GL ALIAS DFOX_GL)
else()
  find_package(OpenGL REQUIRED)
endif()

# ---------------------------------------------------------------- engine
# engine/ is the original Descent 1 source as made portable by the
# Descent-Android port (assembly replaced with C, DOS layers stubbed,
# OpenGL ES renderer). The PC platform layer lives in platform/sdl3.
set(ENGINE ${CMAKE_SOURCE_DIR}/engine)
add_compile_definitions(OGLES NASM NETWORK DFOX_SDL3)
# Build id for About DFox: the git commit, if this is a git checkout.
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  OUTPUT_VARIABLE DFOX_GIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(DFOX_GIT)
  set_source_files_properties(${CMAKE_SOURCE_DIR}/platform/sdl3/about.c PROPERTIES
    COMPILE_DEFINITIONS "DFOX_VERSION=\"${DFOX_GIT}\"")
endif()
include_directories(${CMAKE_SOURCE_DIR}/platform/sdl3/include ${ENGINE}/lib)

if(MSVC)
  add_compile_options(/W0 /wd4996)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
  # 1990s C: shared globals in headers, implicit declarations, loose casts.
  add_compile_options(-fcommon -fno-strict-aliasing -w
    -Wno-implicit-function-declaration -Wno-int-conversion
    -Wno-incompatible-pointer-types -Wno-implicit-int)
endif()
# Every engine library needs the SDL3 / GL headers (via the GLES shim).
link_libraries(SDL3::SDL3 OpenGL::GL)

foreach(dir 2d 3d cfile fix iff io main mem misc texmap ui vecmat)
  add_subdirectory(${ENGINE}/${dir} engine/${dir})
endforeach()

# ---------------------------------------------------------------- game
file(GLOB PLATFORM_SOURCES ${CMAKE_SOURCE_DIR}/platform/sdl3/*.c)
if(ANDROID)
  # SDLActivity loads libmain.so and calls its SDL_main.
  add_library(dfox SHARED ${PLATFORM_SOURCES})
  set_target_properties(dfox PROPERTIES OUTPUT_NAME main)
  target_link_libraries(dfox PRIVATE log android EGL)
else()
  add_executable(dfox ${PLATFORM_SOURCES})
endif()
set(ENGINE_LIBS main 3d 3d-ogles 2d 2d-ogles texmap texmap-ogles cfile fix iff io mem misc ui vecmat)
if(NOT MSVC)
  # the engine libraries reference each other in every direction
  target_link_libraries(dfox PRIVATE -Wl,--start-group ${ENGINE_LIBS} -Wl,--end-group)
else()
  target_link_libraries(dfox PRIVATE ${ENGINE_LIBS})
endif()
target_link_libraries(dfox PRIVATE SDL3::SDL3 OpenGL::GL)
if(UNIX)
  target_link_libraries(dfox PRIVATE m)
endif()
if(WIN32)
  target_link_libraries(dfox PRIVATE winmm)   # MIDI music via MCI
  # A game, not a console program: output goes to dfox.log instead.
  set_target_properties(dfox PROPERTIES WIN32_EXECUTABLE TRUE)
  # Descent keeps big arrays on the stack; Windows' default stack is 1 MB
  # (Linux gives 8 MB), so ask for 16 MB.
  if(MINGW)
    target_link_options(dfox PRIVATE -Wl,--stack,16777216)
  elseif(MSVC)
    target_link_options(dfox PRIVATE /STACK:16777216)
  endif()
endif()
