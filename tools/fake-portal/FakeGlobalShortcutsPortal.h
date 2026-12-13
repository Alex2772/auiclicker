#pragma once

#include <dbus/dbus.h>

#include <AUI/Common/ASet.h>
#include <AUI/Platform/linux/ADBus.h>
#include <AUI/Platform/unix/UnixIoThread.h>
#include <AUI/Thread/AFuture.h>
#include <AUI/Thread/AMutex.h>
#include <AUI/Util/ABitField.h>

#include "../../src/platform/linux/GlobalShortcutsPortal.h"

/**
 * @brief Stands in for the GlobalShortcuts portal of the desktop.
 * @details
 * Takes the name of the portal on a message bus and answers the application the way the real portal does, except that
 * the user is played by hand: a test or aui-remote presses the shortcut and chooses the keys. The messages are
 * processed on the D-Bus thread of AUI; the methods may be called from any thread.
 */
class AFakeGlobalShortcutsPortal : public aui::noncopyable {
public:
    /**
     * @brief How the portal behaves.
     */
    struct Options {
        /**
         * @brief Answer BindShortcuts with "cancelled", as if the user has dismissed the dialog.
         */
        bool decline = false;

        /**
         * @brief Report the Response signal before the method returns; real portals do it both ways.
         */
        bool responseBeforeReturn = false;

        /**
         * @brief Interface version the portal reports.
         */
        std::uint32_t version = 1;

        /**
         * @brief The keys to report as chosen; empty for the keys the application has asked for.
         */
        AOptional<AString> trigger;
    };

    /**
     * @brief The shortcut as the portal has bound it.
     */
    struct Binding {
        AString id;
        AString description;
        AOptional<AString> preferredTrigger;
    };

    explicit AFakeGlobalShortcutsPortal(Options options);

    ~AFakeGlobalShortcutsPortal();

    /**
     * @brief Connects to the bus and takes the name of the portal.
     * @param busAddress address of the session bus to serve.
     * @throws AException the bus can't be reached, or the portal is running on it already.
     */
    void start(AStringView busAddress);

    /**
     * @brief Whether the following requests are dismissed.
     */
    void decline(bool decline);

    /**
     * @brief Whether CreateSession is refused, as the real portal refuses an application it can't identify: one that
     * the desktop has not started from its desktop entry.
     * @param refuse false serves the application again.
     */
    void refuseSessions(bool refuse);

    /**
     * @brief Whether the dialog where the user chooses the keys stays open, so the application keeps waiting for
     * BindShortcuts.
     * @param open false answers the dialog that is open, if there is one.
     */
    void leaveDialogOpen(bool open);

    /**
     * @brief The user has pressed the shortcut.
     */
    void activate();

    /**
     * @brief The user has released the shortcut.
     */
    void deactivate();

    /**
     * @brief The user has chosen other keys in the settings of the portal.
     */
    void chooseTrigger(AString trigger);

    /**
     * @brief The portal has restarted: it has forgotten the session, and signs with the same name as before.
     */
    void restart();

    /**
     * @brief The session the application has; empty if there is none.
     */
    AString sessionPath() const;

    AVector<Binding> bindings() const;

    /**
     * @brief The window the application has asked to attach the dialog to.
     */
    AString parentWindow() const;

    /**
     * @brief How many times the application has closed the session.
     */
    int closedSessions() const;

    /**
     * @brief How many times the application has cancelled a request: the dialog is closed by it.
     */
    int closedRequests() const;

    /**
     * @brief The request the application is waiting for; empty if there is none.
     */
    AString pendingRequest() const;

private:
    using Dictionary = AMap<AString, aui::dbus::Variant>;
    using Shortcut = AGlobalShortcutsPortal::Shortcut;

    struct State {
        bool decline;

        /**
         * @brief The application is not served: CreateSession is refused.
         */
        bool refusesSessions = false;

        bool dialogStaysOpen = false;

        /**
         * @brief The request the dialog of which is open, and the keys the user is about to choose.
         */
        AOptional<AString> pendingRequest;
        AVector<Shortcut> pendingShortcuts;
        AString sessionPath;
        AVector<Binding> bindings;
        AString parentWindow;
        int closedSessions = 0;
        int closedRequests = 0;
    };

    const Options mOptions;
    mutable AMutex mSync;
    State mState;

    /**
     * @brief The sockets watched by the I/O thread: one per descriptor, however many watches libdbus keeps on it.
     */
    ASet<int> mWatched;

    /**
     * @brief The connection to the bus; empty before start() and after dropConnection().
     */
    DBusConnection* mConnection = nullptr;

    /**
     * @brief Closes the connection and makes mConnection empty.
     * @details
     * Made on the D-Bus thread, which services the socket of the connection, and waited for: when it is over, a
     * callback of the socket can't come any more, and the name of the portal is free for the next one.
     */
    void dropConnection();

    /**
     * @brief Everything below runs on the D-Bus thread.
     */
    void route(DBusMessage* message);
    void createSession(DBusMessage* call, const AString& request, AStringView sender, const Dictionary& options);
    void
    bind(DBusMessage* call, const AString& request, const aui::dbus::ObjectPath& session,
         const AVector<Shortcut>& shortcuts, const AString& parentWindow);
    void closeSession(DBusMessage* call, AStringView session);
    void closeRequest(DBusMessage* call, const AString& request);

    /**
     * @brief Owns the name of the portal; a portal that has just stopped may own it for a moment yet.
     * @throws AException the name can't be taken.
     */
    void takeName();

    void respond(
        DBusMessage* call, const AString& request, std::uint32_t status, const Dictionary& results,
        const AVector<Shortcut>* shortcuts = nullptr);
    void emitResponse(
        const AString& request, std::uint32_t status, const Dictionary& results, const AVector<Shortcut>* shortcuts);
    template <aui::dbus::convertible... Args>
    void returnMethod(DBusMessage* call, const Args&... args);
    void send(DBusMessage* message);
    void emitShortcutState(const char* signal);
    void processMessages();

    static DBusHandlerResult filter(DBusConnection* connection, DBusMessage* message, void* portal) noexcept;
    static dbus_bool_t addWatch(DBusWatch* watch, void* portal);
    static void removeWatch(DBusWatch* watch, void* portal);
};
