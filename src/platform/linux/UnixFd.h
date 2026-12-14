#pragma once

#include <unistd.h>

#include <AUI/Traits/values.h>
#include <utility>

/**
 * @brief Owner of a POSIX file descriptor; closes it when the last owner is gone.
 */
class UnixFd : public aui::noncopyable {
public:
    UnixFd() = default;

    explicit UnixFd(int fd) : mFd(fd) {}

    UnixFd(UnixFd&& other) noexcept : mFd(std::exchange(other.mFd, INVALID)) {}

    UnixFd& operator=(UnixFd&& other) noexcept {
        if (this != &other) {
            reset();
            mFd = std::exchange(other.mFd, INVALID);
        }
        return *this;
    }

    ~UnixFd() { reset(); }

    [[nodiscard]]
    int handle() const noexcept {
        return mFd;
    }

    [[nodiscard]]
    explicit operator bool() const noexcept {
        return mFd != INVALID;
    }

    /**
     * @brief Stops owning the descriptor without closing it.
     */
    [[nodiscard]]
    int release() noexcept {
        return std::exchange(mFd, INVALID);
    }

    void reset() noexcept {
        if (*this) {
            ::close(release());
        }
    }

private:
    static constexpr int INVALID = -1;
    int mFd = INVALID;
};
