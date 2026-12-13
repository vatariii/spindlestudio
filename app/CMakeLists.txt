# SPDX-License-Identifier: GPL-2.0-or-later
#
# Spindle Studio frontend. Added to the upstream OBS build by
# cmake/spindle-inject.cmake (deferred add_subdirectory), so it links the
# exact libobs / Qt / properties-view built from the pinned upstream tag.

cmake_minimum_required(VERSION 3.28...3.30)

set(SPINDLE_STUDIO_VERSION_MAJOR 0)
set(SPINDLE_STUDIO_VERSION_MINOR 1)
set(SPINDLE_STUDIO_VERSION_PATCH 0)
set(SPINDLE_STUDIO_VERSION
    "${SPINDLE_STUDIO_VERSION_MAJOR}.${SPINDLE_STUDIO_VERSION_MINOR}.${SPINDLE_STUDIO_VERSION_PATCH}"
)
set(SPINDLE_STUDIO_STAGE "Stage 1 foundation")

find_package(Qt6 REQUIRED Core Gui Widgets Svg)

if(NOT TARGET OBS::properties-view)
  add_subdirectory("${CMAKE_SOURCE_DIR}/shared/properties-view" "${CMAKE_BINARY_DIR}/shared/properties-view")
endif()

execute_process(
  COMMAND git rev-parse --short HEAD
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  OUTPUT_VARIABLE SPINDLE_STUDIO_GIT_HASH
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
)
if(NOT SPINDLE_STUDIO_GIT_HASH)
  set(SPINDLE_STUDIO_GIT_HASH "unknown")
endif()

execute_process(
  COMMAND git rev-parse HEAD
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
  OUTPUT_VARIABLE SPINDLE_UPSTREAM_COMMIT
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
)

configure_file(src/BuildInfo.hpp.in "${CMAKE_CURRENT_BINARY_DIR}/generated/BuildInfo.hpp" @ONLY)

set(SPINDLE_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/resources/spindle-studio.ico")
configure_file(cmake/spindle-studio.rc.in "${CMAKE_CURRENT_BINARY_DIR}/generated/spindle-studio.rc" @ONLY)

file(GLOB_RECURSE spindle_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
     "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
)

add_executable(spindle-studio WIN32)
add_executable(Spindle::studio ALIAS spindle-studio)

target_sources(
  spindle-studio
  PRIVATE
    ${spindle_sources}
    resources/spindle.qrc
    cmake/spindle-studio.manifest
    "${CMAKE_CURRENT_BINARY_DIR}/generated/spindle-studio.rc"
)

target_include_directories(
  spindle-studio
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_BINARY_DIR}/generated"
)

target_link_libraries(
  spindle-studio
  PRIVATE OBS::libobs OBS::frontend-api OBS::properties-view Qt::Core Qt::Gui Qt::Widgets Qt::Svg dwmapi version advapi32
)

target_compile_definitions(
  spindle-studio
  PRIVATE
    SPINDLE_DL_D3D11="$<TARGET_FILE_NAME:OBS::libobs-d3d11>"
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

set_target_properties(
  spindle-studio
  PROPERTIES AUTOMOC ON AUTOUIC OFF AUTORCC ON CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
)

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/src" PREFIX "Source Files" FILES ${spindle_sources})

# Stage into the same rundir/bin/64bit as upstream obs64.exe so libobs finds
# ../../data and ../../core relative to the working directory.
set_target_properties_obs(spindle-studio PROPERTIES FOLDER "spindle-studio" OUTPUT_NAME spindle-studio)
