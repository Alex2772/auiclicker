#include "PrivateSessionBus.h"

#include <dbus/dbus.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <AUI/IO/AFileOutputStream.h>
#include <AUI/Thread/AThread.h>
#include <AUI/Util/kAUI.h>
#include <AUI/Util/ARandom.h>

#include "../../src/platform/linux/LastError.h"

using namespace std::chrono_literals;

namespace {
/**
 * @brief How long the broker has to answer.
 */
constexpr auto BROKER_TIMEOUT = 5s;

/**
 * @brief How long the broker has to stop, and the supervisor of it after that; in the milliseconds expired() counts.
 */
constexpr auto STOP_TIMEOUT = 2000ms;

/**
 * @brief The brokers found on the systems, the preferred one first.
 */
struct Broker {
    std::string_view executable;

    /**
     * @brief The broker takes the listening socket of this process over, the way systemd passes it (socket activation).
     * @details
     * Otherwise the broker listens by its config file, and no socket is created here.
     */
    bool socketActivation;
};

constexpr std::array BROKERS {
    Broker { .executable = "dbus-broker-launch", .socketActivation = true },
    Broker { .executable = "dbus-daemon", .socketActivation = false },
};

/**
 * @brief Everything is allowed on the bus: it is private, and no service is activated by it, whatever name is asked
 * for. With the default config, a name such as the portal's would start the real portal of the desktop.
 * @details
 * `{}` takes the `<listen>` element, unless the socket is passed to the broker instead.
 */
constexpr std::string_view CONFIG_TEMPLATE =
    R"(<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>session</type>{}
  <policy context="default">
    <allow send_destination="*"/>
    <allow receive_sender="*"/>
    <allow own="*"/>
  </policy>
</busconfig>
)";

/**
 * @brief The descriptor number of the socket passed by systemd socket activation.
 */
constexpr int INHERITED_SOCKET = 3;

