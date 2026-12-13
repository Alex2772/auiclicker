# AUIclicker
cmake_minimum_required(VERSION 3.16)
project(auiclicker
        VERSION 0.1.0   # CI_PROJECT_VERSION
    )

option(BUILD_SHARED_LIBS "Build shared libs" OFF)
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

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The only code that runs with administrator rights: opens /dev/uinput and passes the descriptor to the application
    # that requested it. The application finds it next to its own executable.
    add_executable(auiclicker-uinput-helper uinput-helper/main.cpp)
    # next to the application, where the application looks for it
    set_target_properties(auiclicker-uinput-helper PROPERTIES
            CXX_STANDARD 20
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    target_link_options(auiclicker-uinput-helper PRIVATE -static-libstdc++ -static-libgcc)
    install(TARGETS auiclicker-uinput-helper RUNTIME DESTINATION bin)

    target_compile_definitions(${PROJECT_NAME}
            PRIVATE AUICLICKER_HELPER_NAME="$<TARGET_FILE_NAME:auiclicker-uinput-helper>")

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
else ()
    target_compile_definitions(${PROJECT_NAME} PRIVATE AUICLICKER_HELPER_NAME="")
endif ()

# Compile assets
aui_compile_assets(${PROJECT_NAME})

# Enable testing
aui_enable_tests(${PROJECT_NAME})

if (TARGET auiclicker-uinput-helper)
    target_compile_definitions(Tests PRIVATE
            AUICLICKER_HELPER_PATH="$<TARGET_FILE:auiclicker-uinput-helper>"
            AUICLICKER_HELPER_NAME="$<TARGET_FILE_NAME:auiclicker-uinput-helper>")
    add_dependencies(Tests auiclicker-uinput-helper)
endif ()

if (TARGET auiclicker-fake-portal)
    target_sources(Tests PRIVATE
            tools/fake-portal/FakeGlobalShortcutsPortal.cpp
            tools/fake-portal/PrivateSessionBus.cpp)
    target_compile_definitions(Tests PRIVATE AUICLICKER_FAKE_PORTAL=1)
endif ()

set(APP_ID io.github.alex2772.auiclicker)

# Setup icon, display name, etc. CPack is included below, by this file: its config takes the variables as they are at
# that moment, and the script of the AppImage is replaced in between.
aui_app(TARGET ${PROJECT_NAME}
        NAME "AUIclicker"
        VENDOR "Alex2772"
        ID ${APP_ID}
        ICON "assets/img/icon.svg"
        NO_INCLUDE_CPACK
)

if (AUI_APPIMAGE_ENABLED)
    # The script aui_app makes deploys the executable alone, and tells linuxdeploy the image by a relative name: the
    # image is made in the directory linuxdeploy is extracted to, and is gone with it. This one takes the helper
    # along, names the image by an absolute path, and makes .DirIcon of a PNG, the only icon appimagetool accepts
    # at the root.
    set(APP_BUILD_FILES "${PROJECT_BINARY_DIR}/${PROJECT_NAME}")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/packaging/executables.cmake" CONTENT [=[
set(APPLICATION "$<TARGET_FILE:auiclicker>")
set(HELPER "$<TARGET_FILE:auiclicker-uinput-helper>")
]=])
    configure_file(tools/packaging/appimage-generate.cmake.in
            "${CMAKE_CURRENT_BINARY_DIR}/packaging/appimage-generate.cmake" @ONLY)
    set(CPACK_EXTERNAL_PACKAGE_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/packaging/appimage-generate.cmake")
endif ()

include(CPack)

if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT AUI_APP_PACKAGING)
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
