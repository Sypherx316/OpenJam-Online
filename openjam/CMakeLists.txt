cmake_minimum_required(VERSION 3.25)
project(nbajam_ofe LANGUAGES CXX)
if(WIN32)
    enable_language(RC)  # the executable's icon, res/app.rc
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Where the already installed ReXGlue 0.13.1 SDK is (see BUILD.md). Can be changed with -DREXGLUE_SDK_DIR=...
set(REXGLUE_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/sdk" CACHE PATH "ReXGlue SDK install prefix")
if(NOT DEFINED REXGLUE_SOURCE_DIR)
    set(REXGLUE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/rexglue-src" CACHE PATH "ReXGlue 0.13.1 source tree")
endif()
list(APPEND CMAKE_PREFIX_PATH "${REXGLUE_SDK_DIR}")
find_package(rexglue 0.13.1 REQUIRED CONFIG)
# The code generator is copied by hand to <SDK>/bin (see BUILD.md).
if(WIN32)
    set_target_properties(rex::rexglue PROPERTIES IMPORTED_LOCATION "${REXGLUE_SDK_DIR}/bin/rexgluerd.exe")
else()
    set_target_properties(rex::rexglue PROPERTIES IMPORTED_LOCATION "${REXGLUE_SDK_DIR}/bin/rexgluerd"
        IMPORTED_LOCATION_RELEASE "${REXGLUE_SDK_DIR}/bin/rexgluerd")
endif()
rexglue_project(nbajam_ofe OUTPUT_DIR generated/default)
if(WIN32)
    set(NBAJAM_WIN_SOURCES res/app.rc)
    set(NBAJAM_WIN_FLAG WIN32)
endif()
add_executable(nbajam_ofe ${NBAJAM_WIN_FLAG} minimal/main.cpp minimal/stubs.cpp
    minimal/guest_base_013.cpp src/host.cpp src/null_page.cpp src/asset_fallback.cpp src/vp6_hooks.cpp minimal/ultrawide.cpp
    minimal/video_settings_013.cpp minimal/video_tab_013.cpp minimal/unpack_013.cpp
    minimal/keyboard_mouse_013.cpp minimal/controls_help_013.cpp minimal/menu_pointer_013.cpp
    minimal/gamertag_013.cpp
    ${NBAJAM_WIN_SOURCES}
    src/apt_trace.cpp src/dds_textures.cpp src/host_pad.cpp src/mod_picker.cpp
    src/mod_saves.cpp src/mod_swap.cpp src/save_migration.cpp src/online_hooks.cpp src/ia_cache.cpp
    src/friends.cpp src/session_invite.cpp
    src/voice_core.cpp src/voice.cpp)
if(WIN32)
    target_compile_definitions(nbajam_ofe PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
target_include_directories(nbajam_ofe PRIVATE compat
    "${REXGLUE_SOURCE_DIR}/thirdparty/tomlplusplus/include")
rexglue_setup_target(nbajam_ofe)
target_include_directories(nbajam_ofe PRIVATE src
    "${REXGLUE_SDK_DIR}/include")
if(WIN32)
    target_link_libraries(nbajam_ofe PRIVATE
        "${REXGLUE_SDK_DIR}/lib/SDL3rd.lib" dbghelp shell32 ole32 ws2_32 winmm)
else()
    target_link_libraries(nbajam_ofe PRIVATE "${REXGLUE_SDK_DIR}/lib/libSDL3rd.so" pthread dl)
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_target(nbajam_ofe_fix_vectors
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/fix_vector_aliasing.py" --apply
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} VERBATIM)
add_dependencies(nbajam_ofe_fix_vectors nbajam_ofe_codegen)
add_dependencies(nbajam_ofe_recompiled nbajam_ofe_fix_vectors)
