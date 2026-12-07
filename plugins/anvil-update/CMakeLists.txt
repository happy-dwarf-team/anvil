# anvil-update: the standard plugin that checks and stages Anvil's own updates
# (ADR 0026 point 12). It links anvil_update, so it builds only inside the
# Anvil tree.
cmake_minimum_required(VERSION 3.25)
project(anvil_update_plugin LANGUAGES CXX)

if(NOT COMMAND anvil_add_plugin)
    find_package(AnvilPlugin REQUIRED)
endif()

anvil_add_plugin(anvil_update_plugin SOURCES src/plugin.cpp src/updater.cpp)
target_compile_definitions(anvil_update_plugin PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
# winhttp.dll is delay-loaded: the plugin loads it from System32 before the
# first request (src/plugin.cpp), only when a check runs.
target_link_libraries(anvil_update_plugin PRIVATE anvil_update delayimp)
target_link_options(anvil_update_plugin PRIVATE /DELAYLOAD:winhttp.dll)
