# AUIclicker

An autoclicker for Linux, made with [AUI](https://github.com/aui-framework/aui).

![The window](screenshot.png)

- Any button of the mouse; single, double and triple clicks.
- From ten milliseconds to a minute between the clicks, chosen on a slider, with an optional random interval.
- A number of clicks, or until stopped.
- A global shortcut of the desktop: it toggles the clicker, or clicks for as long as the keys are held.
- Wayland and X11. No daemon, and no external tool to install.

# How it works

## Clicks

The application adds a mouse of its own to the system: it opens `/dev/uinput` and writes button events to it, the way
ydotool does. The compositor sees a real device, so the clicks reach every window, on Wayland and on X11 alike. The
code is in `src/platform/linux/UInputInjector.cpp`.

`/dev/uinput` belongs to root. When the user can't open it, the window offers to request the rights: the application
runs `auiclicker-uinput-helper` through `pkexec`, and the system asks for a password. The helper opens the device and
passes the descriptor back to the application through a socket, then exits. It is the only part that runs as root, and
opening the device is all it does; the application configures the device itself.

polkit runs a program without an action of its own, as this helper is, for administrators only: the password of a user
of `wheel` on Fedora, of `sudo` on Ubuntu. Another user can be given the device by a udev rule instead, and no password
is needed then:

    # /etc/udev/rules.d/60-uinput.rules
    KERNEL=="uinput", TAG+="uaccess", OPTIONS+="static_node=uinput"

`uaccess` lets the user of the active session open the device; `static_node` makes the device exist from the boot on.

## Settings

The settings are kept in `~/.local/share/io.github.alex2772.auiclicker/settings.json`. How long the button stays pressed
at every click is set only there, by `holdMs`: the window does not show it, as its default of 20 ms needs no choosing.

## Global shortcut

The shortcut is bound through the GlobalShortcuts portal of freedesktop: the keys are chosen by the user in the dialog
of the desktop, and the desktop reports the presses to the application. The application suggests Ctrl+F6.

The client of the portal is `src/platform/linux/GlobalShortcutsPortal.cpp`, made on the D-Bus support of AUI; libportal
is not used. It takes a desktop whose `xdg-desktop-portal` backend implements the interface, as GNOME, KDE Plasma and
Hyprland do. Without the portal there is no shortcut, and the clicker is started and stopped by the buttons of the
window.

The portal keeps a shortcut for the application it belongs to, and knows the application by the desktop entry the
desktop has started it from. So the application has to be started by the desktop itself: from the overview, the dash
or the application menu. Started otherwise, from a terminal, an IDE or a file manager, it has no id for the portal,
and there is no shortcut; the window says so, and offers nothing to set up.

The desktop entry has to run the application by a path the desktop can find: an absolute one, or a name from its
`PATH`. Otherwise the entry is ignored, and the application has no id again.

# Requirements

- Linux with the `uinput` module of the kernel. If there is no `/dev/uinput`, `modprobe uinput` creates it.
- `xdg-desktop-portal` with a backend that implements the GlobalShortcuts interface, for the global shortcut.
- Access to `/dev/uinput`, or `pkexec` and the password of an administrator.

# Building

A C++20 compiler, CMake, Ninja and the development packages AUI needs on Linux (the names are of Debian and Ubuntu):

    pkg-config libglew-dev zlib1g-dev libssl-dev libcrypt-dev libcurl4-openssl-dev libgtk-4-dev libadwaita-1-dev \
        libdbus-1-dev libfontconfig-dev libpulse-dev

AUI is downloaded by [AUI.Boot](https://github.com/aui-framework/aui.boot) when CMake configures the project.

```shell
cmake -B build -GNinja
cmake --build build --parallel 8
./build/bin/auiclicker
```

`auiclicker-uinput-helper` is put next to `auiclicker` and has to stay there: the application looks for it next to its
own executable.

Run this way, the application has no global shortcut. That takes the desktop entry of the application, which the
build makes as `build/auiclicker/io.github.alex2772.auiclicker.desktop`. `cmake --install` puts it next to the
application, with the path of the executable in it. For a build that stays where it is, the entry goes to the
applications of the user, with the path of the executable in it; the application is started from the overview then:

```shell
mkdir -p ~/.local/share/applications
sed "s|^Exec=.*|Exec=$(pwd)/build/bin/auiclicker|" build/auiclicker/io.github.alex2772.auiclicker.desktop \
    >~/.local/share/applications/io.github.alex2772.auiclicker.desktop
```

## AppImage

An AppImage is a single file that needs no installation: the libraries travel inside it. It takes the C library, the
libraries of X and the video driver from the system it runs on, so they have to be as new as those of the system the
image was built on.

The image is packed by AUI (`AUI_APP_PACKAGING`) from a Release build, which links nothing for remote debugging:

```shell
cmake -B build-appimage -GNinja -DCMAKE_BUILD_TYPE=Release -DAUI_APP_PACKAGING=AUI_APPIMAGE
cmake --build build-appimage --parallel 8
cpack --config build-appimage/CPackConfig.cmake -B build-appimage/artifacts
```

The image is `build-appimage/artifacts/AUIclicker.AppImage`. To make it, `linuxdeploy` is downloaded into the same
directory.

The packing is done by the script of this project, `tools/packaging/appimage-generate.cmake.in`, and not by the one
`aui_app` makes: that one leaves the helper out of the image, and loses the image itself. `CMakeLists.txt` says how.

Started by a click on the file, the image gives no global shortcut, as anything started not by the desktop. For the
shortcut, the entry of the application runs the image, and names the icon by path, since the icons of the image are
installed nowhere. The image has to stay where it is then.

```shell
mkdir -p ~/.local/share/applications
APPIMAGE=$(pwd)/build-appimage/artifacts/AUIclicker.AppImage
sed -e "s|^Exec=.*|Exec=\"$APPIMAGE\"|" \
    -e "s|^Icon=.*|Icon=$(pwd)/build-appimage/auiclicker/hicolor/256x256/apps/io.github.alex2772.auiclicker.png|" \
    build-appimage/auiclicker/io.github.alex2772.auiclicker.desktop \
    >~/.local/share/applications/io.github.alex2772.auiclicker.desktop
```

# Testing

```shell
cmake --build build --target Tests && ./build/bin/Tests
```

The tests of the shortcut talk to `tools/fake-portal` on a message bus of their own, so that no dialog is opened on the
desktop. The bus is run by `dbus-broker` or `dbus-daemon`, whichever is installed; without either, these tests are
skipped.

`UInput.CreatesRealDevice` adds a virtual mouse to the system, so it runs when it is asked to, and clicks nothing:

```shell
AUICLICKER_TEST_UINPUT=1 ./build/bin/Tests --gtest_filter=UInput.CreatesRealDevice
```

# Development

## Fake portal

`tools/fake-portal` stands in for the GlobalShortcuts portal of the desktop. The tests play the user by it. It is
just as useful when the application is run by hand or by `aui-remote`: the dialog of the real portal is never opened
then.

```shell
./build/bin/auiclicker-fake-portal --bus
```

With `--refuse`, the portal refuses to make a session, as the real one does to an application started not by the
desktop.

It prints the address of a message bus of its own and takes commands on stdin, one per line:

| Command           | What happens                                      |
|-------------------|---------------------------------------------------|
| `activate`        | The user has pressed the shortcut.                |
| `deactivate`      | The user has released the shortcut.               |
| `trigger KEYS`    | The user has chosen other keys in the portal.     |
| `restart`         | The portal has restarted, and knows no session.   |
| `hold`            | The dialog where the keys are chosen stays open.  |
| `answer`          | The dialog that is open is approved.              |
| `decline`         | The user dismisses the dialogs that follow.       |
| `approve`         | The user approves the dialogs that follow.        |
| `refuse`          | The sessions that follow are refused.             |
| `serve`           | The application is served again.                  |

The application is pointed to that bus by the address:

```shell
DBUS_SESSION_BUS_ADDRESS=<the printed address> ./build/bin/auiclicker
```

## Remote debugging

A Debug build links `aui::dev_extras`, and `aui-remote` of AUI inspects the views, clicks and types:

```shell
aui-remote cli launch build/bin/auiclicker
```

Launched by it, the application never opens the real device (`src/DebugHooks.cpp`): the clicks are counted, not made.

Never link `aui::dev_extras` into a build that is given to users. It lets anybody who can reach the application click
and type in its window.

# Project layout

| Path                   | What is there                                                             |
|------------------------|---------------------------------------------------------------------------|
| `src/AAutoclicker.*`   | The clicker: the timing, the settings and their file.                     |
| `src/MainWindow.*`     | The window.                                                               |
| `src/RootCause.h`      | The failure behind the futures it has come through.                       |
| `src/ClickSettings.h`  | The settings.                                                             |
| `src/platform/`        | What a platform provides: the global shortcut and the injector of clicks. |
| `src/platform/linux/`  | The portal client, the injector on `/dev/uinput`, the socket for the descriptor. |
| `src/DebugHooks.*`     | The hooks of `aui-remote`; Debug builds only.                             |
| `uinput-helper/`       | The part that runs as root.                                               |
| `tools/fake-portal/`   | The stand-in for the portal; tests and development only.                  |
| `tools/packaging/`     | The script that packs the AppImage.                                        |
| `tests/`               | The tests.                                                                |

# Windows

Not supported yet. Everything that depends on the platform is behind `src/platform/AGlobalShortcut.h` and
`src/platform/InputInjector.h`; a port provides the two.

# Continuous integration

GitHub Actions builds and tests the application on Linux, packs a portable archive, and makes a draft of a release when
a push to `master` changes the version in `CMakeLists.txt`. On pull requests, clang-tidy and valgrind check the code as
well.
