# SPDX-License-Identifier: GPL-2.0-or-later
#
# Writes GitStamp.hpp with the commit the binary is built from. Run at every
# build (not only at configure time), so evidence never carries a stale
# commit; the file is rewritten only when the stamp changes.
#
#   cmake -DSOURCE_DIR=<repo> -DOUT=<GitStamp.hpp> -P GitStamp.cmake

execute_process(
  COMMAND git --no-optional-locks rev-parse HEAD
  WORKING_DIRECTORY "${SOURCE_DIR}"
  OUTPUT_VARIABLE commit
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
)
# New files not yet added count as changes too (the source glob builds them).
# --no-optional-locks: the stamp never takes the index lock from the user's
# own git commands.
execute_process(
  COMMAND git --no-optional-locks status --porcelain --untracked-files=normal
  WORKING_DIRECTORY "${SOURCE_DIR}"
  OUTPUT_VARIABLE changes
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
)
if(NOT commit)
  set(commit "unknown")
  set(short "unknown")
else()
  string(SUBSTRING "${commit}" 0 7 short)
endif()
set(dirty "false")
if(changes)
  set(dirty "true")
  string(APPEND short "+dirty")
endif()

set(content "// Generated at build time by cmake/GitStamp.cmake - do not edit.
#pragma once

namespace spindle::build {
inline constexpr const char *kGitHash = \"${short}\";
inline constexpr const char *kGitCommit = \"${commit}\";
inline constexpr bool kGitDirty = ${dirty};
} // namespace spindle::build
")

if(EXISTS "${OUT}")
  file(READ "${OUT}" old)
endif()
if(NOT "${old}" STREQUAL "${content}")
  file(WRITE "${OUT}" "${content}")
endif()
