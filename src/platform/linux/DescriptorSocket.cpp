#include "DescriptorSocket.h"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

#include <AUI/Platform/unix/UnixIoThread.h>
#include <AUI/Util/ARandom.h>
#include <AUI/Util/kAUI.h>

#include "LastError.h"

namespace {
/**
 * @brief Accepts a connection, making sure it belongs to root (pkexec) or to the user.
 */
UnixFd acceptTrusted(int listeningSocket) {
    UnixFd connection { ::accept4(listeningSocket, nullptr, nullptr, SOCK_CLOEXEC) };
    if (!connection) {
        failWithLastError("Failed to accept the helper connection");
    }
    ucred credentials {};
    auto credentialsSize = static_cast<socklen_t>(sizeof(credentials));
    if (::getsockopt(connection.handle(), SOL_SOCKET, SO_PEERCRED, &credentials, &credentialsSize) == -1) {
        failWithLastError("Failed to check the helper");
    }
    if (credentials.uid != 0 && credentials.uid != geteuid()) {
        throw AException("A process of another user has connected to the descriptor socket");
    }
    return connection;
}

/**
 * @brief Takes the descriptor the helper has sent over the connection.
 */
UnixFd receiveFileDescriptor(int connection) {
    alignas(struct cmsghdr) std::array<std::byte, CMSG_SPACE(sizeof(int))> control {};
    std::array<std::byte, 1> payload {};
    iovec vector { .iov_base = payload.data(), .iov_len = payload.size() };
    msghdr message {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control.data();
    message.msg_controllen = control.size();

    if (::recvmsg(connection, &message, MSG_CMSG_CLOEXEC) <= 0) {
        failWithLastError("Failed to receive the descriptor");
    }
    const auto header = CMSG_FIRSTHDR(&message);
    if (header == nullptr || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS) {
        throw AException("The helper has sent no descriptor");
    }
    int fd = 0;
    std::memcpy(&fd, CMSG_DATA(header), sizeof(fd));
    return UnixFd { fd };
}
}   // namespace

DescriptorSocket::DescriptorSocket() {
    mSocket = UnixFd { ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0) };
    if (!mSocket) {
        failWithLastError("Failed to create a socket");
    }
    const auto runtimeDir = std::getenv("XDG_RUNTIME_DIR");
    mPath = (runtimeDir ? APath(runtimeDir) : APath::processTemporaryDir()) /
            "auiclicker-{}.sock"_format(ARandom().nextUuid().toString());
    if (mPath.length() >= std::size(sockaddr_un {}.sun_path)) {
        throw AException("Socket path is too long: {}"_format(mPath));
    }

    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    std::copy_n(mPath.toStdString().begin(), mPath.length(), address.sun_path);
    if (::bind(mSocket.handle(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == -1) {
        failWithLastError("Failed to bind the socket {}"_format(mPath));
    }
    if (::listen(mSocket.handle(), 1) == -1) {
        failWithLastError("Failed to listen on the socket {}"_format(mPath));
    }
}

DescriptorSocket::~DescriptorSocket() { ::unlink(mPath.toStdString().c_str()); }

AFuture<_<UnixFd>> receiveDescriptor(_<DescriptorSocket> socket) {
    co_await UnixIoThread::inst().waitForEvent(socket->handle(), UnixPollEvent::IN);
    auto connection = _new<UnixFd>(acceptTrusted(socket->handle()));
    co_await UnixIoThread::inst().waitForEvent(connection->handle(), UnixPollEvent::IN);
    co_return _new<UnixFd>(receiveFileDescriptor(connection->handle()));
}