AOptional<APath> findExecutable(std::string_view name) {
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
 * @brief Waits until the broker accepts connections and registers them.
 * @param supervisor the process the broker is started by: it exits as soon as the broker does.
 * @details
 * A broker that listens by its config makes its socket after it has started, so there may be no message bus at the
 * first attempt: the attempts go on until the broker has had its time.
 */
void waitUntilRunning(const AString& address, int supervisor) {
    const auto deadline = std::chrono::steady_clock::now() + BROKER_TIMEOUT;
    const auto isOver = [&] {
        if (::waitpid(supervisor, nullptr, WNOHANG) == supervisor) {
            throw AException("The message broker has failed to start");
        }
        return std::chrono::steady_clock::now() > deadline;
    };
    for (;;) {
        DBusError error {};
        dbus_error_init(&error);
        AUI_DEFER { dbus_error_free(&error); };
        const auto connection = aui::ptr::manage_unique(
            dbus_connection_open_private(address.toStdString().c_str(), &error), [](DBusConnection* connection) {
                dbus_connection_close(connection);
                dbus_connection_unref(connection);
            });
        if (!connection) {
            const AString failure { dbus_error_is_set(&error) ? error.message : "no details from libdbus" };
            dbus_error_free(&error);
            if (isOver()) {
                throw AException("The message broker has not started in time: {}"_format(failure));
            }
            AThread::sleep(10ms);
            continue;
        }

        // the socket is not watched by anybody yet, so libdbus does the I/O of these calls by itself
        while (!dbus_connection_get_is_connected(connection.get())) {
            if (isOver()) {
                throw AException("The message broker has not started in time");
            }
            dbus_connection_read_write(connection.get(), 20);
        }
        if (!dbus_bus_register(connection.get(), &error)) {
            throw AException("The message broker does not register connections: {}"_format(error.message));
        }
        return;
    }
}

/**
 * @brief Writes a number as decimal digits; safe to call between fork and exec.
 */
void writeNumber(char* first, long number) {
    char reversed[24];
    auto size = 0;
    do {
        reversed[size++] = static_cast<char>('0' + number % 10);
        number /= 10;
    } while (number > 0);
    while (size > 0) {
        *first++ = reversed[--size];
    }
    *first = '\0';
}

/**
 * @return whether `milliseconds` have passed since `start`.
 */
bool expired(const timespec& start, long milliseconds) {
    timespec now {};
    ::clock_gettime(CLOCK_MONOTONIC, &now);
    return (now.tv_sec - start.tv_sec) * 1'000L + (now.tv_nsec - start.tv_nsec) / 1'000'000L >= milliseconds;
}

/**
 * @brief Signals the broker; safe to call between fork and exec.
 * @details
 * The broker is a process group of its own, to go together with whatever it starts, but makes the group a moment after
 * it has started: until then it is signalled by its number.
 */
void signalBroker(int broker, int signal) {
    if (::kill(-broker, signal) == -1 && errno == ESRCH) {
        ::kill(broker, signal);
    }
}

/**
 * @brief The process between the owner of the bus and the broker: takes everything of the bus away when the owner is
 * gone, however it is gone.
 * @details
 * The brokers pay no attention to the death of their parent, so a crash or a SIGKILL of the owner would leave the bus
 * running for good. The supervisor learns about it from a pipe nobody writes to: the kernel closes the pipe when the
 * last owner of the other end, the owner of the bus, is gone. The supervisor exits by itself as soon as the broker
 * does, so the owner can tell a broker that has failed to start.
 * @param ownedByOwner the read end of that pipe.
 * @param broker the broker: started by this very process, so that it is its heir; it is a process group of its own.
 * @param listener the socket the broker has taken over.
 * @param configPath the config of the bus.
 * @param socketPath the socket of the bus.
 */
[[noreturn]]
void supervise(int ownedByOwner, int broker, int listener, const char* configPath, const char* socketPath) {
    ::close(listener);
    for (;;) {
        pollfd pipe { .fd = ownedByOwner, .events = POLLIN };
        if (::poll(&pipe, 1, 100) > 0) {
            break;   // anything on a pipe nobody writes to means the owner is gone
        }
        if (::waitpid(broker, nullptr, WNOHANG) == broker) {
            _exit(EXIT_FAILURE);
        }
    }

    signalBroker(broker, SIGTERM);
    timespec stopRequested {};
    ::clock_gettime(CLOCK_MONOTONIC, &stopRequested);
    while (::waitpid(broker, nullptr, WNOHANG) != broker && !expired(stopRequested, STOP_TIMEOUT.count())) {
        ::sleep(1);   // a whole second is fine: the broker is on its way out anyway
    }
    signalBroker(broker, SIGKILL);
    while (::waitpid(broker, nullptr, 0) == -1 && errno == EINTR) {
    }
    ::unlink(configPath);
    ::unlink(socketPath);
    _exit(EXIT_SUCCESS);
}

/**
 * @brief The broker, started by a supervisor of its own.
 */
struct Processes {
    int supervisor = -1;

    /**
     * @brief What the supervisor waits for: closed by the kernel when this process is gone.
     */
    UnixFd exitSignal;
};

/**
 * @brief Everything the broker and the supervisor need is prepared here: between fork and exec, other threads of the
 * process are frozen in an unknown state, so nothing that locks or allocates is allowed there.
 * @param program the executable of the broker.
 * @param fd the listening socket, for the broker that takes it over.
 */
Processes start(const Broker& broker, const APath& program, const APath& configPath, const APath& socketPath, int fd) {
    const auto programPath = program.toStdString();
    const auto config = configPath.toStdString();
    const auto socket = socketPath.toStdString();
    std::vector<const char*> arguments { programPath.c_str(), "--config-file", config.c_str() };
    if (broker.socketActivation) {
        arguments.insert(arguments.end(), { "--scope", "user" });
    } else {
        arguments.insert(arguments.end(), { "--nofork", "--nopidfile" });
    }
    arguments.push_back(nullptr);

    std::vector<std::string> variables { "LISTEN_FDS=1", "LISTEN_FDNAMES=bus" };
    for (const auto* const* variable = environ; *variable != nullptr; ++variable) {
        // what this process has inherited is not for the broker
        if (!std::string_view(*variable).starts_with("LISTEN_")) {
            variables.emplace_back(*variable);
        }
    }
    char listenPid[32] = "LISTEN_PID=";   // the number is written by the broker: only it knows its pid
    std::vector<const char*> environment;
    for (const auto& variable : variables) {
        environment.push_back(variable.c_str());
    }
    environment.push_back(listenPid);
    environment.push_back(nullptr);

    int pipeEnds[2];
    if (::pipe(pipeEnds) == -1) {
        failWithLastError("Can't make a pipe for the supervisor of the message broker");
    }
    const auto supervisor = ::fork();
    if (supervisor == 0) {
        ::close(pipeEnds[1]);
        const auto brokerProcess = ::fork();
        if (brokerProcess == 0) {
            ::close(pipeEnds[0]);
            ::setpgid(0, 0);   // a group of its own, together with whatever it starts: taken away in one go
            if (broker.socketActivation) {
                if (::dup2(fd, INHERITED_SOCKET) == -1) {
                    _exit(EXIT_FAILURE);
                }
                // dup2 keeps the flag when both descriptors are the same number, and the broker needs the socket
                ::fcntl(INHERITED_SOCKET, F_SETFD, 0);
                writeNumber(listenPid + std::strlen(listenPid), ::getpid());
            }
            ::execve(
                arguments[0], const_cast<char* const*>(arguments.data()), const_cast<char* const*>(environment.data()));
            _exit(EXIT_FAILURE);
        }
        if (brokerProcess == -1) {
            _exit(EXIT_FAILURE);
        }
        supervise(pipeEnds[0], brokerProcess, fd, config.c_str(), socket.c_str());
    }
    ::close(pipeEnds[0]);
    if (supervisor == -1) {
        ::close(pipeEnds[1]);
        failWithLastError("Can't start the message broker");
    }
    return Processes { .supervisor = supervisor, .exitSignal = UnixFd { pipeEnds[1] } };
}

/**
 * @brief Waits until the process is over, killing it if it is in no hurry.
 */
void reap(int process) {
    timespec waiting {};
    ::clock_gettime(CLOCK_MONOTONIC, &waiting);
    while (::waitpid(process, nullptr, WNOHANG) == 0) {
        if (expired(waiting, (2 * STOP_TIMEOUT).count())) {
            ::kill(process, SIGKILL);
            ::waitpid(process, nullptr, 0);
            return;
        }
        AThread::sleep(10ms);
    }
}
}   // namespace

