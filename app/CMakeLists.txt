# SPDX-License-Identifier: GPL-2.0-or-later
#
# Spindle Studio frontend. Added to the upstream OBS build by
# cmake/spindle-inject.cmake (deferred add_subdirectory), so it links the
# exact libobs / Qt / properties-view built from the pinned upstream tag.

cmake_minimum_required(VERSION 3.28...3.30)

set(SPINDLE_STUDIO_VERSION_MAJOR 0)
set(SPINDLE_STUDIO_VERSION_MINOR 4)
set(SPINDLE_STUDIO_VERSION_PATCH 0)
set(SPINDLE_STUDIO_VERSION
    "${SPINDLE_STUDIO_VERSION_MAJOR}.${SPINDLE_STUDIO_VERSION_MINOR}.${SPINDLE_STUDIO_VERSION_PATCH}"
)
# One place for the version and stage: BuildInfo.hpp, the .rc version
# resource and the application manifest are all generated from these.
set(SPINDLE_STUDIO_STAGE "Stage 4 release candidate")

find_package(Qt6 REQUIRED Core Gui Widgets Svg Network)
# The Assets workspace probes local media and makes thumbnails with FFmpeg.
find_package(FFmpeg REQUIRED COMPONENTS avcodec avformat avutil swscale)

if(NOT TARGET OBS::properties-view)
  add_subdirectory("${CMAKE_SOURCE_DIR}/shared/properties-view" "${CMAKE_BINARY_DIR}/shared/properties-view")
endif()

# The commit is stamped at every build (GitStamp.hpp), not at configure time:
# a configure-time hash went stale after later commits (QAL-7).
set(SPINDLE_GIT_STAMP "${CMAKE_CURRENT_BINARY_DIR}/generated/GitStamp.hpp")
execute_process(
  COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}" "-DOUT=${SPINDLE_GIT_STAMP}" -P
          "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GitStamp.cmake"
)
add_custom_target(
  spindle-git-stamp
  COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}" "-DOUT=${SPINDLE_GIT_STAMP}" -P
          "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GitStamp.cmake"
  BYPRODUCTS "${SPINDLE_GIT_STAMP}"
  COMMENT "Stamping the git commit"
  VERBATIM
)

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
configure_file(cmake/spindle-studio.manifest.in "${CMAKE_CURRENT_BINARY_DIR}/generated/spindle-studio.manifest" @ONLY)

file(GLOB_RECURSE spindle_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
     "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
)

add_executable(spindle-studio WIN32)
add_executable(Spindle::studio ALIAS spindle-studio)
add_dependencies(spindle-studio spindle-git-stamp)

target_sources(
  spindle-studio
  PRIVATE
    ${spindle_sources}
    resources/spindle.qrc
    "${CMAKE_CURRENT_BINARY_DIR}/generated/spindle-studio.manifest"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/spindle-studio.rc"
)

target_include_directories(
  spindle-studio
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_BINARY_DIR}/generated"
)

target_link_libraries(
  spindle-studio
  PRIVATE OBS::libobs OBS::frontend-api OBS::properties-view Qt::Core Qt::Gui Qt::Widgets Qt::Svg Qt::Network FFmpeg::avcodec
          FFmpeg::avformat FFmpeg::avutil FFmpeg::swscale dwmapi version advapi32 credui pdh iphlpapi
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

# Runtime layout. libobs 33 loads plugins from a list compiled into libobs:
# every module the upstream configure enabled (OBS_MODULES_ENABLED). It loads
# them in order and stops at the first one missing from disk, so the rundir
# must contain all of them, even though ObsEngine initialises only its
# allowlist (kAllowedModules, kWinCaptureModule) and skips the rest as "not on
# safe list". Linking does not make the build produce plugins, helper programs
# or the renderer, and upstream copies the third-party runtime libraries (Qt
# and its plugins, FFmpeg, x264, curl, ...) only for its own obs-studio
# target. Do the same for spindle-studio, so building only this target from a
# fresh clone gives a working rundir.
get_property(spindle_obs_modules GLOBAL PROPERTY OBS_MODULES_ENABLED)
get_property(spindle_obs_executables GLOBAL PROPERTY _OBS_EXECUTABLES)
list(REMOVE_ITEM spindle_obs_executables spindle-studio)
add_dependencies(spindle-studio ${spindle_obs_modules} ${spindle_obs_executables})
foreach(module IN ITEMS libobs-d3d11 libobs-winrt)
  if(TARGET ${module})
    add_dependencies(spindle-studio ${module})
  endif()
endforeach()

# _bundle_dependencies() is internal to the pinned OBS Studio tag
# (cmake/windows/helpers.cmake, used there for obs-studio): check it whenever
# the submodule moves.
if(NOT COMMAND _bundle_dependencies)
  message(
    FATAL_ERROR
    "spindle-studio: upstream _bundle_dependencies() not found. "
    "Check cmake/windows/helpers.cmake in the pinned OBS Studio tag."
  )
endif()
_bundle_dependencies(spindle-studio)

# HTTPS (Twitch sign-in and API) goes through Qt Network, which needs a TLS
# backend plugin. Upstream bundles only the Qt plugins obs-studio uses, and
# that list has no tls folder, so copy the Windows Schannel backend here.
if(TARGET Qt6::QSchannelBackendPlugin)
  add_custom_command(
    TARGET spindle-studio
    POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_EXECUTABLE_DESTINATION}/tls"
    COMMAND
      "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:Qt6::QSchannelBackendPlugin>"
      "${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_EXECUTABLE_DESTINATION}/tls/"
    COMMENT "Copy the Qt Schannel TLS backend"
    VERBATIM
  )
else()
  message(WARNING "spindle-studio: Qt6::QSchannelBackendPlugin not found; HTTPS will not work at runtime.")
endif()
