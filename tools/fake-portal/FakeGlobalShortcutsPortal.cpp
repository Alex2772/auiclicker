#include "FakeGlobalShortcutsPortal.h"

#include <atomic>
#include <chrono>

#include <AUI/Logging/ALogger.h>
#include <AUI/Traits/parameter_pack.h>
#include <AUI/Thread/AThread.h>
#include <AUI/Util/ARandom.h>
#include <AUI/Util/kAUI.h>

using namespace std::chrono_literals;

namespace {
constexpr auto LOG_TAG = "fake-portal";
constexpr auto PROPERTIES = "org.freedesktop.DBus.Properties";
constexpr auto GLOBAL_SHORTCUTS = "org.freedesktop.portal.GlobalShortcuts";
constexpr auto PORTAL = "org.freedesktop.portal.Desktop";
constexpr auto PORTAL_PATH = "/org/freedesktop/portal/desktop";
constexpr auto REQUEST = "org.freedesktop.portal.Request";
constexpr auto SESSION = "org.freedesktop.portal.Session";

/**
 * @brief The error of the real portal to an application it can't identify.
 */
constexpr auto NOT_ALLOWED = "org.freedesktop.portal.Error.NotAllowed";

/**
 * @brief How long the name of the portal stays without an owner when the portal restarts.
 */
constexpr auto RESTART_PAUSE = 100ms;

const _<AThread>& dbusThread() { return UnixIoThread::inst().thread(); }

AString newToken() { return ARandom().nextUuid().toRawString(); }

/**
 * @brief The application as it appears in object paths: its unique name without the colon.
 */
AString senderToken(DBusMessage* message) {
    const std::string_view sender = dbus_message_get_sender(message);
    AString token { sender.substr(1) };
    return token.replaceAll(".", "_");
}

AOptional<AString> stringOption(const AMap<AString, aui::dbus::Variant>& options, std::string_view key) {
    const auto value = options.find(AString(key));
    if (value == options.end()) {
        return std::nullopt;
    }
    if (const auto string = std::get_if<std::string>(&value->second)) {
        return AString(*string);
    }
    return std::nullopt;
}

AString requestPath(AStringView sender, const AMap<AString, aui::dbus::Variant>& options) {
    return "/org/freedesktop/portal/desktop/request/{}/{}"_format(
        sender, stringOption(options, "handle_token").valueOr(newToken()));
}

/**
 * @brief What libdbus has to say about a failure.
 */
AString describe(const DBusError& error) {
    return dbus_error_is_set(&error) ? AString(error.message) : AString("no details from libdbus");
}

/**
 * @brief A message on its way to the application.
 */
using Message = _unique<DBusMessage, void (*)(DBusMessage*)>;

/**
 * @brief An error to the caller.
 */
Message error(DBusMessage* call, const char* name, const char* message) {
    return aui::ptr::manage_unique(dbus_message_new_error(call, name, message), dbus_message_unref);
}

/**
 * @brief A signal of the portal; the arguments are appended by the caller.
 */
Message signal(AStringView path, const char* interface, const char* name) {
    return aui::ptr::manage_unique(
        dbus_message_new_signal(AString(path).toStdString().c_str(), interface, name), dbus_message_unref);
}
}   // namespace

AFakeGlobalShortcutsPortal::AFakeGlobalShortcutsPortal(Options options)
  : mOptions(std::move(options)), mState { .decline = mOptions.decline } {}

AFakeGlobalShortcutsPortal::~AFakeGlobalShortcutsPortal() {
    if (mConnection != nullptr) {
        dropConnection();
    }
}

void AFakeGlobalShortcutsPortal::dropConnection() {
    // Dropped on the D-Bus thread, which services the socket: the watches are taken away before anything else there,
    // so no callback comes for a connection that is being closed. Waited for: the name of the portal is let go of
    // before the next portal asks for it.
    const auto dropped = _new<std::atomic_bool>(false);
    dbusThread()->enqueue([connection = mConnection, portal = this, dropped] {
        dbus_connection_set_watch_functions(connection, nullptr, nullptr, nullptr, nullptr, nullptr);
        // the filter is told by its user data: the same pointer it has been added with
        dbus_connection_remove_filter(connection, AFakeGlobalShortcutsPortal::filter, portal);
        dbus_connection_close(connection);
        dbus_connection_unref(connection);
        *dropped = true;
    });
    while (!*dropped) {
        AThread::sleep(1ms);
    }

    // after the drop only: until then a callback may still read the connection on the D-Bus thread
    mConnection = nullptr;
}

