//
// The privileged half of opening /dev/uinput: runs as root (pkexec), opens the device and hands its descriptor to the
// application that has asked for it. The application configures the device itself, so nothing else is done here.
//
// Usage: auiclicker-uinput-helper SOCKET_PATH
//

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace {
constexpr auto UINPUT_PATH = "/dev/uinput";

int fail(std::string_view what) {
    std::cerr << "auiclicker-uinput-helper: " << what << ": " << std::strerror(errno) << '\n';
    return EXIT_FAILURE;
}

/**
 * @brief The user who has authenticated (PKEXEC_UID of pkexec, SUDO_UID of sudo).
 * @details
 * The descriptor is handed to that user only. A helper started by a regular user (in tests) works for that user.
 */
std::optional<uid_t> invokingUser() {
    for (const auto variable : { "PKEXEC_UID", "SUDO_UID" }) {
        if (const auto value = std::getenv(variable)) {
            if (uid_t uid = 0; std::from_chars(value, value + std::strlen(value), uid).ec == std::errc {}) {
                return uid;
            }
        }
    }
    if (geteuid() != 0) {
        return geteuid();
    }
    return std::nullopt;
}
}   // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: auiclicker-uinput-helper SOCKET_PATH\n";
        return EXIT_FAILURE;
    }
    const std::string_view socketPath = argv[1];

    const auto user = invokingUser();
    if (!user) {
        std::cerr << "auiclicker-uinput-helper: start it through pkexec\n";
        return EXIT_FAILURE;
    }

    // Root's descriptor goes to the socket of the authenticated user, to nobody else.
    struct stat status {};
    if (::stat(argv[1], &status) == -1) {
        return fail("Can't access the socket");
    }
    if (!S_ISSOCK(status.st_mode) || status.st_uid != *user) {
        std::cerr << "auiclicker-uinput-helper: the socket does not belong to the invoking user\n";
        return EXIT_FAILURE;
    }

    const int uinput = ::open(UINPUT_PATH, O_WRONLY | O_CLOEXEC);
    if (uinput == -1) {
        return fail("Can't open /dev/uinput");
    }
    const int socket = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (socket == -1) {
        return fail("Can't create a socket");
    }

    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    if (socketPath.size() >= std::size(address.sun_path)) {
        return fail("The socket path is too long");
    }
    std::ranges::copy(socketPath, address.sun_path);
    if (::connect(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == -1) {
        return fail("Can't connect to the socket");
    }

    // The descriptor travels in the control message; the payload is required but is not used.
    std::array<std::byte, 1> payload {};
    iovec vector { .iov_base = payload.data(), .iov_len = payload.size() };
    alignas(struct cmsghdr) std::array<std::byte, CMSG_SPACE(sizeof(uinput))> control {};
    msghdr message {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control.data();
    message.msg_controllen = control.size();

    const auto header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(uinput));
    std::memcpy(CMSG_DATA(header), &uinput, sizeof(uinput));

    if (::sendmsg(socket, &message, 0) == -1) {
        return fail("Can't send the descriptor");
    }
    return EXIT_SUCCESS;
}
