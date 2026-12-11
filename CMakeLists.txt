cmake_minimum_required(VERSION 3.25)
# version.txt is the only place the version is written; release-please bumps it.
file(STRINGS version.txt ANVIL_VERSION_TEXT LIMIT_COUNT 1 REGEX "^[0-9]+\\.[0-9]+\\.[0-9]+$")
if(NOT ANVIL_VERSION_TEXT)
    message(FATAL_ERROR "version.txt must hold a MAJOR.MINOR.PATCH version")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS version.txt)
project(anvil VERSION ${ANVIL_VERSION_TEXT} LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Anvil targets 64-bit Windows only")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT: version.dll must not depend on a redistributable being installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC AND CMAKE_GENERATOR MATCHES "^Visual Studio")
    # Compile a target's sources on every core; the Visual Studio generator runs cl one file at a time
    # (Ninja, as CI uses it, runs one cl per source on its own).
    add_compile_options(/MP)
endif()

option(ANVIL_BUILD_TESTS "Build unit tests" ON)
option(ANVIL_BUILD_EXAMPLES "Build the example plugins" ON)
option(ANVIL_BUILD_BENCH "Build the microbenchmarks (anvil_bench, not a ctest)" ON)

# Every fetched dependency is pinned to a commit, not to a tag that can move:
# what it builds ends up in the attested version.dll. The comment after each
# GIT_TAG names the release; tools/deps-check.py (the monthly deps-check
# workflow) checks that the tag still points there and reports newer releases.
# FetchContent cannot fetch a commit shallowly, so there is no GIT_SHALLOW.
include(FetchContent)
FetchContent_Declare(tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
    GIT_TAG efd80e03356af65c7d4e61c56ffb326b34f8d0f4) # v3.5.1
# SafetyHook fetches Zydis by its tag; the first declaration of a name wins,
# so this one pins it (zycore is a submodule Zydis pins itself).
set(SAFETYHOOK_FETCH_ZYDIS ON CACHE BOOL "" FORCE)
FetchContent_Declare(Zydis
    GIT_REPOSITORY https://github.com/zyantific/zydis.git
    GIT_TAG a2278f1d254e492f6a6b39f6cb5d1f5d515659dc # v4.1.1
    EXCLUDE_FROM_ALL)
FetchContent_Declare(safetyhook
    GIT_REPOSITORY https://github.com/cursey/safetyhook.git
    GIT_TAG 19223663fb8a573253ffb2e82da87cc354bf5c16) # v0.7.0
FetchContent_MakeAvailable(tomlplusplus safetyhook)

# anvil_messages: the player's messages by code (why a plugin is skipped),
# their English words and the player's language (issue #158). anvil_i18n adds
# the catalogs and the lookup; only the overlay and the Manager link it, so
# version.dll carries no translations.
add_library(anvil_messages STATIC src/i18n/message.cpp)
target_include_directories(anvil_messages PUBLIC src)
target_compile_definitions(anvil_messages PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
# The translations are data, src/i18n/translations/<code>.toml (catalog_file.hpp):
# anvil_i18n_gen, a build tool, turns each into a table compiled into
# anvil_i18n, so the binaries read no file to speak the player's language.
add_library(anvil_i18n_files STATIC src/i18n/catalog_file.cpp)
target_include_directories(anvil_i18n_files PUBLIC src)
target_link_libraries(anvil_i18n_files PUBLIC tomlplusplus::tomlplusplus)
add_executable(anvil_i18n_gen src/i18n/catalog_gen.cpp)
target_link_libraries(anvil_i18n_gen PRIVATE anvil_i18n_files)
set(ANVIL_I18N_TABLES)
foreach(entry fr:kFrench de:kGerman es:kSpanish zh-Hans:kSimplifiedChinese zh-Hant:kTraditionalChinese
        ja:kJapanese ko:kKorean pl:kPolish)
    string(REPLACE ":" ";" pair ${entry})
    list(GET pair 0 code)
    list(GET pair 1 symbol)
    set(in ${CMAKE_CURRENT_SOURCE_DIR}/src/i18n/translations/${code}.toml)
    set(out ${CMAKE_CURRENT_BINARY_DIR}/i18n/$<CONFIG>/catalog_${code}.cpp)
    add_custom_command(OUTPUT ${out}
        COMMAND anvil_i18n_gen ${in} ${out} ${symbol}
        DEPENDS anvil_i18n_gen ${in}
        COMMENT "Translations: ${code}.toml"
        VERBATIM)
    list(APPEND ANVIL_I18N_TABLES ${out})
endforeach()
add_library(anvil_i18n STATIC src/i18n/translate.cpp src/i18n/cjk_font.cpp ${ANVIL_I18N_TABLES})
# The CJK fonts are resources of each binary that draws text (cjk_font.hpp):
# target_sources(<target> PRIVATE ${ANVIL_CJK_FONTS_RC}).
set(ANVIL_CJK_FONTS_RC ${CMAKE_CURRENT_SOURCE_DIR}/src/i18n/fonts/fonts.rc CACHE INTERNAL "")
target_link_libraries(anvil_i18n PUBLIC anvil_messages)
if(MSVC)
    target_compile_options(anvil_messages PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
    target_compile_options(anvil_i18n PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
    target_compile_options(anvil_i18n_files PRIVATE /W4 /utf-8 /permissive- /EHsc)
    target_compile_options(anvil_i18n_gen PRIVATE /W4 /utf-8 /permissive- /EHsc)
endif()

# anvil_semver: SemVer versions and ranges, part of anvil_core and on its own
# for anvil_net.
add_library(anvil_semver STATIC src/core/semver.cpp)
target_include_directories(anvil_semver PUBLIC src)
if(MSVC)
    target_compile_options(anvil_semver PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()

# anvil_loader_files: the version resource of a DLL, and the version.dll files
# that Anvil and EU4 Harmony keep in one game folder (design §2). Part of
# anvil_core, and on its own for anvil-overlay and anvil_update.
add_library(anvil_loader_files STATIC src/core/version_resource.cpp src/core/loader_files.cpp)
target_include_directories(anvil_loader_files PUBLIC src)
target_compile_definitions(anvil_loader_files PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_link_libraries(anvil_loader_files PUBLIC anvil_versions)
if(MSVC)
    target_compile_options(anvil_loader_files PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()

# anvil_ui_model: the view model of the Plugins tab that the Manager and
# anvil-overlay share (ADR 0013, point 9): what loads, what waits, search,
# filters, dependency chains and resets, and the one builder of its snapshot
# from what an app knows of a plugin (plugin_facts.hpp), and "What's new"
# after an update (whats_new.hpp). No ImGui, no files.
add_library(anvil_ui_model STATIC src/ui/plugin_model.cpp src/ui/plugin_facts.cpp src/ui/list_origin.cpp
    src/ui/team_list.cpp src/ui/whats_new.cpp)
target_include_directories(anvil_ui_model PUBLIC src include)
# What the team's list says of a plugin, as the model's facts (list_origin.hpp);
# the builder words a profile's reason and a plan's verdict in the player's language.
target_link_libraries(anvil_ui_model PUBLIC anvil_trusted anvil_semver anvil_i18n)
if(MSVC)
    target_compile_options(anvil_ui_model PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()

# anvil_net: the opt-in release check the Manager and anvil-overlay share
# (design §15, ADR 0005): one HTTPS GET with WinHTTP, the GitHub release it
# answers, the version comparison and the Manager's answer to its question.
# Only the overlay and the Manager link it; the overlay delay-loads winhttp.dll.
add_library(anvil_net STATIC src/net/https.cpp src/net/release_check.cpp)
target_include_directories(anvil_net PUBLIC src)
target_link_libraries(anvil_net PUBLIC anvil_i18n anvil_semver winhttp shell32 ole32)
target_compile_definitions(anvil_net PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    target_compile_options(anvil_net PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()

# anvil_versions: the versioned install (ADR 0026): current.toml, manifest.txt
# and the loader's choice. Windows and the C++ library only, so the loader
# (version.dll) links it without the rest of the core.
add_library(anvil_versions STATIC src/core/versions.cpp)
target_include_directories(anvil_versions PUBLIC src)
target_link_libraries(anvil_versions PUBLIC bcrypt)
target_compile_definitions(anvil_versions PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
if(MSVC)
    target_compile_options(anvil_versions PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()

# miniz, pinned to the commit of a release tag and compiled here from its
# sources (its own CMakeLists.txt is not used): reads and, for the tests,
# writes zip archives.
FetchContent_Declare(miniz
    GIT_REPOSITORY https://github.com/richgel999/miniz.git
    GIT_TAG 77d0dce8627735138c51770d1799a1ef48f2117d # 3.1.2
    SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(miniz)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/miniz/miniz_export.h "#pragma once\n#define MINIZ_EXPORT\n")
add_library(anvil_miniz STATIC
    ${miniz_SOURCE_DIR}/miniz.c
    ${miniz_SOURCE_DIR}/miniz_tdef.c
    ${miniz_SOURCE_DIR}/miniz_tinfl.c
    ${miniz_SOURCE_DIR}/miniz_zip.c)
target_include_directories(anvil_miniz PUBLIC ${miniz_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/miniz)
# Archives are read from memory: no stdio, no time functions.
target_compile_definitions(anvil_miniz PUBLIC MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
set_target_properties(anvil_miniz PROPERTIES COMPILE_WARNING_AS_ERROR OFF)
set(ANVIL_MINIZ_LICENSE ${miniz_SOURCE_DIR}/LICENSE CACHE INTERNAL "")

# anvil_zip: zip archives with the checks every archive Anvil unpacks gets (no
# name leaving the folder, no aliasing, at most 4096 entries and 256 MB): the
# Manager's plugin zips and package, and anvil_update's update package.
add_library(anvil_zip STATIC src/zip/zip.cpp)
target_include_directories(anvil_zip PUBLIC src)
target_link_libraries(anvil_zip PUBLIC anvil_i18n PRIVATE anvil_miniz)
if(MSVC)
    target_compile_options(anvil_zip PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()

# anvil_core: the rules shared by version.dll and anvil.exe (manifests, SemVer,
# the resolver, the game build identity, symbols.toml and its verification
# against a PE image, settings.toml and the player's values, instruction
# boundaries (Zydis, from SafetyHook's fetch), the log). Nothing here may
# depend on running inside the game process, so the CLI applies the same rules
# as the loader.
add_library(anvil_core STATIC
    src/core/anvil_toml_edit.cpp
    src/core/crash_history.cpp
    src/core/discovery.cpp
    src/core/files.cpp
    src/core/game_build.cpp
    src/core/holds.cpp
    src/core/instructions.cpp
    src/core/last_start.cpp
    src/core/log.cpp
    src/core/manifest.cpp
    src/core/list_approval.cpp
    src/core/list_declined.cpp
    src/core/load_reason.cpp
    src/core/mod_plugins.cpp
    src/core/pe_image.cpp
    src/core/platform.cpp
    src/core/player_save.cpp
    src/core/player_state.cpp
    src/core/playset.cpp
    src/core/profiles.cpp
    src/core/plugin_check.cpp
    src/core/plugin_hash.cpp
    src/core/plugin_inventory.cpp
    src/core/plugin_translation.cpp
    src/core/resolver.cpp
    src/core/retired_move.cpp
    src/core/safe_mode.cpp
    src/core/settings.cpp
    src/core/start_plan.cpp
    src/core/symbol_fingerprint.cpp
    src/core/symbols.cpp
    src/core/trust.cpp
    src/core/catalog_seen_write.cpp
    src/core/withdrawn_kept_write.cpp)
target_include_directories(anvil_core PUBLIC include src)
target_link_libraries(anvil_core PUBLIC anvil_messages anvil_loader_files anvil_semver anvil_trusted anvil_versions anvil_staged_plugins tomlplusplus::tomlplusplus Zydis bcrypt)
target_compile_definitions(anvil_core PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE
    ANVIL_VERSION="${PROJECT_VERSION}")
if(MSVC)
    target_compile_options(anvil_core PUBLIC /W4 /utf-8 /permissive- /EHsc)
endif()

# anvil_loader: the parts that act on the running game (startup, the change
# registry, the plugin API 2 host table, symbols.toml checks against the
# running image and the verified symbols per plugin, services, SEH guards,
# crash capture and safe mode).
# Linked into version.dll and the tests; anvil.exe takes it only for
# `anvil load-test` (anvil_load_test), which loads plugins without the game.
add_library(anvil_loader STATIC
    src/core/benchmark.cpp
    src/core/modset.cpp
    src/core/benchmark_record.cpp
    src/core/change_memory.cpp
    src/core/changes.cpp
    src/core/control.cpp
    src/core/crash.cpp
    src/core/crash_report.cpp
    src/core/first_opens.cpp
    src/core/gameplay_policy.cpp
    src/core/host.cpp
    src/core/plugin_set.cpp
    src/core/plugin_settings.cpp
    src/core/plugin_symbols.cpp
    src/core/runtime.cpp
    src/core/start_steps.cpp
    src/core/seh_guard.cpp
    src/core/services.cpp
    src/core/suspension.cpp)
target_link_libraries(anvil_loader PUBLIC anvil_core safetyhook::safetyhook)

# version.dll = the proxy + the loader (ADR 0026): it chooses the version
# folder that starts and loads its anvil_core.dll. Nothing else of Anvil.
# File version shown in the DLL's Properties, from the same version.txt.
# Its AnvilLoaderAbi string is ANVIL_LOADER_ABI of loader_abi.h: the updater reads it (anvil_update).
file(STRINGS src/core/loader_abi.h ANVIL_LOADER_ABI_LINE REGEX "^#define ANVIL_LOADER_ABI [0-9]+$")
string(REGEX REPLACE "^#define ANVIL_LOADER_ABI " "" ANVIL_LOADER_ABI "${ANVIL_LOADER_ABI_LINE}")
if(NOT ANVIL_LOADER_ABI MATCHES "^[0-9]+$")
    message(FATAL_ERROR "src/core/loader_abi.h must define ANVIL_LOADER_ABI as a number")
endif()
configure_file(src/proxy/version.rc.in ${CMAKE_CURRENT_BINARY_DIR}/anvil_version.rc @ONLY)
add_library(version_dll SHARED src/loader/loader_main.cpp src/proxy/version_proxy.cpp src/proxy/version.def
    ${CMAKE_CURRENT_BINARY_DIR}/anvil_version.rc)
target_link_libraries(version_dll PRIVATE anvil_versions)
target_compile_definitions(version_dll PRIVATE ANVIL_VERSION="${PROJECT_VERSION}")
if(MSVC)
    target_compile_options(version_dll PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()
set_target_properties(version_dll PROPERTIES OUTPUT_NAME version)

# anvil_core.dll = the core in a version folder, anvil/versions/<v>/: the
# plugin loader, changes, host table and crash capture that version.dll held
# before ADR 0026. Its import library is named apart from the static
# anvil_core.lib.
add_library(anvil_core_dll SHARED src/core_dll_main.cpp)
target_link_libraries(anvil_core_dll PRIVATE anvil_loader)
set_target_properties(anvil_core_dll PROPERTIES OUTPUT_NAME anvil_core ARCHIVE_OUTPUT_NAME anvil_core_dll_import)

# anvil-crash.exe = the crash helper process (ADR 0022): the game's crash
# capture starts it, it writes the minidump from outside the game and records
# in the start journal how the game ended. In anvil/, next to anvil.toml.
add_executable(anvil_crash WIN32 src/core/crash_helper_main.cpp)
target_link_libraries(anvil_crash PRIVATE anvil_core shell32 user32)
set_target_properties(anvil_crash PROPERTIES OUTPUT_NAME anvil-crash)

# anvil.exe = the command-line tool for plugin authors (design §16). Its
# commands live in anvil_tool so the tests can run them in-process.
add_library(anvil_tool STATIC src/cli/check.cpp src/cli/fill.cpp src/cli/game.cpp src/cli/gen.cpp src/cli/port.cpp src/cli/port_match.cpp src/cli/toml_1_0.cpp)
target_link_libraries(anvil_tool PUBLIC anvil_core)
# `anvil load-test`: the loader's start (plan, symbols, plugin set, host
# table) in anvil.exe, against an image it maps itself.
add_library(anvil_load_test STATIC src/cli/load_test.cpp)
target_link_libraries(anvil_load_test PUBLIC anvil_tool anvil_loader)
add_executable(anvil src/cli/anvil_cli.cpp)
target_link_libraries(anvil PRIVATE anvil_load_test)

# `anvil gen <symbols> <dir>` at build time; <out_var> receives the headers.
function(anvil_gen_headers out_var symbols dir)
    add_custom_command(
        OUTPUT ${dir}/symbols.gen.h ${dir}/symbols.gen.hpp
        COMMAND anvil gen ${symbols} ${dir}
        DEPENDS anvil ${symbols}
        COMMENT "anvil gen ${symbols}")
    set(${out_var} ${dir}/symbols.gen.h ${dir}/symbols.gen.hpp PARENT_SCOPE)
endfunction()

# `anvil gen <settings> <dir>` at build time: settings.gen.h and settings.gen.hpp.
function(anvil_gen_settings_headers out_var settings dir)
    add_custom_command(
        OUTPUT ${dir}/settings.gen.h ${dir}/settings.gen.hpp
        COMMAND anvil gen --settings ${settings} ${dir}
        DEPENDS anvil ${settings}
        COMMENT "anvil gen ${settings}")
    set(${out_var} ${dir}/settings.gen.h ${dir}/settings.gen.hpp PARENT_SCOPE)
endfunction()

# The tree builds its examples the way plugin repositories do: through the
# AnvilPlugin package of the SDK (sdk/cmake), pointed at this tree's headers and
# `anvil` target. The folder <build>/plugin/<id>/ holds each plugin as Anvil
# loads it (one folder for every configuration).
set(ANVIL_SDK_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include)
set(ANVIL_SDK_TOOL anvil)
set(ANVIL_SDK_VERSION ${PROJECT_VERSION})
include(sdk/cmake/AnvilPluginConfig.cmake)

# A test plugin of this tree: like anvil_add_plugin, but with a symbols.toml
# shared by several plugins (tests/plugins/symbols.toml), so it is copied
# rather than read from the plugin folder. Warning free.
function(anvil_add_tree_plugin target)
    cmake_parse_arguments(ARG "" "ID;DIR;OUTPUT_NAME;SYMBOLS" "SOURCES" ${ARGN})
    set(out ${CMAKE_BINARY_DIR}/plugin/${ARG_ID})
    anvil_gen_headers(headers ${ARG_SYMBOLS} ${CMAKE_CURRENT_BINARY_DIR}/gen/${ARG_ID})
    add_library(${target} SHARED ${ARG_SOURCES} ${headers})
    target_include_directories(${target} PRIVATE include ${CMAKE_CURRENT_BINARY_DIR}/gen/${ARG_ID})
    set_target_properties(${target} PROPERTIES OUTPUT_NAME ${ARG_OUTPUT_NAME} RUNTIME_OUTPUT_DIRECTORY ${out}$<0:>)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /utf-8 /permissive-)
    endif()
    configure_file(${ARG_DIR}/plugin.toml ${out}/plugin.toml COPYONLY)
    configure_file(${ARG_SYMBOLS} ${out}/symbols.toml COPYONLY)
endfunction()

# The hello plugins in C and C++: plain plugin repositories (CMakeLists.txt,
# plugin.toml, symbols.toml, sources) that find the package already loaded.
if(ANVIL_BUILD_EXAMPLES)
    set(CMAKE_COMPILE_WARNING_AS_ERROR ON)
    add_subdirectory(examples/hello-c)
    add_subdirectory(examples/hello-cpp)
    # A plugin map mode on anvil-game.world and anvil-map.modes (docs/spec/map-modes-v1.md).
    add_subdirectory(examples/player-cores)
    # A script effect on anvil-script.effects (docs/spec/script-effects-v1.md).
    add_subdirectory(examples/hello-script)
    unset(CMAKE_COMPILE_WARNING_AS_ERROR)
endif()

# anvil-game, the standard plugin of design §4 and §13.1 (readiness, frames,
# main-thread work, sessions), built like any plugin repository and released
# with Anvil in its version folder, anvil/versions/<v>/plugins/anvil-game/ (ADR 0026).
# The plugins that come with Anvil: the overlay lists them apart (ADR 0013).
set(ANVIL_STANDARD_PLUGINS anvil-game anvil-overlay anvil-log-throttle anvil-map anvil-script anvil-inspector
    anvil-script-profiler anvil-model-reload anvil-update)

# The team's list built into anvil_core (ADR 0016 point 18): catalog/trusted.json
# of this build, which the Manager, anvil-overlay and anvil check read, and the
# standard plugins above. Before the first list exists the build carries an
# empty one (trusted::built_in_is_placeholder). The loader never refers to it, so
# version.dll links none of it. With it the catalog's signing keys and the
# signed envelopes of this build (ADR 0021), each left empty while its file
# does not exist.
set(ANVIL_TRUSTED_LIST ${PROJECT_SOURCE_DIR}/catalog/trusted.json)
set(ANVIL_BUILT_IN_LIST_CPP ${CMAKE_CURRENT_BINARY_DIR}/generated/built_in_list.cpp)
if(NOT EXISTS ${ANVIL_TRUSTED_LIST})
    message(STATUS "catalog/trusted.json does not exist yet: Anvil builds in an empty team's list")
endif()
string(REPLACE ";" "," _standard_ids "${ANVIL_STANDARD_PLUGINS}")
set(_built_in_list_command ${CMAKE_COMMAND} -DLIST=${ANVIL_TRUSTED_LIST}
    -DKEYS=${PROJECT_SOURCE_DIR}/catalog/keys.json
    -DTRUSTED_ENVELOPE=${PROJECT_SOURCE_DIR}/catalog/trusted.signed.json
    -DPLUGINS_ENVELOPE=${PROJECT_SOURCE_DIR}/catalog/plugins.signed.json
    -DSTANDARD=${_standard_ids} -DOUT=${ANVIL_BUILT_IN_LIST_CPP} -P ${PROJECT_SOURCE_DIR}/cmake/built_in_list.cmake)
# Written once now, so the source exists, and then at every build: the script
# rewrites it only when the list changed (or appeared, or went away), so an
# unchanged list compiles nothing again.
execute_process(COMMAND ${_built_in_list_command} COMMAND_ERROR_IS_FATAL ANY)
add_custom_target(anvil_built_in_list
    COMMAND ${_built_in_list_command}
    BYPRODUCTS ${ANVIL_BUILT_IN_LIST_CPP}
    COMMENT "Building the team's list into anvil_trusted"
    VERBATIM)
# anvil_trusted: the list's reader, its built-in copy, the catalog's signature
# check (ADR 0021) and the readers of withdrawn-kept.txt and catalog-seen.toml,
# part of anvil_core and on their own for anvil-overlay, which reads the list
# without the rest of the core (design §14.2). The signatures are Windows' to
# verify (bcrypt.dll).
add_library(anvil_trusted STATIC src/core/trusted_list.cpp src/core/catalog_signature.cpp src/core/json.cpp
    src/core/plugin_id.cpp src/core/withdrawn_kept.cpp ${ANVIL_BUILT_IN_LIST_CPP})
target_include_directories(anvil_trusted PUBLIC src)
target_link_libraries(anvil_trusted PUBLIC bcrypt)
add_dependencies(anvil_trusted anvil_built_in_list)
if(MSVC)
    target_compile_options(anvil_trusted PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()
# anvil_catalog: the reader of the plugin catalog, catalog/plugins.json (ADR 0002,
# ADR 0006): its entries, their status against a game folder and the updates it
# offers. The Manager and anvil_update link it (ADR 0026 point 10); it needs no
# part of anvil_core.
add_library(anvil_catalog STATIC src/catalog/catalog.cpp)
target_include_directories(anvil_catalog PUBLIC src)
target_link_libraries(anvil_catalog PUBLIC anvil_trusted anvil_semver anvil_zip)
target_compile_definitions(anvil_catalog PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    target_compile_options(anvil_catalog PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()
# anvil_update: Anvil's own update (ADR 0026 point 12, docs/spec/versioned-install-v1.md):
# the pin catalog/anvil.json and its envelope, the download with its size and
# SHA-256, staging a package beside the running version, the loader's renames,
# the switch of current.toml, update-state.toml, the swap of staged catalog
# plugins and staging their updates (point 10), the `updates` setting, and the
# facade update.hpp over them. The
# in-game updater and the Manager link it; it needs no part of anvil_core.
# The swap of staged catalog plugins on its own: the core links it at start
# (spec §7) and gets no network code with it (ADR 0026 point 12).
add_library(anvil_staged_plugins STATIC src/update/files.cpp src/update/staged_plugins.cpp src/update/state.cpp)
target_include_directories(anvil_staged_plugins PUBLIC src)
target_link_libraries(anvil_staged_plugins PUBLIC anvil_trusted anvil_versions)
if(MSVC)
    target_compile_options(anvil_staged_plugins PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()
add_library(anvil_update STATIC src/update/fetch.cpp src/update/pin.cpp src/update/plugin_update.cpp src/update/update.cpp
    src/update/outcome.cpp src/update/setting.cpp src/update/stage.cpp)
target_include_directories(anvil_update PUBLIC src)
target_link_libraries(anvil_update PUBLIC anvil_catalog anvil_loader_files anvil_staged_plugins anvil_net anvil_trusted anvil_versions anvil_zip)
if(MSVC)
    target_compile_options(anvil_update PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endif()
set(CMAKE_COMPILE_WARNING_AS_ERROR ON)
add_subdirectory(plugins/anvil-game)
# anvil-overlay, the standard plugin of design §15 (notifications and the
# panel on Direct3D 9, through the core's anvil.control), released next to it.
add_subdirectory(plugins/anvil-overlay)
# anvil-log-throttle, the standard plugin that counts the repeats of a line of
# the game's logs instead of writing them (anvil#172), released next to them.
add_subdirectory(plugins/anvil-log-throttle)
# anvil-map, the standard plugin of plugin map modes (ADR 0007,
# docs/spec/map-modes-v1.md), released next to them.
add_subdirectory(plugins/anvil-map)
# anvil-script, the standard plugin through which gameplay plugins add script
# effects (ADR 0008, docs/spec/script-effects-v1.md), released next to them.
add_subdirectory(plugins/anvil-script)
# anvil-inspector, the standard plugin of the inspector for modders: flags,
# variables and timed modifiers in a window of the overlay (docs/inspector.md).
add_subdirectory(plugins/anvil-inspector)
# anvil-script-profiler, the standard plugin that times the game's triggers and
# effects by their owner, hooked only while it measures (docs/script-profiler.md).
add_subdirectory(plugins/anvil-script-profiler)
# anvil-model-reload, the standard plugin that reloads a model modder's saved
# meshes, textures, animations, entities and .gfx mesh entries (docs/model-reload.md).
add_subdirectory(plugins/anvil-model-reload)
# anvil-update, the standard plugin that checks the Anvil pin and stages a newer
# release beside the running one (ADR 0026 point 12); the overlay asks it.
add_subdirectory(plugins/anvil-update)
unset(CMAKE_COMPILE_WARNING_AS_ERROR)
# The standard plugins ship only inside the package, so their version is
# Anvil's: release-please bumps their manifests with version.txt.
foreach(_standard ${ANVIL_STANDARD_PLUGINS})
    set(_manifest plugins/${_standard}/plugin.toml)
    file(STRINGS ${_manifest} _manifest_version LIMIT_COUNT 1 REGEX "^version = \"[^\"]*\"$")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_manifest})
    if(NOT _manifest_version STREQUAL "version = \"${PROJECT_VERSION}\"")
        message(FATAL_ERROR "${_manifest} must have version = \"${PROJECT_VERSION}\" (version.txt), found '${_manifest_version}'")
    endif()
endforeach()

# AnvilManager.exe, the player's installer and management tool (design §15).
add_subdirectory(tools/manager)
# The resource compiler does not track the files fonts.rc names.
file(GLOB ANVIL_CJK_FONT_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/i18n/fonts/*.otf)
set_source_files_properties(${ANVIL_CJK_FONTS_RC} DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} plugins/anvil-overlay tools/manager
    PROPERTIES OBJECT_DEPENDS "${ANVIL_CJK_FONT_FILES}")

# anvil_bench: microbenchmarks per kind of change and of the start-up parsers
# (design §17). CI runs it as its own step against bench/baseline-ci.json; the
# lab runs it pinned through bench/run-lab.ps1. Not part of ctest.
# anvil_bench --memory measures the memory budgets; it reads version.dll's
# headers next to it and copies dist/anvil.toml for the core start-up.
if(ANVIL_BUILD_BENCH)
    add_executable(anvil_bench bench/anvil_bench.cpp bench/memory.cpp)
    target_link_libraries(anvil_bench PRIVATE anvil_loader)
    target_compile_definitions(anvil_bench PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_dependencies(anvil_bench version_dll anvil_core_dll)
endif()

if(ANVIL_BUILD_TESTS)
    enable_testing()
    # Catch2, the unit tests' framework (CONTRIBUTING.md, "Build and tests"):
    # only the test programs link it, nothing that ships.
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG 08092139210881f01a34e60c5f2fd6afa0ea4024 # v3.16.1
        EXCLUDE_FROM_ALL)
    # Checks in other threads (a hook's detour, a worker) are counted safely.
    set(CATCH_CONFIG_EXPERIMENTAL_THREAD_SAFE_ASSERTIONS ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(Catch2)
    # A unit test program: Catch2 and tests/catch_main.cpp, which takes the
    # program's own arguments (paths) in front of Catch2's.
    function(anvil_catch_test target)
        target_sources(${target} PRIVATE tests/catch_main.cpp)
        target_include_directories(${target} PRIVATE tests)
        target_link_libraries(${target} PRIVATE Catch2::Catch2)
    endfunction()
    add_executable(anvil_tests tests/test_main.cpp tests/manifest_tests.cpp tests/resolver_tests.cpp
        tests/change_tests.cpp tests/gameplay_tests.cpp tests/settings_tests.cpp tests/control_tests.cpp
        tests/benchmark_tests.cpp tests/translation_tests.cpp tests/plugin_set_tests.cpp
        tests/start_plan_tests.cpp tests/plugin_inventory_tests.cpp tests/profile_tests.cpp
        tests/player_state_tests.cpp tests/start_steps_tests.cpp)
    anvil_catch_test(anvil_tests)
    target_link_libraries(anvil_tests PRIVATE anvil_loader anvil_i18n_files)
    target_compile_definitions(anvil_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_dependencies(anvil_tests version_dll anvil_core_dll)
    add_test(NAME anvil_tests COMMAND anvil_tests $<TARGET_FILE:version_dll>)
    set_tests_properties(anvil_tests PROPERTIES SKIP_RETURN_CODE 4)
    # The event bus; an executable of its own, as it counts every allocation of the process.
    add_executable(anvil_event_bus_tests tests/event_bus_tests.cpp)
    anvil_catch_test(anvil_event_bus_tests)
    target_link_libraries(anvil_event_bus_tests PRIVATE anvil_loader)
    add_test(NAME anvil_event_bus_tests COMMAND anvil_event_bus_tests)
    set_tests_properties(anvil_event_bus_tests PROPERTIES SKIP_RETURN_CODE 4)
    # Crash capture and safe mode; crashes for real in child processes of itself.
    # anvil_core.dll: the stack guarantee its DllMain gives new threads (version.dll before ADR 0026).
    add_executable(anvil_crash_tests tests/crash_tests.cpp)
    anvil_catch_test(anvil_crash_tests)
    target_link_libraries(anvil_crash_tests PRIVATE anvil_loader)
    add_dependencies(anvil_crash_tests anvil_core_dll anvil_crash)
    add_test(NAME anvil_crash_tests COMMAND anvil_crash_tests $<TARGET_FILE:anvil_core_dll> $<TARGET_FILE:anvil_crash>)
    set_tests_properties(anvil_crash_tests PROPERTIES SKIP_RETURN_CODE 4)
    # anvil.log opened late, after the game's own restart; the log is one per process.
    # The versioned install (ADR 0026): current.toml, manifest.txt, the loader's choice.
    add_executable(anvil_versions_tests tests/versions_tests.cpp)
    anvil_catch_test(anvil_versions_tests)
    target_link_libraries(anvil_versions_tests PRIVATE anvil_versions)
    add_test(NAME anvil_versions_tests COMMAND anvil_versions_tests)
    set_tests_properties(anvil_versions_tests PROPERTIES SKIP_RETURN_CODE 4)
    # Anvil's and EU4 Harmony's version.dll in one game folder (design §2), with a
    # DLL that has only Harmony's version resource.
    add_library(anvil_fake_harmony MODULE tests/fixtures/fake_harmony.rc)
    set_target_properties(anvil_fake_harmony PROPERTIES LINKER_LANGUAGE CXX)
    target_link_options(anvil_fake_harmony PRIVATE /NOENTRY)
    add_executable(anvil_loader_files_tests tests/loader_files_tests.cpp)
    anvil_catch_test(anvil_loader_files_tests)
    target_link_libraries(anvil_loader_files_tests PRIVATE anvil_loader_files)
    target_compile_definitions(anvil_loader_files_tests PRIVATE ANVIL_VERSION_DLL="$<TARGET_FILE:version_dll>"
        ANVIL_FAKE_HARMONY="$<TARGET_FILE:anvil_fake_harmony>")
    add_dependencies(anvil_loader_files_tests version_dll anvil_fake_harmony)
    add_test(NAME anvil_loader_files_tests COMMAND anvil_loader_files_tests)
    set_tests_properties(anvil_loader_files_tests PROPERTIES SKIP_RETURN_CODE 4)
    # anvil_update (ADR 0026): the pin, the download, staging, the loader's renames,
    # the switch, the update state, staged plugins, the setting and the facade,
    # with zips made in the test and a fake fetch; version.dll's AnvilLoaderAbi.
    add_executable(anvil_update_tests tests/update_tests.cpp plugins/anvil-update/src/updater.cpp)
    anvil_catch_test(anvil_update_tests)
    target_link_libraries(anvil_update_tests PRIVATE anvil_update)
    # The updater of the anvil-update plugin, driven with the same fake network.
    target_include_directories(anvil_update_tests PRIVATE include plugins/anvil-update/src)
    target_compile_definitions(anvil_update_tests PRIVATE ANVIL_FAKE_HARMONY="$<TARGET_FILE:anvil_fake_harmony>")
    add_dependencies(anvil_update_tests version_dll anvil_fake_harmony)
    add_test(NAME anvil_update_tests COMMAND anvil_update_tests $<TARGET_FILE:version_dll>)
    set_tests_properties(anvil_update_tests PROPERTIES SKIP_RETURN_CODE 4)
    # The loader end to end: loader_probe.exe imports version.dll as eu4.exe does.
    add_executable(anvil_loader_probe tests/loader_probe.cpp)
    target_link_libraries(anvil_loader_probe PRIVATE version)
    target_compile_definitions(anvil_loader_probe PRIVATE UNICODE _UNICODE)
    add_executable(anvil_loader_tests tests/loader_tests.cpp)
    anvil_catch_test(anvil_loader_tests)
    target_link_libraries(anvil_loader_tests PRIVATE anvil_versions)
    add_dependencies(anvil_loader_tests version_dll anvil_core_dll anvil_loader_probe)
    add_test(NAME anvil_loader_tests COMMAND anvil_loader_tests $<TARGET_FILE:version_dll>
        $<TARGET_FILE:anvil_core_dll> $<TARGET_FILE:anvil_loader_probe>)
    set_tests_properties(anvil_loader_tests PROPERTIES SKIP_RETURN_CODE 4)
    add_executable(anvil_log_tests tests/log_tests.cpp)
    anvil_catch_test(anvil_log_tests)
    target_link_libraries(anvil_log_tests PRIVATE anvil_loader)
    add_test(NAME anvil_log_tests COMMAND anvil_log_tests)
    set_tests_properties(anvil_log_tests PROPERTIES SKIP_RETURN_CODE 4)
    add_executable(anvil_symbols_tests tests/test_symbols.cpp)
    anvil_catch_test(anvil_symbols_tests)
    target_link_libraries(anvil_symbols_tests PRIVATE anvil_loader)
    add_test(NAME anvil_symbols_tests COMMAND anvil_symbols_tests)
    set_tests_properties(anvil_symbols_tests PROPERTIES SKIP_RETURN_CODE 4)
    # tools/symbols-to-digest.py ships in the SDK; its tests need Python 3.11 (tomllib).
    find_package(Python3 3.11 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME anvil_symbols_to_digest_tests
                 COMMAND Python3::Interpreter -X utf8 -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/symbols_to_digest_tests.py
                         ${CMAKE_CURRENT_SOURCE_DIR}/tools/symbols-to-digest.py)
        # catalog/update.py's checks of the trusted list (ADR 0016), without the network.
        add_test(NAME anvil_catalog_update_tests
                 COMMAND Python3::Interpreter -X utf8 -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/catalog_update_tests.py
                         ${CMAKE_CURRENT_SOURCE_DIR}/catalog/update.py)
        # catalog/weekly.py, the weekly check of the list and the team's Workshop items, without the network.
        add_test(NAME anvil_catalog_weekly_tests
                 COMMAND Python3::Interpreter -X utf8 -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/catalog_weekly_tests.py
                         ${CMAKE_CURRENT_SOURCE_DIR}/catalog/weekly.py)
        # tools/game-values.py: the header, world.rs and values.inc match plugins/anvil-game/values.toml.
        add_test(NAME anvil_game_values
                 COMMAND Python3::Interpreter -X utf8 -I ${CMAKE_CURRENT_SOURCE_DIR}/tools/game-values.py)
        add_test(NAME anvil_game_values_tests
                 COMMAND Python3::Interpreter -X utf8 -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/game_values_tests.py
                         ${CMAKE_CURRENT_SOURCE_DIR}/tools/game-values.py)
        # tools/deps-check.py, the monthly check of the fetched dependencies' pins, without the network.
        add_test(NAME anvil_deps_check_tests
                 COMMAND Python3::Interpreter -X utf8 -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/deps_check_tests.py
                         ${CMAKE_CURRENT_SOURCE_DIR}/tools/deps-check.py)
    endif()

    add_executable(anvil_game_tests tests/game_tests.cpp)
    anvil_catch_test(anvil_game_tests)
    target_link_libraries(anvil_game_tests PRIVATE anvil_tool)
    add_dependencies(anvil_game_tests anvil version_dll anvil_core_dll)
    add_test(NAME anvil_game_tests COMMAND anvil_game_tests $<TARGET_FILE:anvil> $<TARGET_FILE:version_dll>)
    set_tests_properties(anvil_game_tests PROPERTIES SKIP_RETURN_CODE 4)

    # Plugins in mods (design §14, #60): the playset, the folder hash,
    # trust.toml, the decisions and approved copies, on made-up playsets.
    add_executable(anvil_workshop_tests tests/workshop_tests.cpp)
    anvil_catch_test(anvil_workshop_tests)
    target_link_libraries(anvil_workshop_tests PRIVATE anvil_core anvil_loader)
    target_compile_definitions(anvil_workshop_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME anvil_workshop_tests COMMAND anvil_workshop_tests)
    set_tests_properties(anvil_workshop_tests PROPERTIES SKIP_RETURN_CODE 4)

    # The team's list reader (ADR 0016): validation, source levels, withdrawals,
    # blocks, the built-in copy and the copies of a run, on the list CI's fixture.
    add_executable(anvil_trusted_list_tests tests/trusted_list_tests.cpp)
    anvil_catch_test(anvil_trusted_list_tests)
    target_link_libraries(anvil_trusted_list_tests PRIVATE anvil_tool)
    target_compile_definitions(anvil_trusted_list_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME anvil_trusted_list_tests COMMAND anvil_trusted_list_tests)
    set_tests_properties(anvil_trusted_list_tests PROPERTIES SKIP_RETURN_CODE 4)

    # The catalog's signatures (ADR 0021): envelopes, keys, the sequence floor
    # and catalog-seen.toml, with keys the test makes itself, and the envelopes
    # built into this build against its keys.
    add_executable(anvil_catalog_signature_tests tests/catalog_signature_tests.cpp)
    anvil_catch_test(anvil_catalog_signature_tests)
    target_link_libraries(anvil_catalog_signature_tests PRIVATE anvil_core)
    target_compile_definitions(anvil_catalog_signature_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME anvil_catalog_signature_tests COMMAND anvil_catalog_signature_tests)
    set_tests_properties(anvil_catalog_signature_tests PROPERTIES SKIP_RETURN_CODE 4)

    # The loader's start-up with plugins in mods, in child processes of the
    # test (tests/startup_tests.cpp), with mod-probe: a plugin without symbols.
    set(ANVIL_MOD_PROBE_DIR ${CMAKE_BINARY_DIR}/test-plugins/mod-probe)
    add_library(anvil_mod_probe SHARED tests/plugins/mod-probe/mod_probe.c)
    target_include_directories(anvil_mod_probe PRIVATE include)
    set_target_properties(anvil_mod_probe PROPERTIES OUTPUT_NAME mod-probe
        RUNTIME_OUTPUT_DIRECTORY ${ANVIL_MOD_PROBE_DIR}$<0:> PDB_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/test-plugins$<0:>)
    if(MSVC)
        target_compile_options(anvil_mod_probe PRIVATE /W4 /WX)
    endif()
    configure_file(tests/plugins/mod-probe/plugin.toml ${ANVIL_MOD_PROBE_DIR}/plugin.toml COPYONLY)
    add_executable(anvil_startup_tests tests/startup_tests.cpp)
    anvil_catch_test(anvil_startup_tests)
    target_link_libraries(anvil_startup_tests PRIVATE anvil_loader)
    add_dependencies(anvil_startup_tests anvil_mod_probe)
    add_test(NAME anvil_startup_tests COMMAND anvil_startup_tests ${ANVIL_MOD_PROBE_DIR})
    set_tests_properties(anvil_startup_tests PROPERTIES SKIP_RETURN_CODE 4)
    # Tests that load mod-probe as the DLL of a plugin of a given shape
    # (tests/plugin_set_fixture.hpp).
    function(anvil_test_uses_mod_probe target)
        target_compile_definitions(${target} PRIVATE ANVIL_TEST_MOD_PROBE_DIR="${ANVIL_MOD_PROBE_DIR}")
        add_dependencies(${target} anvil_mod_probe)
    endfunction()
    anvil_test_uses_mod_probe(anvil_tests)
    anvil_test_uses_mod_probe(anvil_crash_tests)

    # The Manager's core: zips, Steam's files, install plans, plugin zips, the
    # start-up benchmark (anvil_loader: the core's own start record writer).
    add_executable(anvil_manager_tests tests/manager_tests.cpp tests/manager_benchmark_tests.cpp tests/manager_report_tests.cpp)
    anvil_catch_test(anvil_manager_tests)
    target_link_libraries(anvil_manager_tests PRIVATE anvil_manager_core anvil_loader)
    target_compile_definitions(anvil_manager_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        ANVIL_FAKE_HARMONY="$<TARGET_FILE:anvil_fake_harmony>")
    add_dependencies(anvil_manager_tests version_dll anvil_core_dll anvil_fake_harmony)
    add_test(NAME anvil_manager_tests COMMAND anvil_manager_tests $<TARGET_FILE:version_dll>)
    set_tests_properties(anvil_manager_tests PROPERTIES SKIP_RETURN_CODE 4)
    # The Manager's own update (ADR 0026 point 14).
    add_executable(anvil_self_update_tests tests/self_update_tests.cpp)
    anvil_catch_test(anvil_self_update_tests)
    target_link_libraries(anvil_self_update_tests PRIVATE anvil_manager_core shell32)
    add_dependencies(anvil_self_update_tests anvil_manager)
    add_test(NAME anvil_self_update_tests COMMAND anvil_self_update_tests $<TARGET_FILE:anvil_manager>)

    # AnvilManager.exe carries the package of this build and reads it back.
    add_test(NAME anvil_manager_check_package COMMAND anvil_manager --check-package)

    add_executable(anvil_cli_tests tests/test_cli.cpp)
    anvil_catch_test(anvil_cli_tests)
    target_link_libraries(anvil_cli_tests PRIVATE anvil_load_test)
    add_dependencies(anvil_cli_tests anvil)
    # A built plugin (hello-c) for the check of an entry DLL's symbols fingerprint.
    if(TARGET hello_c)
        add_dependencies(anvil_cli_tests hello_c)
    endif()
    add_test(NAME anvil_cli_tests COMMAND anvil_cli_tests $<TARGET_FILE:anvil> ${CMAKE_BINARY_DIR}/plugin)
    set_tests_properties(anvil_cli_tests PROPERTIES SKIP_RETURN_CODE 4)
    add_executable(anvil_port_tests tests/port_tests.cpp)
    anvil_catch_test(anvil_port_tests)
    target_link_libraries(anvil_port_tests PRIVATE anvil_tool)
    add_test(NAME anvil_port_tests COMMAND anvil_port_tests)
    set_tests_properties(anvil_port_tests PROPERTIES SKIP_RETURN_CODE 4)

    # The SDK from Anvil's sources in a plugin project with C++ only (#81):
    # configuring must not need the C language.
    set(sdk_cxx_only_args -G "${CMAKE_GENERATOR}")
    if(CMAKE_GENERATOR_PLATFORM)
        list(APPEND sdk_cxx_only_args -A "${CMAKE_GENERATOR_PLATFORM}")
    endif()
    # A cross build (clang-cl on Linux) configures the nested project with the same toolchain and build type.
    if(CMAKE_TOOLCHAIN_FILE)
        list(APPEND sdk_cxx_only_args -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE})
    endif()
    if(CMAKE_BUILD_TYPE)
        list(APPEND sdk_cxx_only_args -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE})
    endif()
    add_test(NAME anvil_sdk_cxx_only
        COMMAND ${CMAKE_COMMAND} ${sdk_cxx_only_args} -S ${CMAKE_CURRENT_SOURCE_DIR}/tests/sdk/cxx-only
            -B ${CMAKE_CURRENT_BINARY_DIR}/sdk-cxx-only -DANVIL_ROOT=${CMAKE_CURRENT_SOURCE_DIR})

    # anvil gen on the design §5.2 example and on a settings.toml with every
    # type: the headers must compile, warning free, as C11 and C++23 and
    # declare what the fixtures say.
    set(ANVIL_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen_compile)
    add_custom_command(
        OUTPUT ${ANVIL_GEN_DIR}/symbols.gen.h ${ANVIL_GEN_DIR}/symbols.gen.hpp
        COMMAND anvil gen ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gen/symbols.toml ${ANVIL_GEN_DIR}
        DEPENDS anvil ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gen/symbols.toml
        COMMENT "anvil gen tests/fixtures/gen/symbols.toml")
    anvil_gen_settings_headers(gen_settings_headers ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gen/settings.toml
        ${ANVIL_GEN_DIR})
    add_executable(anvil_gen_compile tests/gen_compile.c tests/gen_compile.cpp
        ${ANVIL_GEN_DIR}/symbols.gen.h ${ANVIL_GEN_DIR}/symbols.gen.hpp ${gen_settings_headers})
    target_include_directories(anvil_gen_compile PRIVATE include ${ANVIL_GEN_DIR})
    set_target_properties(anvil_gen_compile PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
    if(MSVC)
        target_compile_options(anvil_gen_compile PRIVATE /W4 /WX /utf-8)
    endif()
    add_test(NAME anvil_gen_compile COMMAND anvil_gen_compile)

    # anvil gen --split on the same file: a source that includes only the sym/
    # headers it uses compiles warning free and, linked with symbols.gen.cpp,
    # reads the ids symbols.toml gives.
    set(ANVIL_GEN_SPLIT_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen_split_compile)
    add_custom_command(
        OUTPUT ${ANVIL_GEN_SPLIT_DIR}/symbols.gen.hpp ${ANVIL_GEN_SPLIT_DIR}/symbols.gen.cpp
        COMMAND anvil gen --lang cpp --split ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gen/symbols.toml
            ${ANVIL_GEN_SPLIT_DIR}
        DEPENDS anvil ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gen/symbols.toml
        COMMENT "anvil gen --split tests/fixtures/gen/symbols.toml")
    add_executable(anvil_gen_split_compile tests/gen_split_compile.cpp
        ${ANVIL_GEN_SPLIT_DIR}/symbols.gen.hpp ${ANVIL_GEN_SPLIT_DIR}/symbols.gen.cpp)
    target_include_directories(anvil_gen_split_compile PRIVATE include ${ANVIL_GEN_SPLIT_DIR})
    if(MSVC)
        target_compile_options(anvil_gen_split_compile PRIVATE /W4 /WX /utf-8)
    endif()
    add_test(NAME anvil_gen_split_compile COMMAND anvil_gen_split_compile)

    # The C++ SDK's hook and swap objects against a fake host table.
    add_executable(anvil_cpp_sdk_tests tests/cpp_sdk_tests.cpp)
    anvil_catch_test(anvil_cpp_sdk_tests)
    target_link_libraries(anvil_cpp_sdk_tests PRIVATE anvil_loader)
    target_include_directories(anvil_cpp_sdk_tests PRIVATE include)
    add_test(NAME anvil_cpp_sdk_tests COMMAND anvil_cpp_sdk_tests)
    set_tests_properties(anvil_cpp_sdk_tests PROPERTIES SKIP_RETURN_CODE 4)

    # Plugin API 2 end to end: the host table loads the hello examples and the
    # test plugins against a synthetic image (tests/plugin_tests.cpp).
    if(ANVIL_BUILD_EXAMPLES)
        set(ANVIL_TEST_PLUGINS ${CMAKE_CURRENT_SOURCE_DIR}/tests/plugins)
        anvil_add_tree_plugin(anvil_probe_plugin ID probe DIR ${ANVIL_TEST_PLUGINS}/probe OUTPUT_NAME probe
            SYMBOLS ${ANVIL_TEST_PLUGINS}/symbols.toml SOURCES tests/plugins/probe/probe.cpp)
        anvil_add_tree_plugin(anvil_throwing_plugin ID throwing DIR ${ANVIL_TEST_PLUGINS}/throwing
            OUTPUT_NAME throwing SYMBOLS ${ANVIL_TEST_PLUGINS}/symbols.toml SOURCES tests/plugins/throwing/throwing.cpp)
        add_executable(anvil_plugin_tests tests/plugin_tests.cpp)
        anvil_catch_test(anvil_plugin_tests)
        target_link_libraries(anvil_plugin_tests PRIVATE anvil_loader)
        add_dependencies(anvil_plugin_tests anvil_probe_plugin anvil_throwing_plugin hello_c hello_cpp)
        add_test(NAME anvil_plugin_tests COMMAND anvil_plugin_tests ${CMAKE_BINARY_DIR}/plugin)
        set_tests_properties(anvil_plugin_tests PROPERTIES SKIP_RETURN_CODE 4)
    endif()

    # anvil-game end to end on a synthetic image laid out like eu4.exe, with
    # the gameplay policy listening (tests/anvil_game/).
    add_executable(anvil_game_plugin_tests tests/anvil_game/trackers_tests.cpp tests/anvil_game/commands_tests.cpp tests/anvil_game/core_tests.cpp tests/anvil_game/world_tests.cpp tests/anvil_game/world_view_tests.cpp tests/anvil_game/campaign_tests.cpp
        plugins/anvil-game/src/commands.cpp
        plugins/anvil-game/src/crash_hints.cpp
        plugins/anvil-game/src/primitives.cpp
        plugins/anvil-game/src/restart.cpp
        plugins/anvil-game/src/saves.cpp
        plugins/anvil-game/src/session.cpp
        plugins/anvil-game/src/work_queue.cpp plugins/anvil-game/src/world.cpp)
    anvil_catch_test(anvil_game_plugin_tests)
    target_link_libraries(anvil_game_plugin_tests PRIVATE anvil_loader)
    target_include_directories(anvil_game_plugin_tests PRIVATE src/control)  # crash_hints.cpp
    target_compile_definitions(anvil_game_plugin_tests PRIVATE ANVIL_GAME_COUNT_READS)  # world.cpp's read counts
    add_dependencies(anvil_game_plugin_tests anvil_game)
    add_test(NAME anvil_game_plugin_tests COMMAND anvil_game_plugin_tests ${CMAKE_BINARY_DIR}/plugin)
    set_tests_properties(anvil_game_plugin_tests PROPERTIES SKIP_RETURN_CODE 4)

    # anvil-overlay's notices, its release check, key matching and input bindings, and anvil
    # check on its folder (tests/overlay_tests.cpp).
    add_executable(anvil_overlay_tests tests/overlay_tests.cpp plugins/anvil-overlay/src/notices.cpp
        plugins/anvil-overlay/src/control_client.cpp plugins/anvil-overlay/src/panels.cpp
        plugins/anvil-overlay/src/release.cpp plugins/anvil-overlay/src/updates.cpp src/update/setting.cpp
        plugins/anvil-overlay/src/input.cpp
        plugins/anvil-overlay/src/plugins_model.cpp)
    anvil_catch_test(anvil_overlay_tests)
    target_include_directories(anvil_overlay_tests PRIVATE src/control)
    target_link_libraries(anvil_overlay_tests PRIVATE anvil_loader anvil_i18n anvil_net anvil_ui_model)
    add_test(NAME anvil_overlay_tests COMMAND anvil_overlay_tests)
    set_tests_properties(anvil_overlay_tests PROPERTIES SKIP_RETURN_CODE 4)

    # The Plugins tab's view model (tests/ui_model_tests.cpp) and "What's new" (tests/whats_new_tests.cpp).
    add_executable(anvil_ui_model_tests tests/ui_model_tests.cpp tests/whats_new_tests.cpp)
    anvil_catch_test(anvil_ui_model_tests)
    target_link_libraries(anvil_ui_model_tests PRIVATE anvil_ui_model anvil_core)
    # The team's list of the fixtures, for the request's state (src/ui/team_list.hpp).
    target_compile_definitions(anvil_ui_model_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME anvil_ui_model_tests COMMAND anvil_ui_model_tests)
    set_tests_properties(anvil_ui_model_tests PROPERTIES SKIP_RETURN_CODE 4)
    # The shared widgets and the Plugins tab, drawn in a Dear ImGui context
    # without a window (tests/ui_widgets_tests.cpp). Its own Dear ImGui, built
    # with the test engine's hooks, tells the test where each item was drawn.
    FetchContent_GetProperties(imgui)
    add_library(anvil_ui_test_imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp)
    target_include_directories(anvil_ui_test_imgui PUBLIC ${imgui_SOURCE_DIR})
    target_compile_definitions(anvil_ui_test_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_ENABLE_TEST_ENGINE)
    set_target_properties(anvil_ui_test_imgui PROPERTIES COMPILE_WARNING_AS_ERROR OFF)
    add_executable(anvil_ui_widgets_tests tests/ui_widgets_tests.cpp src/ui/plugins_view.cpp src/ui/origin_view.cpp
        src/ui/setting_field.cpp src/ui/plugins_host.cpp)
    anvil_catch_test(anvil_ui_widgets_tests)
    target_link_libraries(anvil_ui_widgets_tests PRIVATE anvil_ui_model anvil_i18n anvil_ui_test_imgui)
    target_compile_definitions(anvil_ui_widgets_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC)
        target_compile_options(anvil_ui_widgets_tests PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
    endif()
    add_test(NAME anvil_ui_widgets_tests COMMAND anvil_ui_widgets_tests)
    set_tests_properties(anvil_ui_widgets_tests PROPERTIES SKIP_RETURN_CODE 4)

    # The player's language (issue #158): messages by code, the language from
    # EU4's settings, and catalogs that translate every marked text of the
    # overlay's and the Manager's sources (tests/i18n_tests.cpp). The panels'
    # tables of words come along, so the fonts are checked against them too.
    add_executable(anvil_i18n_tests tests/i18n_tests.cpp ${ANVIL_CJK_FONTS_RC}
        plugins/anvil-inspector/src/texts.cpp plugins/anvil-log-throttle/src/texts.cpp
        plugins/anvil-model-reload/src/texts.cpp plugins/anvil-script-profiler/src/texts.cpp)
    anvil_catch_test(anvil_i18n_tests)
    target_link_libraries(anvil_i18n_tests PRIVATE anvil_core anvil_i18n anvil_i18n_files)
    target_compile_definitions(anvil_i18n_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    # ImGui's stb_truetype reads the CJK fonts as the atlas does.
    FetchContent_GetProperties(imgui)
    target_include_directories(anvil_i18n_tests PRIVATE ${imgui_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/plugins)
    add_test(NAME anvil_i18n_tests COMMAND anvil_i18n_tests ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(anvil_i18n_tests PROPERTIES SKIP_RETURN_CODE 4)
    # The same on a real Direct3D 9 device with this test as the game image;
    # skipped (exit 77) where no device can be created.
    add_executable(anvil_overlay_d3d_tests tests/overlay_d3d_tests.cpp)
    anvil_catch_test(anvil_overlay_d3d_tests)
    target_include_directories(anvil_overlay_d3d_tests PRIVATE src/control)
    target_link_libraries(anvil_overlay_d3d_tests PRIVATE anvil_loader d3d9)
    add_dependencies(anvil_overlay_d3d_tests anvil_overlay)
    add_test(NAME anvil_overlay_d3d_tests COMMAND anvil_overlay_d3d_tests ${CMAKE_BINARY_DIR}/plugin)
    set_tests_properties(anvil_overlay_d3d_tests PROPERTIES SKIP_RETURN_CODE 4)
    add_test(NAME anvil_overlay_check COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/plugins/anvil-overlay --complete-translations)

    # anvil-log-throttle's throttling on its own, and the plugin end to end on
    # a synthetic image (tests/log_throttle_tests.cpp).
    add_executable(anvil_log_throttle_tests tests/log_throttle_tests.cpp plugins/anvil-log-throttle/src/throttle.cpp
        plugins/anvil-log-throttle/src/tally.cpp plugins/anvil-log-throttle/src/errors_model.cpp
        plugins/anvil-log-throttle/src/texts.cpp plugins/anvil-log-throttle/src/playset.cpp)
    anvil_catch_test(anvil_log_throttle_tests)
    target_link_libraries(anvil_log_throttle_tests PRIVATE anvil_loader shell32 ole32)
    target_compile_definitions(anvil_log_throttle_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_dependencies(anvil_log_throttle_tests anvil_log_throttle)
    add_test(NAME anvil_log_throttle_tests COMMAND anvil_log_throttle_tests ${CMAKE_BINARY_DIR}/plugin)
    set_tests_properties(anvil_log_throttle_tests PROPERTIES SKIP_RETURN_CODE 4)

    # anvil_net's request limits (anvil#540) on given times, then its deadline,
    # stall limit, WinHTTP timeouts and cancel_all against a silent local
    # listener on 127.0.0.1:443; no request leaves the machine (tests/net_tests.cpp).
    add_executable(anvil_net_tests tests/net_tests.cpp)
    anvil_catch_test(anvil_net_tests)
    target_link_libraries(anvil_net_tests PRIVATE anvil_net ws2_32)
    target_compile_definitions(anvil_net_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    add_test(NAME anvil_net_tests COMMAND anvil_net_tests)
    set_tests_properties(anvil_net_tests PROPERTIES SKIP_RETURN_CODE 4)

    # anvil-inspector's reads through a stand-in of anvil-game.world, its rows
    # and its texts (tests/inspector_tests.cpp).
    add_executable(anvil_inspector_tests tests/inspector_tests.cpp plugins/anvil-inspector/src/snapshot.cpp
        plugins/anvil-inspector/src/rows.cpp plugins/anvil-inspector/src/texts.cpp)
    anvil_catch_test(anvil_inspector_tests)
    target_include_directories(anvil_inspector_tests PRIVATE include)
    target_compile_definitions(anvil_inspector_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME anvil_inspector_tests COMMAND anvil_inspector_tests)
    set_tests_properties(anvil_inspector_tests PROPERTIES SKIP_RETURN_CODE 4)

    # anvil-script-profiler's tables, owners, reports and texts on their own,
    # and the plugin end to end on a synthetic image: no change until a span
    # starts, the two hooks while it runs, none after (tests/script_profiler_tests.cpp).
    # -userdir= keeps its CSV files in the build folder.
    add_executable(anvil_script_profiler_tests tests/script_profiler_tests.cpp
        plugins/anvil-script-profiler/src/recorder.cpp plugins/anvil-script-profiler/src/owners.cpp
        plugins/anvil-script-profiler/src/report.cpp plugins/anvil-script-profiler/src/texts.cpp)
    anvil_catch_test(anvil_script_profiler_tests)
    target_include_directories(anvil_script_profiler_tests PRIVATE src/control)
    target_link_libraries(anvil_script_profiler_tests PRIVATE anvil_loader)
    target_compile_definitions(anvil_script_profiler_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_dependencies(anvil_script_profiler_tests anvil_script_profiler)
    anvil_test_uses_mod_probe(anvil_script_profiler_tests)  # the stand-in for anvil-game
    add_test(NAME anvil_script_profiler_tests COMMAND anvil_script_profiler_tests ${CMAKE_BINARY_DIR}/plugin
        -userdir=${CMAKE_BINARY_DIR}/script-profiler-user --)
    set_tests_properties(anvil_script_profiler_tests PROPERTIES SKIP_RETURN_CODE 4)

    # anvil-model-reload's .gfx reader, file list, steps, run against a stand-in
    # of the game, rows and texts (tests/model_reload_tests.cpp).
    add_executable(anvil_model_reload_tests tests/model_reload_tests.cpp plugins/anvil-model-reload/src/files.cpp
        plugins/anvil-model-reload/src/gfx_file.cpp plugins/anvil-model-reload/src/reload.cpp
        plugins/anvil-model-reload/src/report.cpp plugins/anvil-model-reload/src/texts.cpp)
    anvil_catch_test(anvil_model_reload_tests)
    target_compile_definitions(anvil_model_reload_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME anvil_model_reload_tests COMMAND anvil_model_reload_tests)
    set_tests_properties(anvil_model_reload_tests PROPERTIES SKIP_RETURN_CODE 4)

    # anvil-map's registry, colour buffers and text rules on their own
    # (tests/map_modes_tests.cpp).
    add_executable(anvil_map_tests tests/map_modes_tests.cpp plugins/anvil-map/src/modes.cpp
        plugins/anvil-map/src/text.cpp plugins/anvil-map/src/files.cpp)
    anvil_catch_test(anvil_map_tests)
    target_include_directories(anvil_map_tests PRIVATE include)
    target_compile_definitions(anvil_map_tests PRIVATE ANVIL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(anvil_map_tests PRIVATE anvil_loader)
    add_test(NAME anvil_map_tests COMMAND anvil_map_tests)
    set_tests_properties(anvil_map_tests PROPERTIES SKIP_RETURN_CODE 4)
    # Generated and mutated map mode files, .mod descriptors, dlc_load.json and
    # anvil.toml list edits: the loader's readers against what was written, and the
    # editor's result read back (tests/parser_fuzz_tests.cpp). Fixed seed;
    # ANVIL_FUZZ_ITERATIONS and ANVIL_FUZZ_SEED widen a local run.
    add_executable(anvil_parser_fuzz tests/parser_fuzz_tests.cpp plugins/anvil-map/src/modes.cpp
        plugins/anvil-map/src/text.cpp plugins/anvil-map/src/files.cpp)
    target_include_directories(anvil_parser_fuzz PRIVATE include src)
    target_link_libraries(anvil_parser_fuzz PRIVATE anvil_loader)
    add_test(NAME anvil_parser_fuzz COMMAND anvil_parser_fuzz)
    # anvil-script's key table on its own, and the plugin end to end on a
    # synthetic image with the effect reader's code and the effect vtable
    # (tests/script_tests.cpp).
    add_executable(anvil_script_tests tests/script_tests.cpp plugins/anvil-script/src/registry.cpp
        plugins/anvil-script/src/day_end.cpp plugins/anvil-script/src/dlc_gate.cpp
        plugins/anvil-script/src/scripted.cpp plugins/anvil-script/src/triggers.cpp)
    anvil_catch_test(anvil_script_tests)
    target_include_directories(anvil_script_tests PRIVATE src/control)
    target_link_libraries(anvil_script_tests PRIVATE anvil_loader)
    add_dependencies(anvil_script_tests anvil_script)
    add_test(NAME anvil_script_tests COMMAND anvil_script_tests ${CMAKE_BINARY_DIR}/plugin)
    set_tests_properties(anvil_script_tests PROPERTIES SKIP_RETURN_CODE 4)
    # The same plugin on an image whose effect vtable it does not know: a
    # process of its own, since the DLL loads once.
    add_test(NAME anvil_script_unknown_vtable_tests
        COMMAND anvil_script_tests ${CMAKE_BINARY_DIR}/plugin -- "[unknown-effect-vtable]")
    set_tests_properties(anvil_script_unknown_vtable_tests PROPERTIES SKIP_RETURN_CODE 4)
    # And on one whose block reader it does not know.
    add_test(NAME anvil_script_unknown_block_reader_tests
        COMMAND anvil_script_tests ${CMAKE_BINARY_DIR}/plugin -- "[unknown-block-reader]")
    set_tests_properties(anvil_script_unknown_block_reader_tests PROPERTIES SKIP_RETURN_CODE 4)
    # And on one whose replaced vtable slots are other functions.
    add_test(NAME anvil_script_unknown_slots_tests
        COMMAND anvil_script_tests ${CMAKE_BINARY_DIR}/plugin -- "[unknown-slots]")
    set_tests_properties(anvil_script_unknown_slots_tests PROPERTIES SKIP_RETURN_CODE 4)
    # The hello-script example on stand-ins of anvil-script's services and of
    # anvil-game.world, with its mod's scripted effects read from the mod's
    # file (tests/hello_script_tests.cpp); then as an Anvil before 1.29 has it.
    if(ANVIL_BUILD_EXAMPLES)
        add_executable(anvil_hello_script_tests tests/hello_script_tests.cpp)
        anvil_catch_test(anvil_hello_script_tests)
        target_link_libraries(anvil_hello_script_tests PRIVATE anvil_loader)
        add_dependencies(anvil_hello_script_tests hello_script)
        add_test(NAME anvil_hello_script_tests COMMAND anvil_hello_script_tests
            ${CMAKE_BINARY_DIR}/plugin/hello-script ${CMAKE_CURRENT_SOURCE_DIR}/examples/hello-script/mod)
        set_tests_properties(anvil_hello_script_tests PROPERTIES SKIP_RETURN_CODE 4)
        add_test(NAME anvil_hello_script_old_anvil_tests COMMAND anvil_hello_script_tests
            ${CMAKE_BINARY_DIR}/plugin/hello-script ${CMAKE_CURRENT_SOURCE_DIR}/examples/hello-script/mod -- "[old-anvil]")
        set_tests_properties(anvil_hello_script_old_anvil_tests PROPERTIES SKIP_RETURN_CODE 4)
        add_test(NAME anvil_hello_script_manifest
            COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/examples/hello-script)
    endif()

    # The symbols.lock of anvil-game and of every example matches its
    # symbols.toml (anvil check without --exe; the locks come from anvil check
    # --exe on the real eu4.exe), and the standard plugins translate every
    # text into every language (translations/, design §5.4).
    add_test(NAME anvil_game_symbols_lock COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/plugins/anvil-game --complete-translations)
    add_test(NAME anvil_log_throttle_symbols_lock COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/plugins/anvil-log-throttle --complete-translations)
    add_test(NAME anvil_map_symbols_lock COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/plugins/anvil-map --complete-translations)
    add_test(NAME anvil_script_symbols_lock COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/plugins/anvil-script --complete-translations)
    add_test(NAME anvil_inspector_manifest COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/plugins/anvil-inspector --complete-translations)
    add_test(NAME anvil_script_profiler_symbols_lock COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/plugins/anvil-script-profiler --complete-translations)
    add_test(NAME anvil_model_reload_symbols_lock COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/plugins/anvil-model-reload --complete-translations)
    add_test(NAME anvil_update_manifest COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/plugins/anvil-update --complete-translations)
    foreach(example hello-c hello-cpp hello-rust)
        add_test(NAME anvil_${example}_symbols_lock COMMAND anvil check ${CMAKE_CURRENT_SOURCE_DIR}/examples/${example})
    endforeach()
    # anvil load-test (design §16): the built examples load as the loader loads
    # them, against a synthetic image of their symbols, with no warning.
    if(ANVIL_BUILD_EXAMPLES)
        foreach(example hello-c hello-cpp)
            add_test(NAME anvil_load_test_${example} COMMAND anvil load-test ${CMAKE_BINARY_DIR}/plugin/${example} --strict)
        endforeach()
        add_test(NAME anvil_load_test_player_cores COMMAND anvil load-test ${CMAKE_BINARY_DIR}/plugin/player-cores
            --with ${CMAKE_BINARY_DIR}/plugin/anvil-game --with ${CMAKE_BINARY_DIR}/plugin/anvil-map --all-modules --strict)
    endif()

    # The wrapper's signature checks: each source must fail to compile with
    # the static_assert, and the compiler's note must name the symbol. The
    # targets are not part of ALL; each test builds one.
    anvil_gen_headers(wrong_headers ${CMAKE_CURRENT_SOURCE_DIR}/tests/plugins/symbols.toml
        ${CMAKE_CURRENT_BINARY_DIR}/gen/wrong-signature)
    foreach(wrong detour call)
        add_library(anvil_wrong_${wrong} STATIC EXCLUDE_FROM_ALL tests/plugins/wrong-signature/wrong_${wrong}.cpp
            ${wrong_headers})
        target_include_directories(anvil_wrong_${wrong} PRIVATE include ${CMAKE_CURRENT_BINARY_DIR}/gen/wrong-signature)
        add_test(NAME anvil_wrong_${wrong}
            COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --config $<CONFIG> --target anvil_wrong_${wrong})
    endforeach()
    set_tests_properties(anvil_wrong_detour PROPERTIES PASS_REGULAR_EXPRESSION
        "the detour does not match the signature symbols.toml declares.*sym::Types::add_one")
    set_tests_properties(anvil_wrong_call PROPERTIES PASS_REGULAR_EXPRESSION
        "the arguments do not match the signature symbols.toml declares.*sym::Types::twice")
    # Both build in this build tree: two MSBuild runs at once (ctest -j) write the same
    # .tlog files of the targets they share, and one fails with MSB3491 instead of the
    # static_assert. One at a time.
    set_tests_properties(anvil_wrong_detour anvil_wrong_call PROPERTIES RESOURCE_LOCK anvil_build_tree)

    add_test(NAME anvil_cli_version COMMAND anvil --version)
    set_tests_properties(anvil_cli_version PROPERTIES PASS_REGULAR_EXPRESSION "^anvil ${PROJECT_VERSION}[\r\n]*$")
    add_test(NAME anvil_cli_help COMMAND anvil --help)
    set_tests_properties(anvil_cli_help PROPERTIES PASS_REGULAR_EXPRESSION "Usage: anvil <command>")
    # gen, check and port without their arguments, like unknown commands, exit non-zero (2).
    add_test(NAME anvil_cli_gen COMMAND anvil gen)
    add_test(NAME anvil_cli_check COMMAND anvil check)
    add_test(NAME anvil_cli_port COMMAND anvil port)
    add_test(NAME anvil_cli_unknown COMMAND anvil frobnicate)
    set_tests_properties(anvil_cli_gen anvil_cli_check anvil_cli_port anvil_cli_unknown PROPERTIES WILL_FAIL TRUE)
endif()

# Release layout (cmake --install ... --component anvil, ADR 0026): <prefix>/version.dll (the loader),
# <prefix>/anvil/versions/<version>/ (the core, the crash helper, the standard plugins, the docs and
# manifest.txt), <prefix>/anvil/anvil.toml and anvil/plugins/README.txt. current.toml is not part of it:
# the installer writes it (and the loader, from the newest folder, when it is missing).
# anvil.exe is not part of this package; it ships with the SDK archive (component sdk).
set(ANVIL_VERSION_DEST anvil/versions/${PROJECT_VERSION})
install(TARGETS version_dll RUNTIME DESTINATION . COMPONENT anvil)
install(TARGETS anvil_core_dll RUNTIME DESTINATION ${ANVIL_VERSION_DEST} COMPONENT anvil)
install(TARGETS anvil_crash RUNTIME DESTINATION ${ANVIL_VERSION_DEST} COMPONENT anvil)
install(FILES dist/anvil.toml DESTINATION anvil COMPONENT anvil)
install(FILES dist/plugins-README.txt DESTINATION anvil/plugins RENAME README.txt COMPONENT anvil)
install(FILES $<TARGET_FILE:anvil_game> plugins/anvil-game/plugin.toml plugins/anvil-game/symbols.toml
    DESTINATION ${ANVIL_VERSION_DEST}/plugins/anvil-game COMPONENT anvil)
install(FILES $<TARGET_FILE:anvil_overlay> plugins/anvil-overlay/plugin.toml plugins/anvil-overlay/settings.toml
    plugins/anvil-overlay/whats-new.json
    DESTINATION ${ANVIL_VERSION_DEST}/plugins/anvil-overlay COMPONENT anvil)
install(FILES $<TARGET_FILE:anvil_log_throttle> plugins/anvil-log-throttle/plugin.toml
    plugins/anvil-log-throttle/symbols.toml plugins/anvil-log-throttle/settings.toml
    DESTINATION ${ANVIL_VERSION_DEST}/plugins/anvil-log-throttle COMPONENT anvil)
install(FILES $<TARGET_FILE:anvil_map> plugins/anvil-map/plugin.toml plugins/anvil-map/symbols.toml
    DESTINATION ${ANVIL_VERSION_DEST}/plugins/anvil-map COMPONENT anvil)
install(FILES $<TARGET_FILE:anvil_script> plugins/anvil-script/plugin.toml plugins/anvil-script/symbols.toml
    DESTINATION ${ANVIL_VERSION_DEST}/plugins/anvil-script COMPONENT anvil)
install(FILES $<TARGET_FILE:anvil_inspector> plugins/anvil-inspector/plugin.toml plugins/anvil-inspector/settings.toml
    DESTINATION ${ANVIL_VERSION_DEST}/plugins/anvil-inspector COMPONENT anvil)
install(FILES $<TARGET_FILE:anvil_script_profiler> plugins/anvil-script-profiler/plugin.toml
    plugins/anvil-script-profiler/symbols.toml plugins/anvil-script-profiler/settings.toml
    DESTINATION ${ANVIL_VERSION_DEST}/plugins/anvil-script-profiler COMPONENT anvil)
install(FILES $<TARGET_FILE:anvil_model_reload> plugins/anvil-model-reload/plugin.toml
    plugins/anvil-model-reload/symbols.toml plugins/anvil-model-reload/settings.toml
    DESTINATION ${ANVIL_VERSION_DEST}/plugins/anvil-model-reload COMPONENT anvil)
install(FILES $<TARGET_FILE:anvil_update_plugin> plugins/anvil-update/plugin.toml
    DESTINATION ${ANVIL_VERSION_DEST}/plugins/anvil-update COMPONENT anvil)
# Their plugin translations (design §5.4).
foreach(_standard ${ANVIL_STANDARD_PLUGINS})
    install(DIRECTORY plugins/${_standard}/translations DESTINATION ${ANVIL_VERSION_DEST}/plugins/${_standard} COMPONENT anvil)
endforeach()
install(FILES LICENSE README.md DESTINATION ${ANVIL_VERSION_DEST}/docs COMPONENT anvil)
# Third-party code compiled into version.dll: ship its license texts.
# Zydis is declared inside SafetyHook's scope; fetch its properties here.
FetchContent_GetProperties(zydis)
if(NOT zydis_SOURCE_DIR)
    message(FATAL_ERROR "Zydis sources not found (needed for its license text)")
endif()
install(FILES ${tomlplusplus_SOURCE_DIR}/LICENSE DESTINATION ${ANVIL_VERSION_DEST}/docs/third-party RENAME tomlplusplus-LICENSE.txt COMPONENT anvil)
install(FILES ${safetyhook_SOURCE_DIR}/LICENSE DESTINATION ${ANVIL_VERSION_DEST}/docs/third-party RENAME safetyhook-LICENSE.txt COMPONENT anvil)
install(FILES ${zydis_SOURCE_DIR}/LICENSE DESTINATION ${ANVIL_VERSION_DEST}/docs/third-party RENAME zydis-LICENSE.txt COMPONENT anvil)
install(FILES ${zydis_SOURCE_DIR}/dependencies/zycore/LICENSE DESTINATION ${ANVIL_VERSION_DEST}/docs/third-party RENAME zycore-LICENSE.txt COMPONENT anvil)
install(FILES ${ANVIL_OVERLAY_IMGUI_LICENSE} DESTINATION ${ANVIL_VERSION_DEST}/docs/third-party RENAME imgui-LICENSE.txt COMPONENT anvil)
# miniz is compiled into AnvilManager.exe, which ships next to version.dll.
install(FILES ${ANVIL_MINIZ_LICENSE} DESTINATION ${ANVIL_VERSION_DEST}/docs/third-party RENAME miniz-LICENSE.txt COMPONENT anvil)
# The CJK fonts are resources of anvil_overlay.dll and AnvilManager.exe (src/i18n/fonts).
install(FILES src/i18n/fonts/OFL.txt DESTINATION ${ANVIL_VERSION_DEST}/docs/third-party RENAME SourceHanSans-OFL.txt COMPONENT anvil)
# Last: the version folder's manifest.txt (docs/spec/versioned-install-v1.md §2), over what was installed.
install(CODE "set(ANVIL_MANIFEST_DIR \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${ANVIL_VERSION_DEST}\")
set(ANVIL_MANIFEST_VERSION \"${PROJECT_VERSION}\")" COMPONENT anvil)
install(SCRIPT cmake/write-version-manifest.cmake COMPONENT anvil)

# AnvilManager.exe (cmake --install ... --component manager): next to eu4.exe in
# the release zip, and a release asset of its own. Not in component anvil: the
# Manager carries that package (tools/manager).
install(TARGETS anvil_manager RUNTIME DESTINATION . COMPONENT manager)

# SDK archive (cmake --install ... --component sdk): what plugin authors fetch
# (design §16). FetchContent_MakeAvailable runs the CMakeLists.txt at its root;
# find_package(AnvilPlugin) reads cmake/. The version file lets
# find_package(AnvilPlugin 1.0) ask for a compatible release.
include(CMakePackageConfigHelpers)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/sdk/AnvilPluginConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion ARCH_INDEPENDENT)
install(FILES include/anvil/anvil_plugin.h include/anvil/anvil_panel.h include/anvil/anvil_input.h include/anvil/anvil.hpp include/anvil/anvil_symbols.hpp
    include/anvil/anvil_game.h include/anvil/anvil_map.h include/anvil/anvil_script.h include/anvil/anvil_log_throttle.h
    include/anvil/anvil_benchmark.h include/anvil/anvil_benchmark.hpp include/anvil/anvil_modset.h
    DESTINATION include/anvil COMPONENT sdk)
install(TARGETS anvil RUNTIME DESTINATION bin COMPONENT sdk)
install(FILES sdk/cmake/AnvilPluginConfig.cmake ${CMAKE_CURRENT_BINARY_DIR}/sdk/AnvilPluginConfigVersion.cmake
    DESTINATION cmake COMPONENT sdk)
# The Linux cross toolchain, so plugin repositories build with the same -DCMAKE_TOOLCHAIN_FILE.
install(DIRECTORY sdk/cmake/toolchains DESTINATION cmake COMPONENT sdk USE_SOURCE_PERMISSIONS)
install(FILES sdk/CMakeLists.txt sdk/README.md version.txt LICENSE DESTINATION . COMPONENT sdk)
# symbols.toml keeps digests, not the game's bytes (ADR 0003): the tool that turns bytes into digests.
install(FILES tools/symbols-to-digest.py DESTINATION tools COMPONENT sdk)
install(FILES ${tomlplusplus_SOURCE_DIR}/LICENSE DESTINATION third-party RENAME tomlplusplus-LICENSE.txt COMPONENT sdk)
install(FILES ${zydis_SOURCE_DIR}/LICENSE DESTINATION third-party RENAME zydis-LICENSE.txt COMPONENT sdk)
install(FILES ${zydis_SOURCE_DIR}/dependencies/zycore/LICENSE DESTINATION third-party RENAME zycore-LICENSE.txt COMPONENT sdk)