void AFakeGlobalShortcutsPortal::start(AStringView busAddress) {
    DBusError error {};
    dbus_error_init(&error);
    AUI_DEFER { dbus_error_free(&error); };

    const auto address = AString(busAddress).toStdString();
    mConnection = dbus_connection_open_private(address.c_str(), &error);
    if (mConnection == nullptr) {
        throw AException("Can't connect to the message bus: {}"_format(error.message));
    }
    const auto fail = [this](AString reason) {
        dropConnection();
        throw AException(std::move(reason));
    };

    // the socket is not watched by anybody yet, so libdbus does the I/O of the blocking call by itself
    if (!dbus_bus_register(mConnection, &error)) {
        fail("The message bus does not register connections: {}"_format(describe(error)));
    }
    if (!dbus_connection_set_watch_functions(mConnection, addWatch, removeWatch, nullptr, this, nullptr)) {
        fail("Can't watch the socket of the message bus");
    }
    if (!dbus_connection_add_filter(mConnection, filter, this, nullptr)) {
        fail("Can't listen to the message bus");
    }
    try {
        takeName();
    } catch (...) {
        dropConnection();
        throw;
    }
}

void AFakeGlobalShortcutsPortal::takeName() {
    DBusError error {};
    dbus_error_init(&error);
    AUI_DEFER { dbus_error_free(&error); };
    constexpr int ATTEMPTS = 20;
    for (int attempt = 0;; ++attempt) {
        const auto result = dbus_bus_request_name(mConnection, PORTAL, DBUS_NAME_FLAG_DO_NOT_QUEUE, &error);
        if (result == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
            return;
        }
        // the bus lets the name go a moment after the portal that has owned it is gone
        if (dbus_error_is_set(&error) || attempt == ATTEMPTS) {
            throw AException("Can't take the name of the portal: {}"_format(describe(error)));
        }
        dbus_error_free(&error);
        AThread::sleep(50ms);
    }
}

void AFakeGlobalShortcutsPortal::decline(bool decline) {
    std::unique_lock lock(mSync);
    mState.decline = decline;
}

void AFakeGlobalShortcutsPortal::refuseSessions(bool refuse) {
    std::unique_lock lock(mSync);
    mState.refusesSessions = refuse;
}

void AFakeGlobalShortcutsPortal::activate() { emitShortcutState("Activated"); }

void AFakeGlobalShortcutsPortal::deactivate() { emitShortcutState("Deactivated"); }

void AFakeGlobalShortcutsPortal::leaveDialogOpen(bool open) {
    AOptional<AString> request;
    AVector<Shortcut> shortcuts;
    {
        std::unique_lock lock(mSync);
        mState.dialogStaysOpen = open;
        if (!open && mState.pendingRequest) {
            request = std::exchange(mState.pendingRequest, std::nullopt);
            shortcuts = std::move(mState.pendingShortcuts);
        }
    }
    if (request) {
        // the messages of the connection are sent by the D-Bus thread, as always
        dbusThread()->enqueue([this, request = *request, shortcuts = std::move(shortcuts)]() mutable {
            emitResponse(request, 0, {}, &shortcuts);
        });
    }
}

void AFakeGlobalShortcutsPortal::chooseTrigger(AString trigger) {
    dbusThread()->enqueue([this, trigger = std::move(trigger)] {
        AVector<Shortcut> shortcuts;
        AString session;
        {
            std::unique_lock lock(mSync);
            session = mState.sessionPath;
            for (const auto& binding : mState.bindings) {
                shortcuts << Shortcut {
                    .id = binding.id,
                    .description = binding.description,
                    .preferredTrigger = binding.preferredTrigger,
                    .triggerDescription = trigger
                };
            }
        }
        if (session.empty()) {
            return;   // no session: nothing to report on
        }
        const auto message = signal(PORTAL_PATH, GLOBAL_SHORTCUTS, "ShortcutsChanged");
        DBusMessageIter arguments;
        dbus_message_iter_init_append(message.get(), &arguments);
        aui::dbus::iter_append(&arguments, aui::dbus::ObjectPath(session.c_str()));
        aui::dbus::iter_append(&arguments, shortcuts);
        send(message.get());
    });
}

