# LCARS console simulator: LVGL 8.4.0 + SDL2, 1024x600.
# Builds the SAME ../components/lcars_ui sources the ESP32-P4 firmware uses.
#
# LVGL source, first match wins:
#   1. -DLVGL_DIR=<path>                       (any LVGL 8.4 checkout)
#   2. ../managed_components/lvgl__lvgl        (the firmware's own copy, after an idf.py build)
#   3. FetchContent of lvgl v8.4.0 from GitHub
cmake_minimum_required(VERSION 3.16)
project(lcars_sim C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(FW_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(UI_DIR ${FW_DIR}/components/lcars_ui)

# ---------------- LVGL ----------------
set(LVGL_DIR "" CACHE PATH "LVGL 8.4 source tree (optional)")
if(NOT LVGL_DIR)
  if(EXISTS ${FW_DIR}/managed_components/lvgl__lvgl/lvgl.h)
    set(LVGL_DIR ${FW_DIR}/managed_components/lvgl__lvgl)
  else()
    include(FetchContent)
    FetchContent_Declare(lvgl
      GIT_REPOSITORY https://github.com/lvgl/lvgl.git
      GIT_TAG v8.4.0
      GIT_SHALLOW TRUE)
    FetchContent_GetProperties(lvgl)
    if(NOT lvgl_POPULATED)
      FetchContent_Populate(lvgl)
    endif()
    set(LVGL_DIR ${lvgl_SOURCE_DIR})
  endif()
endif()
message(STATUS "LVGL source: ${LVGL_DIR}")

file(GLOB_RECURSE LVGL_SOURCES ${LVGL_DIR}/src/*.c)
add_library(lvgl STATIC ${LVGL_SOURCES})
target_include_directories(lvgl PUBLIC ${LVGL_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE LV_LVGL_H_INCLUDE_SIMPLE)
if(MSVC)
  target_compile_options(lvgl PRIVATE /w)
endif()

# ---------------- SDL2 ----------------
find_package(SDL2 CONFIG QUIET)
if(NOT SDL2_FOUND)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
  add_library(SDL2::SDL2 ALIAS PkgConfig::SDL2)
endif()

# ---------------- simulator ----------------
file(GLOB UI_FONTS ${UI_DIR}/fonts/*.c)
add_executable(lcars_sim
  main.c
  hal_sim.c
  ha_sim.c
  ${UI_DIR}/lcars_ui.c
  ${UI_DIR}/lcars_ha_model.c
  ${UI_FONTS})
target_include_directories(lcars_sim PRIVATE ${UI_DIR}/include)
target_link_libraries(lcars_sim PRIVATE lvgl SDL2::SDL2)
if(NOT MSVC)
  target_link_libraries(lcars_sim PRIVATE m)
  target_compile_options(lcars_sim PRIVATE -Wall -Wextra -Wno-unused-parameter)
else()
  target_compile_definitions(lcars_sim PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
endif()

# Put SDL2.dll next to the exe on Windows so it runs from Explorer.
if(WIN32)
  get_target_property(_sdl_type SDL2::SDL2 TYPE)
  if(_sdl_type STREQUAL "SHARED_LIBRARY")
    add_custom_command(TARGET lcars_sim POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL2::SDL2> $<TARGET_FILE_DIR:lcars_sim>)
  endif()
endif()
