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

`/dev/uinput` belongs to root. When the user can't open it, the window offers to get the rights: the application runs
`chown` through `pkexec`, and the system asks for a password. From then on the device belongs to the user, and the
application opens and configures it itself, as it does for a user that has got the device from a udev rule. Nothing of
the application runs as root. Inside a Flatpak there is no `pkexec` to run: there the application has the command run on
the host, by `flatpak-spawn`.

polkit runs a program without an action of its own, as `chown` is here, for administrators only: the password of a user
of `wheel` on Fedora, of `sudo` on Ubuntu. The device goes back to root at the next boot, so the password is asked once
a boot. Until then every program of the user can send input, as it can with the rule below: on Wayland that is otherwise
impossible. The rule gives the device for good, and no password is needed then:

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
- Access to `/dev/uinput`, or `pkexec` and the password of an administrator: on the host, if the application is a
  Flatpak.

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

Run this way, the application has no global shortcut. That takes the desktop entry of the application, which the
build makes as `build/auiclicker/io.github.alex2772.auiclicker.desktop`. `cmake --install` puts it next to the
application, with the path of the executable in it. For a build that stays where it is, the entry goes to the
applications of the user, with the path of the executable in it; the application is started from the overview then:

```shell
mkdir -p ~/.local/share/applications
sed "s|^Exec=.*|Exec=$(pwd)/build/bin/auiclicker|" build/auiclicker/io.github.alex2772.auiclicker.desktop \
    >~/.local/share/applications/io.github.alex2772.auiclicker.desktop
```

## Flatpak

A Flatpak runs on every Linux desktop from one build, in a sandbox of its own. It takes `flatpak-builder`, the SDK of
freedesktop, and the compose tool of AppStream, which `flatpak-builder` runs for the metainfo of the application. On
Fedora the tool is an addon, `sudo appstreamcli install org.freedesktop.appstream.compose`, as `appstreamcli compose`
says when the addon is missing.

```shell
flatpak install flathub org.freedesktop.Platform//25.08 org.freedesktop.Sdk//25.08
flatpak-builder --user --force-clean --ccache --install build-flatpak io.github.alex2772.auiclicker.yml
flatpak run io.github.alex2772.auiclicker
```

Installed, the application is among the others in the overview, and the desktop knows it by its id, which is what the
global shortcut needs.

Every build builds AUI with its dependencies: AUI.Boot keeps them in the build directory, and `--force-clean` erases it.
That takes about six minutes the first time; `--ccache` keeps what the compilers have made, and a build that follows
takes about two.

The Flatpak is built in Release, without the tests, and without `aui::dev_extras`.

The application draws through X11, by XWayland on Wayland: AUI has no Wayland backend. So the manifest asks for the X11
socket itself and not for `fallback-x11`; that one hides X11 from the application on a Wayland session, and the
application dies with no display.

A bundle is one file to give the application to others. They install it by `flatpak install AUIclicker.flatpak`; the
runtime is taken from Flathub. To build the bundle instead of installing:

```shell
flatpak-builder --user --force-clean --ccache --repo=build-flatpak-repo build-flatpak \
    io.github.alex2772.auiclicker.yml
flatpak build-bundle build-flatpak-repo AUIclicker.flatpak io.github.alex2772.auiclicker \
    --runtime-repo=https://flathub.org/repo/flathub.flatpakrepo
```

The sandbox changes two things for the application:

- `/dev/uinput` is visible inside it (`--device=all`; Flatpak has no narrower value for the device), but the rights to
  the device are not given by that. Nothing can be run with the rights of an administrator inside a Flatpak, so
  "Grant access" has `pkexec chown` run on the host: `flatpak-spawn --host` passes the command to the helper of Flatpak.
  The helper listens on `org.freedesktop.Flatpak`, and the manifest lets the application talk to it. By that name
  whatever runs in the sandbox can run anything outside it, as the user: as a sandbox, such a Flatpak keeps nothing.
  The udev rule above is the way without a password and without that name.
- The application has a home of its own, `~/.var/app/io.github.alex2772.auiclicker`, where its settings are in
  `data/io.github.alex2772.auiclicker/settings.json`, apart from the settings of a build that is not a Flatpak.

The manifest builds the sources of this directory and lets AUI.Boot fetch AUI and its dependencies when CMake
configures the project, with the network on for the build (`--share=network`). That is good for a build of your own;
Flathub does not take a build that fetches what it builds. For Flathub, every source AUI.Boot fetches has to become a
module of the manifest. The name `org.freedesktop.Flatpak` is a way out of the sandbox, which Flathub reviews strictly.

# Testing

```shell
cmake --build build --target Tests && ./build/bin/Tests
```

The tests and the fake portal are built unless CMake is given `-DBUILD_TESTING=OFF`, which is how the Flatpak is built.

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
| `src/Choice.h`         | A radio button bound to a value of a property.                            |
| `src/platform/`        | What a platform provides: the global shortcut and the injector of clicks. |
| `src/platform/linux/`  | The portal client, and the injector on `/dev/uinput` with the way to get its rights. |
| `src/DebugHooks.*`     | The hooks of `aui-remote`; Debug builds only.                             |
| `tools/fake-portal/`   | The stand-in for the portal; tests and development only.                  |
| `tests/`               | The tests.                                                                |

`io.github.alex2772.auiclicker.yml` at the root is the manifest of the Flatpak, and
`io.github.alex2772.auiclicker.metainfo.xml.in` is what software centers show about the application.

# Windows

Not supported yet. Everything that depends on the platform is behind `src/platform/AGlobalShortcut.h` and
`src/platform/InputInjector.h`; a port provides the two.

# Continuous integration

GitHub Actions builds and tests the application on Linux, makes the bundle of the Flatpak, and, on a push to `master`,
makes a draft of a release with it, named by the version in `CMakeLists.txt`. On pull requests, clang-tidy and valgrind
check the code as well.