void AFakeGlobalShortcutsPortal::restart() {
    DBusError error {};
    dbus_error_init(&error);
    dbus_bus_release_name(mConnection, PORTAL, &error);
    dbus_error_free(&error);

    // the applications see the name disappear before the same portal takes it again
    AThread::sleep(RESTART_PAUSE);
    takeName();

    // the new portal has never heard of the session
    std::unique_lock lock(mSync);
    mState.sessionPath = {};
    mState.bindings = {};
}

AString AFakeGlobalShortcutsPortal::sessionPath() const {
    std::unique_lock lock(mSync);
    return mState.sessionPath;
}

AVector<AFakeGlobalShortcutsPortal::Binding> AFakeGlobalShortcutsPortal::bindings() const {
    std::unique_lock lock(mSync);
    return mState.bindings;
}

AString AFakeGlobalShortcutsPortal::parentWindow() const {
    std::unique_lock lock(mSync);
    return mState.parentWindow;
}

int AFakeGlobalShortcutsPortal::closedSessions() const {
    std::unique_lock lock(mSync);
    return mState.closedSessions;
}

int AFakeGlobalShortcutsPortal::closedRequests() const {
    std::unique_lock lock(mSync);
    return mState.closedRequests;
}

AString AFakeGlobalShortcutsPortal::pendingRequest() const {
    std::unique_lock lock(mSync);
    return mState.pendingRequest.valueOr(AString {});
}

void AFakeGlobalShortcutsPortal::route(DBusMessage* message) {
    if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_METHOD_CALL) {
        return;
    }
    const std::string_view interface = dbus_message_get_interface(message);
    const std::string_view member = dbus_message_get_member(message);
    const std::string_view path = dbus_message_get_path(message);
    const auto sender = senderToken(message);
    const std::string_view signature = dbus_message_get_signature(message);

    // the real portal knows each method with the arguments of its interface only, and refuses any other call
    const auto unexpected = [&](std::string_view expected) {
        if (signature == expected) {
            return false;
        }
        send(error(message, DBUS_ERROR_UNKNOWN_METHOD, "The fake portal does not know such a call").get());
        return true;
    };

    DBusMessageIter arguments {};
    dbus_message_iter_init(message, &arguments);

    if (interface == PROPERTIES && member == "Get") {
        if (unexpected("ss")) {
            return;
        }
        dbus_message_iter_next(&arguments);   // the interface name: the portal has a single property
        if (aui::dbus::iter_get<std::string>(&arguments) != "version") {
            send(error(message, DBUS_ERROR_UNKNOWN_PROPERTY, "The fake portal has no such property").get());
            return;
        }
        const auto version = mOptions.version;
        returnMethod(message, aui::dbus::Variant { version });
        return;
    }
    if (path == PORTAL_PATH && interface == GLOBAL_SHORTCUTS) {
        if (member == "CreateSession") {
            if (unexpected("a{sv}")) {
                return;
            }
            const auto options = aui::dbus::iter_get<Dictionary>(&arguments);
            createSession(message, requestPath(sender, options), sender, options);
            return;
        }
        if (member == "BindShortcuts") {
            if (unexpected("oa(sa{sv})sa{sv}")) {
                return;
            }
            const auto session = aui::dbus::iter_get<aui::dbus::ObjectPath>(&arguments);
            dbus_message_iter_next(&arguments);
            const auto shortcuts = aui::dbus::iter_get<AVector<Shortcut>>(&arguments);
            dbus_message_iter_next(&arguments);
            const auto parentWindow = aui::dbus::iter_get<AString>(&arguments);
            dbus_message_iter_next(&arguments);
            // the options, with the handle of the request in them, are the last argument here
            const auto options = aui::dbus::iter_get<Dictionary>(&arguments);
            bind(message, requestPath(sender, options), session, shortcuts, parentWindow);
            return;
        }
    }
    if ((interface == SESSION || interface == REQUEST) && member == "Close") {
        if (unexpected("")) {
            return;
        }
        if (interface == SESSION) {
            closeSession(message, path);
        } else {
            closeRequest(message, AString(path));
        }
        return;
    }
    send(error(message, DBUS_ERROR_UNKNOWN_METHOD, "The fake portal does not know this method").get());
}

