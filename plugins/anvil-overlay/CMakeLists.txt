# anvil-overlay: built through the AnvilPlugin package like any plugin
# repository; within the Anvil tree the package is already loaded. It also
# reads the core's private anvil.control header (src/control), so it builds
# only inside the Anvil tree.
cmake_minimum_required(VERSION 3.25)
project(anvil_overlay LANGUAGES CXX)

if(NOT COMMAND anvil_add_plugin)
    find_package(AnvilPlugin REQUIRED)
endif()

# Dear ImGui, pinned to the commit of a release tag and linked statically: only the core,
# the Win32 and the Direct3D 9 backends. No gamepad (XInput), no default IME
# or clipboard functions (the overlay brings its own, see src/ui.cpp).
include(FetchContent)
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG 1ddd7ee13d12cf2663ca175141e38398fab39711) # v1.93.1
FetchContent_MakeAvailable(imgui)
add_library(anvil_overlay_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx9.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp)
target_include_directories(anvil_overlay_imgui PUBLIC ${imgui_SOURCE_DIR})
target_compile_definitions(anvil_overlay_imgui PUBLIC
    IMGUI_DISABLE_OBSOLETE_FUNCTIONS
    IMGUI_DISABLE_WIN32_DEFAULT_CLIPBOARD_FUNCTIONS
    IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS
    IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS
    IMGUI_IMPL_WIN32_DISABLE_GAMEPAD)
set_target_properties(anvil_overlay_imgui PROPERTIES COMPILE_WARNING_AS_ERROR OFF POSITION_INDEPENDENT_CODE ON)
set(ANVIL_OVERLAY_IMGUI_LICENSE ${imgui_SOURCE_DIR}/LICENSE.txt CACHE INTERNAL "")

anvil_add_plugin(anvil_overlay SOURCES src/plugin.cpp src/ui.cpp src/notices.cpp src/control_client.cpp src/panels.cpp
    src/release.cpp src/updates.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/setting.cpp src/input.cpp src/plugins_model.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../../src/ui/plugins_view.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/ui/origin_view.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../../src/ui/setting_field.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/ui/plugins_host.cpp)
target_include_directories(anvil_overlay PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src/control)
# Anvil's release lines (design §15), in the build's plugin folder as in the
# package, so a game run or the Direct3D test from the build reads them too.
add_custom_command(TARGET anvil_overlay POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/whats-new.json
            $<TARGET_FILE_DIR:anvil_overlay>/whats-new.json
    VERBATIM)
# The Plugins tab: the view model and the drawing the Manager shares (ADR 0013,
# point 9), and which plugins come with Anvil.
if(DEFINED ANVIL_STANDARD_PLUGINS)
    list(JOIN ANVIL_STANDARD_PLUGINS ", " _anvil_standard_plugins)
    target_compile_definitions(anvil_overlay PRIVATE ANVIL_OVERLAY_STANDARD_PLUGINS="${_anvil_standard_plugins}")
endif()
# anvil_net: the opt-in release check it shares with the Manager. Its DLLs are
# delay-loaded, so the static imports stay KERNEL32 and USER32; winhttp.dll is
# loaded from System32 before the first call (src/ui.cpp).
target_link_libraries(anvil_overlay PRIVATE anvil_overlay_imgui anvil_i18n anvil_loader_files anvil_net anvil_ui_model anvil_versions delayimp)
target_link_options(anvil_overlay PRIVATE /DELAYLOAD:winhttp.dll /DELAYLOAD:shell32.dll /DELAYLOAD:ole32.dll)
target_sources(anvil_overlay PRIVATE ${ANVIL_CJK_FONTS_RC})
target_compile_definitions(anvil_overlay PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
