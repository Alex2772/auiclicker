#pragma once

#include <AUI/Common/AObject.h>
#include <AUI/Common/ASignal.h>
#include <AUI/Thread/AFuture.h>
#include <variant>

/**
 * @brief A keyboard shortcut that works regardless of the focused window.
 * @details
 * The platform may ask the user to approve the shortcut and to choose the keys; the result is reported by bind.
 */
class AGlobalShortcut : public AObject {
public:
    /**
     * @brief The user has refused to set up the shortcut.
     */
    class Declined : public AException {
        using AException::AException;
    };

    /**
     * @brief The platform does not serve this application, and asking again can't change it.
     * @details
     * The message tells what it would take.
     */
    class Unavailable : public AException {
        using AException::AException;
    };

    struct Request {
        /**
         * @brief Identifier the shortcut is activated with.
         */
        AString id;

        /**
         * @brief What the shortcut does; shown to the user by the platform.
         */
        AString description;

        /**
         * @brief Keys the platform should preselect, i.e. "CTRL+F6".
         */
        AString preferredTrigger;

        /**
         * @brief Window the platform should attach its dialog to, in the form the platform expects; empty for none.
         */
        AString parentWindow;
    };

    ~AGlobalShortcut() override = default;

    /**
     * @brief Checks that the platform provides global shortcuts.
     * @throws Unavailable it does not.
     */
    virtual AFuture<> checkAvailability() = 0;

    /**
     * @brief Sets the shortcut up, replacing the previous one.
     * @return trigger chosen by the user, i.e. "Ctrl+F6".
     * @throws Declined the user has refused, or the request has been cancelled; Unavailable if the platform does not
     * serve the application; AException if the shortcut can't be set up this time.
     * @details
     * The future is the request itself: destroying it tells the platform that nobody waits for the shortcut any more,
     * so the user is not asked any longer.
     */
    virtual AFuture<AString> bind(Request request) = 0;

    /**
     * @brief Revokes the shortcut; a request in progress is cancelled.
     */
    virtual void unbind() = 0;

signals:
    /**
     * @brief The user has pressed the shortcut.
     * @param id identifier of the Request.
     */
    emits<AString> activated;

    /**
     * @brief The user has released the shortcut.
     * @param id identifier of the Request.
     */
    emits<AString> deactivated;

    /**
     * @brief The user has chosen other keys for the shortcut.
     * @param trigger the new trigger, i.e. "Ctrl+F6".
     */
    emits<AString> triggerChanged;

    /**
     * @brief The platform has taken the shortcut away; it has to be set up again.
     */
    emits<> revoked;
};

namespace hotkey {
/**
 * @brief The platform does not serve the application: there is nothing to try.
 */
struct Unavailable {
    AString reason;
};

/**
 * @brief No shortcut is active, and it can be set up.
 * @details
 * `reason` tells why there is none: either it was never set up, or the user has refused, or the platform has revoked
 * it, or setting it up has failed.
 */
struct Unbound {
    AString reason;
};

/**
 * @brief The user is setting the shortcut up right now.
 */
struct Binding {};

/**
 * @brief The shortcut works.
 */
struct Bound {
    AString trigger;
};
}   // namespace hotkey

/**
 * @brief Availability of the global shortcut.
 */
using HotkeyStatus = std::variant<hotkey::Unavailable, hotkey::Unbound, hotkey::Binding, hotkey::Bound>;

/**
 * @brief Creates the global shortcut of the platform.
 */
_<AGlobalShortcut> createGlobalShortcut();

/**
 * @brief A shortcut of a platform that has none, or has no way to reach them.
 * @param reason why there are no shortcuts; reported by every method.
 */
_<AGlobalShortcut> makeAbsentGlobalShortcut(AString reason);