void AFakeGlobalShortcutsPortal::createSession(
    DBusMessage* call, const AString& request, AStringView sender, const Dictionary& options) {
    const auto session = "/org/freedesktop/portal/desktop/session/{}/{}"_format(
        sender, stringOption(options, "session_handle_token").valueOr(newToken()));
    {
        std::unique_lock lock(mSync);
        if (mState.refusesSessions) {
            // what the real portal answers to an application without an id
            send(error(call, NOT_ALLOWED, "An app id is required").get());
            return;
        }
        mState.sessionPath = session;
    }
    respond(call, request, 0, { { "session_handle", aui::dbus::Variant { aui::dbus::ObjectPath(session.c_str()) } } });
}

void AFakeGlobalShortcutsPortal::bind(
    DBusMessage* call, const AString& request, const aui::dbus::ObjectPath& session, const AVector<Shortcut>& shortcuts,
    const AString& parentWindow) {
    AVector<Binding> bindings;
    for (const auto& shortcut : shortcuts) {
        bindings << Binding {
            .id = shortcut.id, .description = shortcut.description, .preferredTrigger = shortcut.preferredTrigger
        };
    }
    bool declined;
    {
        std::unique_lock lock(mSync);
        mState.bindings = bindings;
        mState.parentWindow = parentWindow;
        declined = mState.decline;
    }
    // the keys the user has chosen: the ones the application has asked for, unless the test says otherwise
    auto chosen = shortcuts;
    for (auto& shortcut : chosen) {
        shortcut.triggerDescription =
            mOptions.trigger ? *mOptions.trigger : shortcut.preferredTrigger.valueOr("Ctrl+F6");
    }

    {
        std::unique_lock lock(mSync);
        if (mState.dialogStaysOpen) {
            // the handle is there, the answer is not: the application keeps waiting for the user
            mState.pendingRequest = request;
            mState.pendingShortcuts = std::move(chosen);
            returnMethod(call, aui::dbus::ObjectPath(request.c_str()));
            return;
        }
    }
    respond(call, request, declined ? 1 : 0, {}, &chosen);
}

void AFakeGlobalShortcutsPortal::closeSession(DBusMessage* call, AStringView session) {
    {
        std::unique_lock lock(mSync);
        if (session != mState.sessionPath) {
            send(error(call, DBUS_ERROR_UNKNOWN_OBJECT, "There is no such session on the fake portal").get());
            return;
        }
        mState.sessionPath = {};
        mState.bindings = {};
        ++mState.closedSessions;
    }
    returnMethod(call);

    // the portal confirms
    send(signal(session, SESSION, "Closed").get());
}

void AFakeGlobalShortcutsPortal::closeRequest(DBusMessage* call, const AString& request) {
    returnMethod(call);
    {
        std::unique_lock lock(mSync);
        ++mState.closedRequests;
        if (mState.pendingRequest == request) {
            mState.pendingRequest = std::nullopt;
        }
    }

    // the request is over for the application whatever it was asking; a real portal reports it as failed
    emitResponse(request, 2, {}, nullptr);
}

void AFakeGlobalShortcutsPortal::respond(
    DBusMessage* call, const AString& request, std::uint32_t status, const Dictionary& results,
    const AVector<Shortcut>* shortcuts) {
    if (mOptions.responseBeforeReturn) {
        emitResponse(request, status, results, shortcuts);
        returnMethod(call, aui::dbus::ObjectPath(request.c_str()));
    } else {
        returnMethod(call, aui::dbus::ObjectPath(request.c_str()));
        emitResponse(request, status, results, shortcuts);
    }
}