APrivateSessionBus::APrivateSessionBus() {
    try {
        const auto broker = std::ranges::find_if(BROKERS, [](const Broker& candidate) {
            return findExecutable(candidate.executable).hasValue();
        });
        if (broker == BROKERS.end()) {
            throw AException("Neither dbus-broker-launch nor dbus-daemon is found in PATH");
        }
        const auto executable = *findExecutable(broker->executable);

        const auto runtimeDir = std::getenv("XDG_RUNTIME_DIR");
        const auto id = ARandom().nextUuid().toString();
        const APath directory = runtimeDir ? APath(runtimeDir) : APath::processTemporaryDir();
        mSocketPath = directory / "auiclicker-bus-{}.sock"_format(id);
        mConfigPath = directory / "auiclicker-bus-{}.conf"_format(id);
        if (mSocketPath.length() >= std::size(sockaddr_un {}.sun_path)) {
            throw AException("The socket path is too long: {}"_format(mSocketPath));
        }
        mAddress = "unix:path={}"_format(mSocketPath);

        // the broker listens here and nowhere else: the services of the desktop can't be activated through it
        const auto listen = broker->socketActivation ? AString {} : "\n  <listen>{}</listen>"_format(mAddress);
        {
            AFileOutputStream config(mConfigPath);
            const auto text = AString(CONFIG_TEMPLATE).replaceAll("{}", listen).toStdString();
            config.write(text.data(), text.length());
        }

        UnixFd listener;
        if (broker->socketActivation) {
            listener = UnixFd { ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0) };
            if (!listener) {
                failWithLastError("Can't create the socket of the message bus");
            }
            sockaddr_un socketAddress {};
            socketAddress.sun_family = AF_UNIX;
            const auto path = mSocketPath.toStdString();
            std::ranges::copy_n(path.begin(), path.length(), socketAddress.sun_path);
            if (::bind(listener.handle(), reinterpret_cast<const sockaddr*>(&socketAddress), sizeof(socketAddress)) ==
                -1) {
                failWithLastError("Can't bind the socket of the message bus");
            }
            if (::listen(listener.handle(), 16) == -1) {
                failWithLastError("Can't listen on the socket of the message bus");
            }
        }

        auto processes = start(*broker, executable, mConfigPath, mSocketPath, listener.handle());
        mSupervisor = processes.supervisor;
        mExitSignal = std::move(processes.exitSignal);
        listener.reset();

        waitUntilRunning(mAddress, mSupervisor);
    } catch (...) {
        stop();
        throw;
    }
}

APrivateSessionBus::~APrivateSessionBus() { stop(); }

void APrivateSessionBus::stop() {
    // closed: the supervisor takes the broker away and exits
    mExitSignal.reset();
    if (mSupervisor != -1) {
        reap(mSupervisor);
        mSupervisor = -1;
    }
    if (mConfigPath.exists()) {
        mConfigPath.removeFile();
    }
    if (mSocketPath.exists()) {   // left behind by a broker with socket activation
        mSocketPath.removeFile();
    }
}
