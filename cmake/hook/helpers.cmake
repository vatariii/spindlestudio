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
      # Each win-capture helper builds its 32-bit twin in a POST_BUILD step
      # (`cmake --build build_x86 -t <helper>`). In a parallel build two of
      # those steps can run at once, and both build build_x86's ZERO_CHECK
      # project, so one fails on its locked .tlog file. Ordering the three
      # 64-bit helpers makes their POST_BUILD steps run one after another.
      if(TARGET graphics-hook AND TARGET inject-helper AND TARGET get-graphics-offsets)
        add_dependencies(inject-helper graphics-hook)
        add_dependencies(get-graphics-offsets inject-helper)
      endif()
    else()
      message(STATUS "Spindle Studio: upstream frontend targets unavailable in this configuration; skipping")
    endif()
    _spindle_studio_upstream_message_configuration()
  endfunction()
endif()