void AFakeGlobalShortcutsPortal::emitResponse(
    const AString& request, std::uint32_t status, const Dictionary& results, const AVector<Shortcut>* shortcuts) {
    const auto message = signal(request, REQUEST, "Response");
    DBusMessageIter arguments;
    dbus_message_iter_init_append(message.get(), &arguments);
    dbus_message_iter_append_basic(&arguments, DBUS_TYPE_UINT32, &status);

    DBusMessageIter dictionary;
    dbus_message_iter_open_container(&arguments, DBUS_TYPE_ARRAY, "{sv}", &dictionary);
    for (const auto& [key, value] : results) {
        DBusMessageIter entry;
        dbus_message_iter_open_container(&dictionary, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        aui::dbus::iter_append(&entry, key);
        aui::dbus::iter_append(&entry, value);
        dbus_message_iter_close_container(&dictionary, &entry);
    }
    if (shortcuts != nullptr) {
        // ADBus keeps no arrays in its variants, so this value is built by hand
        DBusMessageIter entry;
        dbus_message_iter_open_container(&dictionary, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        aui::dbus::iter_append(&entry, AString("shortcuts"));
        DBusMessageIter variant;
        dbus_message_iter_open_container(
            &entry, DBUS_TYPE_VARIANT, aui::dbus::converter<AVector<Shortcut>>::signature.c_str(), &variant);
        aui::dbus::iter_append(&variant, *shortcuts);
        dbus_message_iter_close_container(&entry, &variant);
        dbus_message_iter_close_container(&dictionary, &entry);
    }
    dbus_message_iter_close_container(&arguments, &dictionary);
    send(message.get());
}

template <aui::dbus::convertible... Args>
void AFakeGlobalShortcutsPortal::returnMethod(DBusMessage* call, const Args&... args) {
    const auto reply = aui::ptr::manage_unique(dbus_message_new_method_return(call), dbus_message_unref);
    DBusMessageIter arguments;
    dbus_message_iter_init_append(reply.get(), &arguments);
    aui::parameter_pack::for_each([&](const auto& value) { aui::dbus::iter_append(&arguments, value); }, args...);
    send(reply.get());
}

void AFakeGlobalShortcutsPortal::send(DBusMessage* message) {
    if (!dbus_connection_send(mConnection, message, nullptr)) {
        throw AException("Can't send a message to the application");
    }
}

void AFakeGlobalShortcutsPortal::emitShortcutState(const char* name) {
    dbusThread()->enqueue([this, name] {
        AString session;
        AString shortcutId;
        {
            std::unique_lock lock(mSync);
            session = mState.sessionPath;
            if (!mState.bindings.empty()) {
                shortcutId = mState.bindings.first().id;
            }
        }
        if (session.empty()) {
            return;   // no session: nothing to report on
        }
        const auto message = signal(PORTAL_PATH, GLOBAL_SHORTCUTS, name);
        DBusMessageIter arguments;
        dbus_message_iter_init_append(message.get(), &arguments);
        aui::dbus::iter_append(&arguments, aui::dbus::ObjectPath(session.c_str()));
        aui::dbus::iter_append(&arguments, shortcutId);
        const auto timestamp =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        dbus_message_iter_append_basic(&arguments, DBUS_TYPE_UINT64, &timestamp);
        aui::dbus::iter_append(&arguments, Dictionary {});
        send(message.get());
    });
}

void AFakeGlobalShortcutsPortal::processMessages() {
    dbus_connection_read_write(mConnection, 0);
    while (dbus_connection_get_dispatch_status(mConnection) == DBUS_DISPATCH_DATA_REMAINS) {
        dbus_connection_dispatch(mConnection);
    }
}

DBusHandlerResult AFakeGlobalShortcutsPortal::filter(DBusConnection*, DBusMessage* message, void* portal) noexcept {
    // an exception must not unwind through libdbus
    try {
        static_cast<AFakeGlobalShortcutsPortal*>(portal)->route(message);
    } catch (const AException& e) {
        ALogger::err(LOG_TAG) << "Can't answer the application: " << e;
    }
    return dbus_message_get_type(message) == DBUS_MESSAGE_TYPE_METHOD_CALL
               ? DBUS_HANDLER_RESULT_HANDLED
               : DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

dbus_bool_t AFakeGlobalShortcutsPortal::addWatch(DBusWatch* watch, void* portal) {
    const auto self = static_cast<AFakeGlobalShortcutsPortal*>(portal);
    const auto fd = dbus_watch_get_unix_fd(watch);
    std::unique_lock lock(self->mSync);
    if (!self->mWatched.insert(fd).second) {
        return true;   // the socket is watched already: libdbus keeps a watch per direction on it
    }
    UnixIoThread::inst().registerCallback(fd, UnixPollEvent::IN, [self](ABitField<UnixPollEvent>) {
        self->processMessages();
    });
    return true;
}

void AFakeGlobalShortcutsPortal::removeWatch(DBusWatch* watch, void* portal) {
    const auto self = static_cast<AFakeGlobalShortcutsPortal*>(portal);
    const auto fd = dbus_watch_get_unix_fd(watch);
    std::unique_lock lock(self->mSync);
    if (self->mWatched.erase(fd) > 0) {
        UnixIoThread::inst().unregisterCallback(fd);
    }
}
