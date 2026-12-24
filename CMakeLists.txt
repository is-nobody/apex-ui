# CMakeLists.txt
# Implementation of CMakeLists for Sinter UI
# https://github.com/is-nobody/sinter-ui
# MIT license

cmake_minimum_required(VERSION 3.13)
project(SinterUI VERSION 27.03 LANGUAGES C CXX)

# enables gnu extensions for posix functions and statement expressions
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

# the c++ facade is c++17
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# options
option(SINTERUI_BUILD_SHARED "Build Sinter UI as a shared library instead of static" OFF)
option(SINTERUI_ENABLE_METRICS "Compile the debug instrumentation counters into the library" OFF)
option(SINTERUI_EMBED_FONT "Embed the builtin Sinter font (source/sinter-font.ttf) into the library" ON)

# platform window backend + libs
set(SINTERUI_WINDOW_SOURCES)
set(SINTERUI_PLATFORM_LIBS)

if(WIN32)
    list(APPEND SINTERUI_WINDOW_SOURCES
        source/platform/windows/ui_window_windows.c
        source/platform/windows/ui_window_windows_event.c
        source/platform/windows/ui_window_windows_clipboard.c
        source/platform/windows/ui_window_windows_filedialog.c)
    list(APPEND SINTERUI_PLATFORM_LIBS shlwapi ws2_32 ole32 shell32)
elseif(APPLE)
    list(APPEND SINTERUI_WINDOW_SOURCES
        source/platform/macos/ui_window_macos.c
        source/platform/macos/ui_window_macos_event.c
        source/platform/macos/ui_window_macos_clipboard.c
        source/platform/macos/ui_window_macos_filedialog.c)
    list(APPEND SINTERUI_PLATFORM_LIBS
        "-framework AppKit"
        "-framework Cocoa"
        "-framework CoreGraphics"
        "-framework CoreText"
        "-framework CoreFoundation"
        "-framework CoreVideo")
elseif(ANDROID)
    # android backend: native activity glue + software surface
    list(APPEND SINTERUI_WINDOW_SOURCES
        source/platform/android/ui_window_android.c
        source/platform/android/ui_window_android_event.c
        source/platform/android/ui_window_android_clipboard.c
        source/platform/android/ui_window_android_filedialog.c
        source/platform/android/ui_window_android_jni.c)
    list(APPEND SINTERUI_PLATFORM_LIBS log android)
else()
    list(APPEND SINTERUI_WINDOW_SOURCES
        source/platform/linux/ui_window_linux.c
        source/platform/linux/ui_window_linux_event.c
        source/platform/linux/ui_window_linux_clipboard.c
        source/platform/linux/ui_window_linux_filedialog.c)
    find_package(X11 REQUIRED)
    find_package(Fontconfig REQUIRED)
    list(APPEND SINTERUI_PLATFORM_LIBS
        m z dl
        X11::X11
        X11::Xext
        Fontconfig::Fontconfig)
    # xrandr exposes the mode's dot clock
    if(X11_Xrandr_FOUND)
        list(APPEND SINTERUI_PLATFORM_LIBS X11::Xrandr)
    endif()
endif()

# portable library sources (sinter_ui.c / sinter_ui.cpp are the public api)
set(SINTERUI_SOURCES
    sinter_ui.c
    sinter_ui.cpp

    source/common/sinter_ui_value.c
    source/common/ui_hash.c
    source/common/ui_arena.c
    source/common/ui_table.c

    source/core/ui_context.c
    source/core/ui_state.c
    source/core/ui_events.c
    source/core/ui_widget.c
    source/core/ui_build.c
    source/core/ui_runtime.c
    source/core/ui_metrics.c

    source/widgets/ui_input.c
    source/widgets/ui_dialog.c
    source/widgets/ui_notif.c
    source/widgets/ui_menu.c
    source/widgets/ui_menubar.c
    source/widgets/ui_context_menu.c
    source/widgets/ui_table.c
    source/widgets/ui_tree.c
    source/widgets/ui_tabs.c
    source/widgets/ui_number_input.c

    source/interaction/ui_hitgrid.c
    source/interaction/ui_damage.c
    source/interaction/ui_handle.c

    source/layout/ui_layout.c

    source/render/ui_painter.c
    source/render/ui_layer.c
    source/render/ui_render.c
    source/render/ui_icon.c
    source/render/ui_blit.c
    source/render/ui_render_dialog.c
    source/render/ui_render_notif.c
    source/render/ui_titlebar.c
    source/render/ui_text.c
    source/render/ui_font.c
    source/render/ui_font_embedded.c
    source/render/ui_font_system.c
)

# builtin font
set(SINTERUI_FONT_TTF "${CMAKE_CURRENT_SOURCE_DIR}/source/sinter-font.ttf")
set(SINTERUI_FONT_GEN "${CMAKE_CURRENT_BINARY_DIR}/generated/ui_font_data.c")

