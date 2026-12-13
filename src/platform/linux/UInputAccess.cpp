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
#include "DescriptorSocket.h"
#include "LastError.h"
#include "UInputAccess.h"
#include "UInputInjector.h"

using namespace std::chrono_literals;

namespace {
constexpr auto LOG_TAG = "uinput";
constexpr auto UINPUT_PATH = "/dev/uinput";
constexpr std::string_view PKEXEC = "pkexec";

/**
 * @brief Exit code of pkexec when the user has dismissed the authentication.
 */
constexpr int PKEXEC_DISMISSED = 126;

/**
 * @brief How long to wait for the descriptor after the helper has exited.
 */
constexpr auto DESCRIPTOR_TIMEOUT = 3s;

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

bool canElevate() { return findExecutable(PKEXEC).hasValue() && uinputHelperPath().isRegularFileExists(); }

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
 * @brief Opens /dev/uinput with administrator rights.
 * @details
 * pkexec runs the helper, which opens the device and passes the descriptor back through a socket. The helper does
 * nothing else with its rights: the device is configured by the application itself.
 */
AFuture<_<UnixFd>> openElevated() {
    auto socket = _new<DescriptorSocket>();
    auto process = AProcess::create({
      .executable = *findExecutable(PKEXEC),
      .args = AProcess::ArgStringList { .list = { uinputHelperPath(), socket->path() } },
    });
    process->run();
    AUI_DEFER {
        // the request is cancelled while the prompt is still open: take the prompt away
        if (!process->isFinished()) {
            process->terminate();
        }
    };
    auto descriptor = receiveDescriptor(socket);

    // the helper sends the descriptor before it exits, so by the time pkexec is done the descriptor is already here
    const auto exitCode = co_await (AUI_THREADPOOL { return process->waitForExitCode(); });
    if (exitCode == PKEXEC_DISMISSED) {
        throw AException("Administrator rights were not granted");
    }
    if (exitCode != 0) {
        throw AException("The privileged helper has failed with exit code {}"_format(exitCode));
    }
    co_return co_await descriptor.withTimeout(DESCRIPTOR_TIMEOUT);
}
}   // namespace

APath uinputHelperPath() {
    // the name is a string literal already: stringized again, it would keep the quotes in the name of the file
    return AProcess::self()->getPathToExecutable().parent() / AUICLICKER_HELPER_NAME;
}

AFuture<InjectorOpenResult> openInputInjector(InjectorAccess access) {
    try {
        auto device = openDirectly();
        if (!device) {
            if (!canElevate()) {
                co_return injector::Unavailable {
                    .reason = "Opening {} requires administrator rights, but pkexec or the helper is not found"_format(
                        UINPUT_PATH),
                };
            }
            if (access == InjectorAccess::DIRECT_ONLY) {
                co_return injector::Unavailable {
                    .reason = "Opening {} requires administrator rights"_format(UINPUT_PATH), .canElevate = true
                };
            }
            device = co_await openElevated();
        }
        co_return InjectorOpenResult { AUInputInjector::create(std::move(*device)) };
    } catch (const AException& e) {
        ALogger::err(LOG_TAG) << "Can't open the virtual mouse: " << e;
        co_return injector::Unavailable { .reason = rootCauseMessage(e), .canElevate = canElevate() };
    }
}
