//
// Stands in for the GlobalShortcuts portal of the desktop, for the tests and for aui-remote: the application talks to
// it instead of the real portal, so no dialog opens on the screen of the user.
//
// Usage: auiclicker-fake-portal [--bus] [--decline] [--refuse] [--trigger=KEYS]
//
//   --bus           runs a message bus of its own and prints the address of it: DBUS_SESSION_BUS_ADDRESS=...
//   --decline       answers every request with "cancelled", as if the user has dismissed the dialog
//   --refuse        refuses to make a session, as the real portal does to an application the desktop has not started
//   --trigger=KEYS  the keys to report as chosen; by default, the keys the application has asked for
//
// The commands come from a pipe on stdin, one per line:
//   activate        the user has pressed the shortcut
//   deactivate      the user has released the shortcut
//   trigger KEYS    the user has chosen other keys in the portal
//   restart         the portal has restarted
//   hold            the dialog where the keys are chosen stays open: the application keeps waiting
//   answer          the dialog that is open is approved, and the following ones are answered right away again
//   decline         the user dismisses the following dialogs
//   approve         the user approves the following dialogs
//   refuse          the following sessions are refused, as to an application the desktop has not started
//   serve           the application is served again
//

#include <unistd.h>

#include <cstdlib>
#include <iostream>
#include <string_view>

#include <AUI/Thread/AEventLoop.h>
#include <AUI/Thread/AThread.h>

#include "FakeGlobalShortcutsPortal.h"
#include "PrivateSessionBus.h"

namespace {
constexpr std::string_view USAGE = "usage: auiclicker-fake-portal [--bus] [--decline] [--refuse] [--trigger=KEYS]\n";
constexpr std::string_view TRIGGER_COMMAND = "trigger ";

void runCommand(AFakeGlobalShortcutsPortal& portal, const AString& line) {
    try {
        if (line == "activate") {
            portal.activate();
        } else if (line == "deactivate") {
            portal.deactivate();
        } else if (line == "restart") {
            portal.restart();
        } else if (line == "hold") {
            portal.leaveDialogOpen(true);
        } else if (line == "answer") {
            portal.leaveDialogOpen(false);
        } else if (line == "decline") {
            portal.decline(true);
        } else if (line == "approve") {
            portal.decline(false);
        } else if (line == "refuse") {
            portal.refuseSessions(true);
        } else if (line == "serve") {
            portal.refuseSessions(false);
        } else if (line.startsWith(TRIGGER_COMMAND)) {
            portal.chooseTrigger(line.substr(TRIGGER_COMMAND.length()));
        } else {
            std::cerr << "auiclicker-fake-portal: unknown command: " << line.toStdString() << '\n';
        }
    } catch (const AException& e) {
        std::cerr << "auiclicker-fake-portal: " << line.toStdString() << ": " << e.getMessage().toStdString() << '\n';
    }
}

/**
 * @brief Does what the script behind stdin says, until stdin is closed.
 * @details
 * Runs on a thread of its own with a plain blocking read: stdin may be anything, even a file.
 */
void followCommands(AFakeGlobalShortcutsPortal& portal) {
    AString line;
    for (char next;;) {
        if (::read(STDIN_FILENO, &next, 1) != 1) {
            return;   // there is no script, or it is over
        }
        if (next == '\n') {
            runCommand(portal, line);
            line = {};
        } else {
            line += next;
        }
    }
}
}   // namespace

int main(int argc, char** argv) {
    AFakeGlobalShortcutsPortal::Options options;
    bool ownBus = false;
    bool refuse = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--bus") {
            ownBus = true;
        } else if (argument == "--decline") {
            options.decline = true;
        } else if (argument == "--refuse") {
            refuse = true;
        } else if (argument.starts_with("--trigger=")) {
            options.trigger = AString(argument.substr(std::size("--trigger=")));
        } else {
            std::cerr << USAGE;
            return EXIT_FAILURE;
        }
    }

    try {
        AOptional<APrivateSessionBus> bus;
        const auto inherited = std::getenv("DBUS_SESSION_BUS_ADDRESS");
        AString address = inherited ? inherited : "";
        if (ownBus) {
            bus.emplace();
            address = AString(bus->address());
        }
        if (address.empty()) {
            std::cerr << "auiclicker-fake-portal: there is no session bus; run with --bus\n";
            return EXIT_FAILURE;
        }
        AFakeGlobalShortcutsPortal portal(options);
        portal.refuseSessions(refuse);
        portal.start(address);

        // the script learns the bus from here; the applications learn it by DBUS_SESSION_BUS_ADDRESS
        std::cout << "DBUS_SESSION_BUS_ADDRESS=" << address.toStdString() << std::endl;

        const auto commands = _new<AThread>([&portal] { followCommands(portal); });
        commands->start();
        AEventLoop loop;
        IEventLoop::Handle handle(&loop);
        loop.loop();
        return EXIT_SUCCESS;
    } catch (const AException& e) {
        std::cerr << "auiclicker-fake-portal: " << e.getMessage().toStdString() << '\n';
        return EXIT_FAILURE;
    }
}
