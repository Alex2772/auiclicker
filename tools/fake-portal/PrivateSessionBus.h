#pragma once

#include <AUI/IO/APath.h>
#include <AUI/Traits/values.h>

#include "../../src/platform/linux/UnixFd.h"

/**
 * @brief A D-Bus session bus on a socket of the user, for the processes of a test or of aui-remote alone.
 * @details
 * The bus of the desktop is never touched: the applications under test are pointed here by
 * DBUS_SESSION_BUS_ADDRESS, so they can't reach the real portal and open its dialog on the screen of the user.
 */
class APrivateSessionBus : public aui::noncopyable {
public:
    /**
     * @brief Starts the message broker of the system.
     * @throws AException no broker is installed, or it has failed to start.
     */
    APrivateSessionBus();

    /**
     * @brief Stops the broker.
     */
    ~APrivateSessionBus();

    AStringView address() const noexcept { return mAddress; }

private:
    /**
     * @brief The process between this one and the broker, see supervise().
     */
    int mSupervisor = -1;

    /**
     * @brief Closed by the kernel when this process is gone, which is what the supervisor waits for.
     */
    UnixFd mExitSignal;

    APath mSocketPath;
    APath mConfigPath;
    AString mAddress;

    void stop();
};