if(SINTERUI_EMBED_FONT)
    if(NOT EXISTS "${SINTERUI_FONT_TTF}")
        message(FATAL_ERROR "SINTERUI_EMBED_FONT is ON but the builtin font is missing: ${SINTERUI_FONT_TTF}")
    endif()

    # slurp the ttf as lowercase hex and measure it
    file(READ "${SINTERUI_FONT_TTF}" SINTERUI_FONT_HEX HEX)
    string(LENGTH "${SINTERUI_FONT_HEX}" SINTERUI_FONT_HEX_LEN)
    if(SINTERUI_FONT_HEX_LEN LESS 24)
        message(FATAL_ERROR "builtin font is not a usable ttf: ${SINTERUI_FONT_TTF}")
    endif()

    # hex pairs become c initializers, 32 bytes per line for a reviewable diff
    set(SINTERUI_FONT_NL "
")
    set(SINTERUI_FONT_INITIALIZER "")
    set(SINTERUI_FONT_OFF 0)
    while(SINTERUI_FONT_OFF LESS SINTERUI_FONT_HEX_LEN)
        string(SUBSTRING "${SINTERUI_FONT_HEX}" ${SINTERUI_FONT_OFF} 64 SINTERUI_FONT_CHUNK)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," SINTERUI_FONT_CHUNK "${SINTERUI_FONT_CHUNK}")
        string(APPEND SINTERUI_FONT_INITIALIZER "    ${SINTERUI_FONT_CHUNK}${SINTERUI_FONT_NL}")
        math(EXPR SINTERUI_FONT_OFF "${SINTERUI_FONT_OFF} + 64")
    endwhile()
    math(EXPR SINTERUI_FONT_BYTE_LEN "${SINTERUI_FONT_HEX_LEN} / 2")

    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/sinter_font_data.c.in"
                   "${SINTERUI_FONT_GEN}" @ONLY)

    # a changed ttf must re-run cmake and regenerate the data
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SINTERUI_FONT_TTF}")
    message(STATUS "Builtin font: embedding ${SINTERUI_FONT_BYTE_LEN} bytes from source/sinter-font.ttf")
else()
    # embedding off: empty symbols keep ui_font_load_embedded linkable
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/sinter_font_data_empty.c.in"
                   "${SINTERUI_FONT_GEN}" @ONLY)
    message(STATUS "Builtin font: not embedded (SINTERUI_EMBED_FONT=OFF)")
endif()

list(APPEND SINTERUI_SOURCES ${SINTERUI_FONT_GEN})

if(SINTERUI_BUILD_SHARED)
    add_library(sinter-ui SHARED ${SINTERUI_SOURCES} ${SINTERUI_WINDOW_SOURCES})
    set_target_properties(sinter-ui PROPERTIES SOVERSION ${PROJECT_VERSION_MAJOR})
else()
    add_library(sinter-ui STATIC ${SINTERUI_SOURCES} ${SINTERUI_WINDOW_SOURCES})
endif()

# sinter_ui.h is the public header; internal headers stay private to the library
target_include_directories(sinter-ui
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/source
        ${CMAKE_CURRENT_SOURCE_DIR}/source/common
        ${CMAKE_CURRENT_SOURCE_DIR}/source/core
        ${CMAKE_CURRENT_SOURCE_DIR}/source/widgets
        ${CMAKE_CURRENT_SOURCE_DIR}/source/interaction
        ${CMAKE_CURRENT_SOURCE_DIR}/source/layout
        ${CMAKE_CURRENT_SOURCE_DIR}/source/render
        ${CMAKE_CURRENT_SOURCE_DIR}/source/platform/linux
        ${CMAKE_CURRENT_SOURCE_DIR}/source/platform/windows
        ${CMAKE_CURRENT_SOURCE_DIR}/source/platform/macos
        ${CMAKE_CURRENT_SOURCE_DIR}/source/platform/android
)

# baseline warnings and posix compatibility
set(BASE_FLAGS -Wall -Wextra -D_DEFAULT_SOURCE)

# verbose instrumentation counters
if(SINTERUI_ENABLE_METRICS)
    target_compile_definitions(sinter-ui PRIVATE SINTERUI_ENABLE_METRICS=1)
endif()

# refresh-rate query on x11
if(NOT WIN32 AND NOT APPLE AND NOT ANDROID AND X11_Xrandr_FOUND)
    target_compile_definitions(sinter-ui PRIVATE UI_HAVE_XRANDR=1)
endif()

# applies gcc/clang-specific performance and base flags
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(sinter-ui PRIVATE
        ${BASE_FLAGS}
        $<$<CONFIG:Release>:-O3>
    )

    include(CheckIPOSupported)
    check_ipo_supported(RESULT SINTERUI_IPO_OK OUTPUT SINTERUI_IPO_ERR)
    if(SINTERUI_IPO_OK)
        set_property(TARGET sinter-ui PROPERTY
            INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    else()
        message(WARNING "IPO/LTO not supported: ${SINTERUI_IPO_ERR}")
    endif()
endif()

# windows-specific defines to suppress deprecation warnings
if(WIN32)
    target_compile_definitions(sinter-ui PRIVATE
        _WIN32_WINNT=0x0601
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
        _CRT_NONSTDC_NO_DEPRECATE
        _WINSOCK_DEPRECATED_NO_WARNINGS
    )
endif()

# threading support for background i/o workers
find_package(Threads REQUIRED)
target_link_libraries(sinter-ui PUBLIC Threads::Threads)

# platform-specific libraries
target_link_libraries(sinter-ui PUBLIC ${SINTERUI_PLATFORM_LIBS})

# strips debug symbols in release builds
if(SINTERUI_BUILD_SHARED)
    add_custom_command(TARGET sinter-ui POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E echo "Stripping $<TARGET_FILE:sinter-ui>"
        COMMAND ${CMAKE_STRIP} --strip-unneeded $<TARGET_FILE:sinter-ui>
        COMMENT "Strip $<TARGET_FILE_NAME:sinter-ui>"
        VERBATIM
    )
endif()

# install rules: public headers + the library
include(GNUInstallDirs)
install(TARGETS sinter-ui
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES sinter_ui.h sinter_ui.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

#[[
# static library
cmake -S . -B build/ -DCMAKE_BUILD_TYPE=Release
cmake --build build/ --parallel

# shared library
cmake -S . -B build/ \
    -DCMAKE_BUILD_TYPE=Release \
    -DSINTERUI_BUILD_SHARED=ON
cmake --build build/ --parallel
]]