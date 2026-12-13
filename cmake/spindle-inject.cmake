# SPDX-License-Identifier: GPL-2.0-or-later
#
# Spindle Studio - CMake injection hook for the unmodified upstream OBS tree.
#
# Usage (see BUILD.md):
#   cmake -S upstream/obs-studio -B build/x64 \
#         -DCMAKE_PROJECT_INCLUDE=<repo>/cmake/spindle-inject.cmake
#
# CMake includes this file after every project() call. For the top-level
# "obs-studio" project it prepends cmake/hook to CMAKE_MODULE_PATH, so the
# upstream `include(helpers)` loads cmake/hook/helpers.cmake. That shim loads
# the real upstream helpers unchanged and wraps `message_configuration()`,
# which upstream calls once at the very end of its top-level CMakeLists.txt,
# after libobs, plugins and the OBS frontend (with frontend-api and
# shared/properties-view) exist. The wrapper adds the Spindle Studio frontend
# there and then prints the upstream summary as usual.
#
# (cmake_language(DEFER) cannot be used: CMake forbids add_subdirectory()
# during deferred execution.) Upstream source files are never edited;
# `git -C upstream/obs-studio status` stays clean.

get_property(_spindle_injected GLOBAL PROPERTY SPINDLE_STUDIO_INJECTED)
if(_spindle_injected)
  return()
endif()

if(NOT PROJECT_NAME STREQUAL "obs-studio" OR NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  return()
endif()

set_property(GLOBAL PROPERTY SPINDLE_STUDIO_INJECTED TRUE)

cmake_path(SET SPINDLE_STUDIO_APP_DIR NORMALIZE "${CMAKE_CURRENT_LIST_DIR}/../app")
cmake_path(SET SPINDLE_STUDIO_HOOK_DIR NORMALIZE "${CMAKE_CURRENT_LIST_DIR}/hook")
set(SPINDLE_STUDIO_APP_DIR "${SPINDLE_STUDIO_APP_DIR}" CACHE INTERNAL "Spindle Studio frontend source directory")

list(PREPEND CMAKE_MODULE_PATH "${SPINDLE_STUDIO_HOOK_DIR}")
message(STATUS "Spindle Studio: injection hook armed (${SPINDLE_STUDIO_HOOK_DIR})")
