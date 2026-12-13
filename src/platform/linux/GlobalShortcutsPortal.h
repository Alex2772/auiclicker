#pragma once

#include <AUI/Platform/linux/ADBus.h>

#include "../AGlobalShortcut.h"

/**
 * @brief AGlobalShortcut of Linux: the GlobalShortcuts portal of freedesktop.
 * @details
 * The portal owns the shortcut: it asks the user to approve it and to choose the keys, and reports the presses by
 * D-Bus signals, whichever compositor is running. It serves an application the desktop has started from its desktop
 * entry only: that is how it learns whom the shortcut belongs to.
 *
 * Messages of the portal are processed by ADBus on its I/O thread; the signals of this class are emitted on the
 * thread the shortcut has been made on.
 */
class AGlobalShortcutsPortal : public AGlobalShortcut {
public:
    /**
     * @brief The shortcut as the portal sees it: an element of `a(sa{sv})`.
     */
    struct Shortcut {
        AString id;

        /**
         * @brief What the shortcut does, as shown to the user by the portal.
         */
        AString description;

        /**
         * @brief Keys to preselect when the user chooses them; sent to the portal only.
         */
        AOptional<AString> preferredTrigger;

        /**
         * @brief Keys chosen by the user; reported by the portal only.
         */
        AOptional<AString> triggerDescription;
    };

    /**
     * @brief Connects to the session bus and starts listening to the portal.
     * @throws ADBus::Exception there is no session bus.
     */
    static _<AGlobalShortcutsPortal> make();

    /**
     * @brief For make() only: without the message filter make() installs, the portal is deaf.
     */
    struct ConstructionPermit {
        explicit ConstructionPermit() = default;
    };

    explicit AGlobalShortcutsPortal(ConstructionPermit);

    ~AGlobalShortcutsPortal() override;

    AFuture<> checkAvailability() override;
    AFuture<AString> bind(Request request) override;
    void unbind() override;

private:
    /**
     * @brief What unbind() does; not virtual, so that the destructor can do it too.
     */
    void takeShortcutAway();

    /**
     * @brief Outcome of a portal request, as reported by the Request.Response signal.
     */
    struct Response {
        /**
         * @brief 0 - success, 1 - cancelled by the user, 2 - anything else.
         */
        std::uint32_t status = 0;

        /**
         * @brief Scalar properties of the outcome.
         */
        AMap<AString, aui::dbus::Variant> values;

        /**
         * @brief The `shortcuts` property of the outcome, if there is one.
         */
        AOptional<AVector<Shortcut>> shortcuts;

        /**
         * @brief Unique name of the portal that has reported the outcome.
         */
        AString sender;
    };

    /**
     * @brief Tells one bind() from the next one, so that what is left of a cancelled bind() takes nothing away of
     * its successor.
     */
    struct Attempt {
        /**
         * @brief Random name of the bind(): its session is asked for by it.
         */
        AString by;

        /**
         * @brief The number unbind() has stopped at when the bind() has started; see Bus::epoch.
         */
        std::uint64_t epoch;
    };

    /**
     * @brief State of the connection to the portal, touched by the D-Bus thread only.
     * @details
     * It is shared with the message filter, so it outlives the portal object if a message is being dispatched.
     */
    struct Bus;

    /**
     * @brief Makes the requests to the portal, step by step.
     * @details
     * A coroutine outlives its caller: it takes everything it needs by value.
     */
    static AFuture<AString> bindSteps(_<Bus> state, Attempt attempt, Request request);

    /**
     * @return the Response of a request.
     * @throws Declined the request has been taken away before the portal has answered.
     */
    static AFuture<Response> answered(AFuture<Response> response);

    /**
     * @return the Response of CreateSession.
     * @throws Unavailable the desktop does not know the application: it has been started not from its desktop entry.
     */
    static AFuture<Response> createSession(_<Bus> state, Attempt attempt);

    _<Bus> mBus;

    /**
     * @return version of the portal interface.
     * @throws Unavailable there is no portal; AException the portal has answered with anything but a number.
     * @details
     * Starts the portal if it is not running yet.
     */
    static AFuture<std::uint32_t> portalVersion();

    /**
     * @return trigger the portal has chosen for the shortcut; fails if the shortcut was not approved.
     */
    static AString triggerOf(const Response& response, const AString& shortcutId);
};

namespace aui::dbus {
/**
 * @brief A shortcut travels as a struct of an id and a dictionary of strings.
 */
template <>
struct converter<AGlobalShortcutsPortal::Shortcut> {
    static inline std::string signature = "(sa{sv})";

    static void iter_append(DBusMessageIter* iter, const AGlobalShortcutsPortal::Shortcut& shortcut) {
        DBusMessageIter element;
        if (!dbus_message_iter_open_container(iter, DBUS_TYPE_STRUCT, nullptr, &element)) {
            throw ADBus::Exception("dbus_message_iter_open_container failed");
        }
        ARaiiHelper close = [&] { dbus_message_iter_close_container(iter, &element); };

        aui::dbus::iter_append(&element, shortcut.id);

        const auto asVariant = [](const AString& string) { return Variant { std::string { string.toStdString() } }; };
        AMap<AString, Variant> properties { { "description", asVariant(shortcut.description) } };
        if (shortcut.preferredTrigger) {
            properties["preferred_trigger"] = asVariant(*shortcut.preferredTrigger);
        }
        if (shortcut.triggerDescription) {
            properties["trigger_description"] = asVariant(*shortcut.triggerDescription);
        }
        aui::dbus::iter_append(&element, properties);
    }

    static AGlobalShortcutsPortal::Shortcut iter_get(DBusMessageIter* iter) {
        if (dbus_message_iter_get_arg_type(iter) != DBUS_TYPE_STRUCT) {
            throw ADBus::Exception("type error: struct expected");
        }
        DBusMessageIter element;
        dbus_message_iter_recurse(iter, &element);

        AGlobalShortcutsPortal::Shortcut shortcut;
        shortcut.id = aui::dbus::iter_get<AString>(&element);
        dbus_message_iter_next(&element);
        const auto properties = aui::dbus::iter_get<AMap<AString, Variant>>(&element);

        const auto text = [&properties](std::string_view key) -> AOptional<AString> {
            const auto value = properties.find(AString(key));
            if (value == properties.end()) {
                return std::nullopt;
            }
            if (const auto string = std::get_if<std::string>(&value->second)) {
                return AString(*string);
            }
            return std::nullopt;
        };
        shortcut.description = text("description").valueOr("");
        shortcut.preferredTrigger = text("preferred_trigger");
        shortcut.triggerDescription = text("trigger_description");
        return shortcut;
    }
};
}   // namespace aui::dbus
