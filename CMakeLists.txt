# AUIclicker
cmake_minimum_required(VERSION 3.16)
project(auiclicker
        VERSION 0.1.0   # CI_PROJECT_VERSION
    )

option(BUILD_SHARED_LIBS "Build shared libs" OFF)
option(BUILD_TESTING "Build tests" ON)
option(AUIB_FORCE_PRECOMPILED "AUI.Boot: force precompiled dependencies" OFF)
option(AUIB_NO_PRECOMPILED "AUI.Boot: disable precompiled dependencies" OFF)

set(AUI_VERSION 7f573c8dc9d14518d3cbacfc2a449bb1073d8d54)

# Use AUI.Boot
include(aui.boot.cmake)

# import AUI
auib_import(aui https://github.com/aui-framework/aui
        COMPONENTS core views json dev_extras curl crypt network   # dev_extras pulls the rest in
        VERSION ${AUI_VERSION})


# Create the executable. This function automatically links all sources from the src/ folder,
# creates CMake target and places the resulting executable to bin/ folder.
aui_executable(${PROJECT_NAME})

# Link required libs
aui_link(${PROJECT_NAME} PRIVATE aui::core aui::views aui::json)

if (CMAKE_BUILD_TYPE STREQUAL "Debug")
    # remote debugging for aui-remote; never ship aui::dev_extras
    aui_link(${PROJECT_NAME} PRIVATE aui::dev_extras)
endif ()

if (BUILD_TESTING AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Stands in for the GlobalShortcuts portal of the desktop on a message bus of its own. The tests play the user by
    # it, and so does aui-remote: a development instrument, never installed.
    add_executable(auiclicker-fake-portal
            tools/fake-portal/main.cpp
            tools/fake-portal/FakeGlobalShortcutsPortal.cpp
            tools/fake-portal/PrivateSessionBus.cpp)
    set_target_properties(auiclicker-fake-portal PROPERTIES
            CXX_STANDARD 20
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    aui_link(auiclicker-fake-portal PRIVATE aui::core aui::views)
endif ()

# Compile assets
aui_compile_assets(${PROJECT_NAME})

# Enable testing
if (BUILD_TESTING)
    aui_enable_tests(${PROJECT_NAME})

    if (TARGET auiclicker-fake-portal)
        target_sources(Tests PRIVATE
                tools/fake-portal/FakeGlobalShortcutsPortal.cpp
                tools/fake-portal/PrivateSessionBus.cpp)
        target_compile_definitions(Tests PRIVATE AUICLICKER_FAKE_PORTAL=1)
    endif ()
endif ()

set(APP_ID io.github.alex2772.auiclicker)

# Setup icon, display name, etc.
aui_app(TARGET ${PROJECT_NAME}
        NAME "AUIclicker"
        VENDOR "Alex2772"
        ID ${APP_ID}
        ICON "assets/img/icon.svg")

if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT AUI_APP_PACKAGING)
    # what software centers show about the application
    configure_file("${APP_ID}.metainfo.xml.in" "${PROJECT_BINARY_DIR}/${APP_ID}.metainfo.xml" @ONLY)
    install(FILES "${PROJECT_BINARY_DIR}/${APP_ID}.metainfo.xml" DESTINATION share/metainfo)

    # The entry aui_app has made runs the application by its name. GLib ignores an entry whose program is not in
    # PATH, and so does the portal of the desktop: the application would get no shortcut. Installed, the entry says
    # the path of the application.
    install(CODE [[
        set(entry "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/share/applications/io.github.alex2772.auiclicker.desktop")
        file(READ "${entry}" text)
        string(REPLACE "Exec=auiclicker\n" "Exec=${CMAKE_INSTALL_PREFIX}/bin/auiclicker\n" text "${text}")
        file(WRITE "${entry}" "${text}")
    ]])
endif ()
