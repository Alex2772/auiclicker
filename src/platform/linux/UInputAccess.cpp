#include "../InputInjector.h"

#include <fcntl.h>
#include <unistd.h>

#include <cstdlib>
#include <string_view>

#include <AUI/IO/APath.h>
#include <AUI/Logging/ALogger.h>
#include <AUI/Platform/AProcess.h>
#include <AUI/Util/kAUI.h>

#include "../../RootCause.h"
#include "LastError.h"
#include "UInputInjector.h"

namespace {
constexpr auto LOG_TAG = "uinput";
constexpr auto UINPUT_PATH = "/dev/uinput";
constexpr std::string_view PKEXEC = "pkexec";
constexpr std::string_view CHOWN = "chown";

/**
 * @brief Exit code of pkexec when the user has dismissed the authentication.
 */
constexpr int PKEXEC_DISMISSED = 126;

/**
 * @brief Exit code of pkexec when it could not ask at all: there is nobody to ask for the password, or it is refused.
 */
constexpr int PKEXEC_NOT_AUTHORIZED = 127;

/**
 * @brief Looks the executable up in PATH.
 */
AOptional<APath> findExecutable(AStringView name) {
    const auto path = std::getenv("PATH");
    for (const auto& directory : AString(path ? path : "").split(':')) {
        if (directory.empty()) {
            continue;
        }
        const auto candidate = APath(directory) / name;
        if (candidate.isRegularFileExists() && ::access(candidate.toStdString().c_str(), X_OK) == 0) {
            return candidate;
        }
    }
    return std::nullopt;
}

/**
 * @brief Why the administrator rights can't be asked for; empty when they can be.
 * @details
 * Nothing can be run with the rights of an administrator inside a Flatpak. There the device is given to the user by a
 * udev rule.
 */
AOptional<injector::Unavailable> noWayToElevate() {
    if (std::getenv("FLATPAK_ID")) {
        return injector::Unavailable {
            .reason =
                "Opening {} requires administrator rights, and a Flatpak can't get them: the device has to be "
                "given to your user by a udev rule, as the README of AUIclicker says"_format(UINPUT_PATH),
        };
    }
    if (findExecutable(PKEXEC) && findExecutable(CHOWN)) {
        return std::nullopt;
    }
    return injector::Unavailable {
        .reason = "Opening {} requires administrator rights, but pkexec or chown is not found"_format(UINPUT_PATH),
    };
}

bool canElevate() { return !noWayToElevate().hasValue(); }

/**
 * @brief Opens /dev/uinput as is; nullptr if the rights are missing.
 * @throws AException the device is missing or can't be opened for another reason.
 */
_<UnixFd> openDirectly() {
    UnixFd fd { ::open(UINPUT_PATH, O_WRONLY | O_CLOEXEC | O_NONBLOCK) };
    if (fd) {
        return _new<UnixFd>(std::move(fd));
    }
    if (errno == EACCES || errno == EPERM) {
        return nullptr;
    }
    failWithLastError("Failed to open {}"_format(UINPUT_PATH));
}

/**
 * @brief Makes /dev/uinput belong to this user, so that the application opens it as is.
 * @details
 * pkexec runs chown. That is all that is done with the administrator rights: the device is opened and configured by
 * the application itself, the way it is done when the user has got the device from a udev rule. The device stays with
 * the user until the next boot: taking it back would ask for the password again.
 */
AFuture<> giveDeviceToUser() {
    auto process = AProcess::create({
      .executable = *findExecutable(PKEXEC),
      .args = AProcess::ArgStringList { .list = { *findExecutable(CHOWN), AString::number(getuid()), UINPUT_PATH } },
    });
    process->run();
    AUI_DEFER {
        // the request is cancelled while the prompt is still open: take the prompt away
        if (!process->isFinished()) {
            process->terminate();
        }
    };
    const auto exitCode = co_await (AUI_THREADPOOL { return process->waitForExitCode(); });
    if (exitCode == PKEXEC_DISMISSED) {
        throw AException("Administrator rights were not granted");
    }
    if (exitCode == PKEXEC_NOT_AUTHORIZED) {
        throw AException(
            "The administrator rights could not be requested: there is nobody to ask for the password, or "
            "this user is not allowed to");
    }
    if (exitCode != 0) {
        throw AException(
            "{} could not be given to this user: chown has exited with code {}"_format(UINPUT_PATH, exitCode));
    }
}
}   // namespace

AFuture<InjectorOpenResult> openInputInjector(InjectorAccess access) {
    try {
        auto device = openDirectly();
        if (!device) {
            if (const auto blocked = noWayToElevate()) {
                co_return *blocked;
            }
            if (access == InjectorAccess::DIRECT_ONLY) {
                co_return injector::Unavailable {
                    .reason = "Opening {} requires administrator rights"_format(UINPUT_PATH), .canElevate = true
                };
            }
            co_await giveDeviceToUser();
            // the device belongs to the user now, so it is opened the way it is opened when nothing had to be granted
            device = openDirectly();
            if (!device) {
                throw AException(
                    "{} is still closed to this user after the administrator rights were granted"_format(UINPUT_PATH));
            }
        }
        co_return InjectorOpenResult { AUInputInjector::create(std::move(*device)) };
    } catch (const AException& e) {
        ALogger::err(LOG_TAG) << "Can't open the virtual mouse: " << e;
        co_return injector::Unavailable { .reason = rootCauseMessage(e), .canElevate = canElevate() };
    }
}
