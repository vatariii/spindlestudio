# SPDX-License-Identifier: GPL-2.0-or-later
#
# Spindle QA GPU load (a test tool; not part of the app or its installer).
#   cmake -S tests/tools/gpuload -B build/qa-tools/gpuload
#   cmake --build build/qa-tools/gpuload --config Release
# scripts/run-qa-stage4.ps1 builds it when a step needs it.
cmake_minimum_required(VERSION 3.28)
project(spindle-qa-gpuload LANGUAGES CXX)

add_executable(spindle-qa-gpuload WIN32 gpuload.cpp)
set_target_properties(spindle-qa-gpuload PROPERTIES OUTPUT_NAME gpuload CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_compile_definitions(spindle-qa-gpuload PRIVATE UNICODE _UNICODE)
target_compile_options(spindle-qa-gpuload PRIVATE /W4 /utf-8)
target_link_libraries(spindle-qa-gpuload PRIVATE d3d11 d3dcompiler dxgi pdh winmm)
# A WIN32 program whose entry point is wmain.
target_link_options(spindle-qa-gpuload PRIVATE /ENTRY:wmainCRTStartup)
