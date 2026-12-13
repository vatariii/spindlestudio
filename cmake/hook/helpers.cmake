# SPDX-License-Identifier: GPL-2.0-or-later
#
# Shim loaded by the upstream top-level `include(helpers)` while the Spindle
# injection hook is armed (see ../spindle-inject.cmake). It removes itself
# from the module path, loads the real upstream helpers, and wraps
# message_configuration() to add the Spindle Studio frontend at the end of
# the upstream configuration.

list(REMOVE_ITEM CMAKE_MODULE_PATH "${SPINDLE_STUDIO_HOOK_DIR}")
include(helpers)

if(COMMAND message_configuration AND NOT COMMAND _spindle_studio_upstream_message_configuration)
  # Keep a handle on the upstream implementation under a private name.
  macro(_spindle_studio_upstream_message_configuration)
    _message_configuration()
  endmacro()

  function(message_configuration)
    if(TARGET OBS::libobs AND TARGET obs-studio)
      message(STATUS "Spindle Studio: adding frontend from ${SPINDLE_STUDIO_APP_DIR}")
      add_subdirectory("${SPINDLE_STUDIO_APP_DIR}" "${CMAKE_BINARY_DIR}/spindle-studio")
    else()
      message(STATUS "Spindle Studio: upstream frontend targets unavailable in this configuration; skipping")
    endif()
    _spindle_studio_upstream_message_configuration()
  endfunction()
endif()
