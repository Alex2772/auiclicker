#pragma once

#include <AUI/IO/APath.h>
#include <AUI/Thread/AFuture.h>
#include <AUI/Traits/values.h>

#include "UnixFd.h"

/**
 * @brief A socket of the user that receives a file descriptor from a process with more rights.
 * @details
 * The path is random and lives in a directory only the user can write to, so nobody else can impersonate the sender.
 */
class DescriptorSocket : public aui::noncopyable {
public:
    DescriptorSocket();

    ~DescriptorSocket();

    DescriptorSocket(DescriptorSocket&&) = delete;
    DescriptorSocket& operator=(DescriptorSocket&&) = delete;

    const APath& path() const noexcept { return mPath; }
    int handle() const noexcept { return mSocket.handle(); }

private:
    UnixFd mSocket;
    APath mPath;
};

/**
 * @brief Waits until a process connects and passes a descriptor.
 * @details
 * Root and the user itself are trusted; anybody else is an error.
 */
AFuture<_<UnixFd>> receiveDescriptor(_<DescriptorSocket> socket);
