#include "GlobalShortcutsPortal.h"

#include "../../RootCause.h"

#include <atomic>

#include <AUI/Common/AOptional.h>
#include <AUI/Common/AVector.h>
#include <AUI/Platform/unix/UnixIoThread.h>
#include <AUI/Thread/AThread.h>
#include <AUI/Traits/parameter_pack.h>
#include <AUI/Util/ARaiiHelper.h>
#include <AUI/Util/ARandom.h>
#include <AUI/Util/kAUI.h>

namespace {
constexpr std::string_view DBUS = "org.freedesktop.DBus";
constexpr std::string_view DBUS_PATH = "/org/freedesktop/DBus";
constexpr std::string_view PORTAL = "org.freedesktop.portal.Desktop";
constexpr std::string_view PORTAL_PATH = "/org/freedesktop/portal/desktop";
constexpr std::string_view GLOBAL_SHORTCUTS = "org.freedesktop.portal.GlobalShortcuts";
constexpr std::string_view REQUEST = "org.freedesktop.portal.Request";
constexpr std::string_view SESSION = "org.freedesktop.portal.Session";

/**
 * @brief The error of the portal to an application it does not serve.
 * @details
 * The portal has to know the application to keep the shortcut for it, and learns it from the desktop entry the
 * application has been started by. Started otherwise, the application has no id.
 */
constexpr std::string_view ERROR_NOT_ALLOWED = "org.freedesktop.portal.Error.NotAllowed";

/**
 * @brief A method of the portal, or of the bus itself, as it is addressed on the bus.
 */
struct Address {
    std::string_view destination;
    std::string_view path;
    std::string_view interface;

    /**
     * @brief Name of the method.
     */
    AStringView name;

    /**
     * @return the same interface, with another method of it.
     */
    Address named(AStringView method) const {
        return { .destination = destination, .path = path, .interface = interface, .name = method };
    }
};

constexpr Address SHORTCUTS_OF_PORTAL { .destination = PORTAL, .path = PORTAL_PATH, .interface = GLOBAL_SHORTCUTS };
constexpr Address PROPERTIES_OF_PORTAL {
    .destination = PORTAL, .path = PORTAL_PATH, .interface = "org.freedesktop.DBus.Properties"
};
constexpr Address DAEMON_OF_BUS { .destination = DBUS, .path = DBUS_PATH, .interface = DBUS };

const _<AThread>& dbusThread() { return UnixIoThread::inst().thread(); }

/**
 * @brief The bus or the portal has refused a call.
 * @details
 * The message is made for the user: what the portal has answered, as it has written it. ADBus::callWithResult keeps the
 * name of the error only, so the calls of the portal are made by callOnBus.
 */
class Refused : public AException {
public:
    Refused(AStringView method, AString name, AString answer)
      : AException(message(method, name, answer), nullptr), mName(std::move(name)), mAnswer(std::move(answer)) {}

    /**
     * @brief Name of the error, i.e. "org.freedesktop.DBus.Error.ServiceUnknown".
     */
    const AString& name() const noexcept { return mName; }

    /**
     * @brief What the bus or the portal has said about it; may be empty.
     */
    const AString& answer() const noexcept { return mAnswer; }

private:
    AString mName;
    AString mAnswer;

    static AString message(AStringView method, const AString& name, const AString& answer) {
        return "{}: {} ({})"_format(method, answer.empty() ? AString("refused") : answer, name);
    }
};

/**
 * @return the text an error reply carries after the name of the error, if there is one.
 */
AString errorText(DBusMessage* reply) {
    DBusMessageIter argument;
    if (!dbus_message_iter_init(reply, &argument) || dbus_message_iter_get_arg_type(&argument) != DBUS_TYPE_STRING) {
        return {};
    }
    return aui::dbus::iter_get<AString>(&argument);
}

/**
 * @brief Reads the reply of a call.
 * @param method name of the method called, for the message of a refusal.
 * @param answered with the value the reply carries.
 * @param failed with what is wrong: Refused if the call has been refused.
 */
template <aui::dbus::convertible Return, typename Answered, typename Failed>
void readReply(AStringView method, DBusMessage* reply, Answered&& answered, Failed&& failed) {
    try {
        if (!reply) {
            throw AException("{} has not been answered: the message bus is gone"_format(method), nullptr);
        }
        if (dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_ERROR) {
            throw Refused { method, AString { dbus_message_get_error_name(reply) ?: "" }, errorText(reply) };
        }
        DBusMessageIter arguments;
        if (!dbus_message_iter_init(reply, &arguments)) {
            throw AException("{} has been answered with nothing"_format(method), nullptr);
        }
        answered(aui::dbus::iter_get<Return>(&arguments));
    } catch (...) {
        failed(std::current_exception());
    }
}

/**
 * @brief Sends the call, and has the reply read when it comes.
 * @details
 * On the D-Bus thread, which reads the socket.
 */
template <aui::dbus::convertible Return, typename Answered, typename Failed>
void sendCall(_<DBusMessage> message, AString method, Answered&& answered, Failed&& failed) {
    DBusPendingCall* sent = nullptr;
    if (!dbus_connection_send_with_reply(ADBus::session().handle(), message.get(), &sent, -1)) {
        failed(std::make_exception_ptr(AException("The message bus has not taken the call to {}"_format(method))));
        return;
    }

    // the connection keeps the call until the reply comes, whoever owns it by then
    using Reader = std::function<void(DBusMessage*)>;
    const auto read =
        [method = std::move(method), answered = std::move(answered), failed = std::move(failed)](
            DBusMessage* reply) mutable { readReply<Return>(method, reply, answered, failed); };
    const auto call = aui::ptr::manage_unique(sent, dbus_pending_call_unref);
    dbus_pending_call_set_notify(
        call.get(),
        [](DBusPendingCall* pending, void* data) {
            const auto reply = aui::ptr::manage_unique(dbus_pending_call_steal_reply(pending), dbus_message_unref);
            (*static_cast<Reader*>(data))(reply.get());
        },
        new Reader { std::move(read) }, [](void* data) { delete static_cast<Reader*>(data); });
}

/**
 * @brief Calls a method on the bus.
 * @param answered with the value the call has returned.
 * @param failed with what the call has ended with, Refused included.
 * @details
 * Both are called on the D-Bus thread, the one that reads the reply.
 */
template <aui::dbus::convertible Return, aui::dbus::convertible... Args, typename Answered, typename Failed>
void callOnBus(const Address& address, Answered&& answered, Failed&& failed, const Args&... arguments) {
    const auto method = AString(address.name);
    // libdbus copies the strings it is given, and takes them terminated
    const std::string destination { address.destination }, path { address.path }, interface { address.interface };
    auto message = aui::ptr::manage_shared(
        dbus_message_new_method_call(
            destination.c_str(), path.c_str(), interface.c_str(), method.toStdString().c_str()),
        dbus_message_unref);
    if (!message) {
        throw AException("Can't address a call to {} on the message bus"_format(method));
    }
    {
        DBusMessageIter appended;
        dbus_message_iter_init_append(message.get(), &appended);
        aui::parameter_pack::for_each(
            [&](const auto& value) { aui::dbus::iter_append(&appended, value); }, arguments...);
    }

    // sent by the D-Bus thread, which is the one to read the reply too
    dbusThread()->enqueue(
        [message = std::move(message), method, answered = std::forward<Answered>(answered),
         failed = std::forward<Failed>(failed)]() mutable {
            sendCall<Return>(std::move(message), std::move(method), std::move(answered), std::move(failed));
        });
}

/**
 * @return The value the call has returned.
 * @throws Refused the call has been refused.
 */
template <aui::dbus::convertible Return, aui::dbus::convertible... Args>
AFuture<Return> askBus(const Address& address, const Args&... arguments) {
    return AFuture<Return>::create([&address, &arguments...](typename AFuture<Return>::Resolver result) {
        callOnBus<Return>(
            address, [result](Return value) { result.supplyValue(std::move(value)); },
            [result](std::exception_ptr failure) { result.supplyException(std::move(failure)); }, arguments...);
    });
}

/**
 * @return a string or an object path property of a response; fails if there is none.
 */
AString requireString(const AMap<AString, aui::dbus::Variant>& values, std::string_view key) {
    const auto value = values.find(AString(key));
    if (value == values.end()) {
        throw AException("The portal has reported no \"{}\""_format(key));
    }
    if (const auto path = std::get_if<aui::dbus::ObjectPath>(&value->second)) {
        return AString(*path);
    }
    if (const auto string = std::get_if<std::string>(&value->second)) {
        return AString(*string);
    }
    throw AException("The portal has reported \"{}\" of an unexpected type"_format(key));
}
}   // namespace

/**
 * @brief Everything the portal reports about the application's connection to it.
 * @details
 * Touched by the D-Bus thread only; the application talks to it through the queue of that thread.
 */
struct AGlobalShortcutsPortal::Bus {
    /**
     * @brief The filter every message of the bus goes through; removed together with the portal.
     */
    AOptional<ADBus::MessageFilter::Ownership> filter;

    /**
     * @brief Unique bus name the portal signs its signals with; signals of other senders are ignored.
     */
    std::string portalOwner;

    /**
     * @brief The bind() the session has been made by, and the session itself; empty if there is no session.
     */
    AString sessionBy;
    AString sessionPath;

    /**
     * @brief The portal that has made the session: its unique name; empty until CreateSession is answered.
     * @details
     * By it a restarted portal is told from a signal about the name being taken by this very portal, see
     * ownerChanged().
     */
    std::string sessionOwner;

    /**
     * @brief Increased by unbind() before anything else: a request of a bind() started before that is not sent, as
     * nobody wants its shortcut any more. Read on the D-Bus thread only.
     */
    std::atomic_uint64_t epoch = 0;

    /**
     * @brief A request the application waits for the Response of.
     */
    struct Request {
        AFuture<Response> future;

        /**
         * @brief Fails the future when the call itself fails: there is no Response to wait for then.
         */
        AFuture<Response>::Resolver resolver;

        /**
         * @brief The bind() the request is made for.
         */
        AString by;
    };

    /**
     * @brief Requests waiting for their Response, by the path the Response comes to.
     */
    AMap<AString, Request> pendingRequests;

    /**
     * @brief The portal object; weak, as the filter keeps this object alive.
     */
    _weak<AGlobalShortcutsPortal> portal;

    /**
     * @brief The thread the portal object lives on, where its signals are emitted.
     */
    _<AAbstractThread> thread;

    /**
     * @return Random string usable as an object path element.
     */
    static AString newToken() { return ARandom().nextUuid().toRawString(); }

    /**
     * @brief The application as it appears in object paths: its unique bus name without the colon.
     */
    static AString sender() {
        const std::string_view uniqueName = ADBus::session().uniqueName();
        AString sender { uniqueName.substr(1) };
        return sender.replaceAll(".", "_");
    }

    /**
     * @brief Where the Response of a request comes to.
     */
    static AString requestPath(const AString& token) {
        return "/org/freedesktop/portal/desktop/request/{}/{}"_format(sender(), token);
    }

    /**
     * @brief Where the portal should put the session of the application.
     */
    static AString sessionPathFor(const AString& token) {
        return "/org/freedesktop/portal/desktop/session/{}/{}"_format(sender(), token);
    }

    using Options = AMap<AString, aui::dbus::Variant>;

    /**
     * @brief The `a{sv}` every method of the portal takes its options in.
     */
    static Options options(AMap<AString, AString> values) {
        Options result;
        for (const auto& [key, value] : values) {
            result[std::move(key)] = aui::dbus::Variant { std::string { value.toStdString() } };
        }
        return result;
    }

    /**
     * @brief Calls a method of the portal and waits for its Response.
     * @details
     * The Response is listened for before the call is made, so it can't be missed: the path is chosen by the caller,
     * and the portal learns it from the `handle_token` option.
     * @param options the options of the method.
     * @throws Declined the bind() the call is made for is not wanted any more.
     * @details
     * Should the call itself fail, the future of the response fails with what it has ended with, Refused included.
     */
    template <aui::dbus::convertible... Args>
    static AFuture<Response>
    call(const _<Bus>& bus, const Attempt& attempt, AString method, Options options, const Args&... arguments) {
        if (attempt.epoch != bus->epoch.load()) {
            throw AGlobalShortcut::Declined("The shortcut is not wanted any more");
        }
        const auto token = newToken();
        const auto path = requestPath(token);
        options["handle_token"] = aui::dbus::Variant { std::string { token.toStdString() } };

        // the future of the request, and the resolver to fail it should the call itself fail
        AOptional<AFuture<Response>::Resolver> resolver;
        auto response = AFuture<Response>::create([&](AFuture<Response>::Resolver created) {
            resolver.emplace(std::move(created));
        });

        // both are tasks of the D-Bus thread, in this order: the request is listened for before the call is sent
        dbusThread()->enqueue(
            [bus, path, request = Request { .future = response, .resolver = *resolver, .by = attempt.by }]() mutable {
                bus->pendingRequests.emplace(path, std::move(request));
            });
        callOnBus<aui::dbus::ObjectPath>(
            SHORTCUTS_OF_PORTAL.named(method),
            // answered on the D-Bus thread, where the state lives: at once, before any later message of the bus
            [bus, path](const aui::dbus::ObjectPath& reported) { bus->renameRequest(path, AString(reported)); },
            [bus, path](std::exception_ptr failure) { bus->failRequest(path, failure); }, arguments...,
            std::move(options));
        return response;
    }

    /**
     * @brief Takes the requests and the session of one bind() away.
     */
    static void releaseOf(const _<Bus>& bus, const AString& by) {
        dbusThread()->enqueue([bus, by] { bus->releaseWhere([&by](const AString& whose) { return whose == by; }); });
    }

    /**
     * @brief Takes the requests and the session the predicate matches away, together with the dialog the portal may
     * have opened; whoever waits for the answers is let out.
     */
    template <aui::invocable<const AString&> Released>
    void releaseWhere(Released&& isReleased) {
        AVector<std::pair<AString, Request>> released;
        for (auto pending = pendingRequests.begin(); pending != pendingRequests.end();) {
            if (isReleased(pending->second.by)) {
                released << std::pair { pending->first, std::move(pending->second) };
                pending = pendingRequests.erase(pending);
            } else {
                ++pending;
            }
        }
        for (const auto& [path, request] : released) {
            request.future.cancel();
            ADBus::session().call(AString(PORTAL), path, AString(REQUEST), "Close");
        }
        if (isReleased(sessionBy)) {
            closeSession();
        }
    }

    /**
     * @brief The session of a bind() as it is asked for; CreateSession confirms it.
     */
    void startSession(const AString& by) {
        forgetSession();
        sessionBy = by;
        sessionPath = sessionPathFor(by);
    }

    /**
     * @brief Forgets the session without telling the portal, which has lost it already.
     */
    void forgetSession() {
        sessionPath = {};
        sessionBy = {};
        sessionOwner = {};
    }

    /**
     * @brief Portals older than 0.9 choose the request path themselves.
     */
    void renameRequest(const AString& path, const AString& reported) {
        if (path == reported) {
            return;
        }
        if (const auto pending = pendingRequests.find(path); pending != pendingRequests.end()) {
            auto request = std::move(pending->second);
            pendingRequests.erase(pending);
            pendingRequests.emplace(reported, std::move(request));
        }
    }

    /**
     * @brief The call itself has failed; there will be no Response.
     */
    void failRequest(const AString& path, std::exception_ptr failure) {
        const auto pending = pendingRequests.find(path);
        if (pending == pendingRequests.end()) {
            return;
        }
        const auto resolver = pending->second.resolver;
        pendingRequests.erase(pending);
        resolver.supplyException(std::move(failure));
    }

    /**
     * @brief Tells the portal the session is not needed.
     */
    void closeSession() {
        if (sessionPath.empty()) {
            return;
        }
        ADBus::session().call(AString(PORTAL), sessionPath, AString(SESSION), "Close");
        forgetSession();
    }

    DBusHandlerResult dispatch(DBusMessage* message) noexcept { return route(message); }

private:
    /**
     * @brief Brings an event of the portal to the owner, on the thread of the owner.
     */
    template <aui::invocable<_<AGlobalShortcutsPortal>> Callback>
    void notifyOwner(Callback&& callback) {
        thread->enqueue([portal = this->portal, callback = std::forward<Callback>(callback)]() mutable {
            if (const auto locked = portal.lock()) {
                callback(locked);
            }
        });
    }

    /**
     * @brief Arguments of a signal.
     */
    static DBusMessageIter argumentsOf(DBusMessage* message) {
        DBusMessageIter arguments;
        if (!dbus_message_iter_init(message, &arguments)) {
            throw ADBus::Exception("The portal has sent a signal without arguments");
        }
        return arguments;
    }

    /**
     * @brief Takes a string argument and advances to the next one.
     */
    static std::string stringOf(DBusMessageIter* arguments) {
        auto value = aui::dbus::iter_get<std::string>(arguments);
        dbus_message_iter_next(arguments);
        return value;
    }

    DBusHandlerResult route(DBusMessage* message) {
        if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_SIGNAL) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        const auto senderName = std::string_view { dbus_message_get_sender(message) };
        const auto interface = std::string_view { dbus_message_get_interface(message) };
        const auto signal = std::string_view { dbus_message_get_member(message) };
        const auto path = std::string_view { dbus_message_get_path(message) };

        if (interface == DBUS && signal == "NameOwnerChanged") {
            return ownerChanged(message);
        }
        if (senderName != portalOwner) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;   // anybody can send a signal; the portal's ones only
        }
        if (path == PORTAL_PATH && interface == GLOBAL_SHORTCUTS) {
            return shortcutSignal(message, signal);
        }
        if (interface == REQUEST && signal == "Response") {
            respond(AString(path), message);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (path == sessionPath && interface == SESSION && signal == "Closed") {
            forgetSession();
            notifyOwner([](_<AGlobalShortcutsPortal> portal) { AUI_EMIT_FOREIGN(portal, revoked); });
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    /**
     * @brief The portal has started, restarted or stopped: the name of it has changed its owner.
     * @details
     * Taking the name is not a restart. The bus starts the portal by the first call of the application, and reports
     * the name taken while the session is being made; a session in the making has no owner written down yet.
     */
    DBusHandlerResult ownerChanged(DBusMessage* message) {
        auto arguments = argumentsOf(message);
        if (stringOf(&arguments) != PORTAL) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        const auto previousOwner = stringOf(&arguments);
        portalOwner = stringOf(&arguments);   // empty if the portal has stopped

        const bool beingMade = sessionOwner.empty();
        const bool samePortal = previousOwner != sessionOwner && portalOwner == sessionOwner;
        if (beingMade || samePortal) {
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        forgetSession();   // the new portal does not know the session
        notifyOwner([](_<AGlobalShortcutsPortal> portal) { AUI_EMIT_FOREIGN(portal, revoked); });
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    /**
     * @brief Activated, Deactivated or ShortcutsChanged.
     */
    DBusHandlerResult shortcutSignal(DBusMessage* message, std::string_view signal) {
        if (sessionPath.empty()) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        auto arguments = argumentsOf(message);
        if (aui::dbus::iter_get<aui::dbus::ObjectPath>(&arguments) != sessionPath.toStdString()) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        dbus_message_iter_next(&arguments);

        if (signal == "Activated" || signal == "Deactivated") {
            const auto id = aui::dbus::iter_get<AString>(&arguments);
            const auto pressed = signal == "Activated";
            notifyOwner([id, pressed](_<AGlobalShortcutsPortal> portal) {
                if (pressed) {
                    AUI_EMIT_FOREIGN(portal, activated, id);
                } else {
                    AUI_EMIT_FOREIGN(portal, deactivated, id);
                }
            });
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (signal == "ShortcutsChanged") {
            const auto shortcuts = aui::dbus::iter_get<AVector<Shortcut>>(&arguments);
            for (const auto& shortcut : shortcuts) {
                if (shortcut.triggerDescription) {
                    const auto trigger = *shortcut.triggerDescription;
                    notifyOwner([trigger](_<AGlobalShortcutsPortal> portal) {
                        AUI_EMIT_FOREIGN(portal, triggerChanged, trigger);
                    });
                }
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    /**
     * @brief Delivers the Response of a request to whoever waits for it.
     * @details
     * Everything needed is copied here: the message is gone as soon as the filter returns.
     */
    void respond(const AString& path, DBusMessage* message) {
        const auto pending = pendingRequests.find(path);
        if (pending == pendingRequests.end()) {
            return;
        }
        auto request = std::move(pending->second);
        pendingRequests.erase(pending);

        auto arguments = argumentsOf(message);
        Response response;
        response.status = aui::dbus::iter_get<std::uint32_t>(&arguments);
        if (const auto sender = dbus_message_get_sender(message)) {
            response.sender = AString(sender);
        }
        dbus_message_iter_next(&arguments);

        DBusMessageIter values;
        dbus_message_iter_recurse(&arguments, &values);
        for (; dbus_message_iter_get_arg_type(&values) != DBUS_TYPE_INVALID; dbus_message_iter_next(&values)) {
            DBusMessageIter entry;
            dbus_message_iter_recurse(&values, &entry);
            const auto key = stringOf(&entry);
            if (key == "shortcuts") {
                DBusMessageIter array;
                dbus_message_iter_recurse(&entry, &array);
                response.shortcuts = aui::dbus::iter_get<AVector<Shortcut>>(&array);
                continue;
            }
            if (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_ARRAY) {
                continue;   // values are copied, and an array can't be copied by ADBus
            }
            response.values[AString(key)] = aui::dbus::iter_get<aui::dbus::Variant>(&entry);
        }
        request.resolver.supplyValue(std::move(response));
    }
};

AGlobalShortcutsPortal::AGlobalShortcutsPortal(ConstructionPermit) : mBus(_new<Bus>()) {}

_<AGlobalShortcutsPortal> AGlobalShortcutsPortal::make() {
    auto portal = _new<AGlobalShortcutsPortal>(ConstructionPermit {});
    auto& bus = ADBus::session();   // fails right here if there is no session bus
    auto state = portal->mBus;
    state->portal = portal;
    state->thread = AThread::current();

    // Installed on the D-Bus thread, where the filter is called from. It is in place before the first request.
    dbusThread()->enqueue([&bus, state] {
        state->filter.emplace(bus.addFilter([state](DBusMessage* message) { return state->dispatch(message); }));
    });
    return portal;
}

AGlobalShortcutsPortal::~AGlobalShortcutsPortal() {
    // not through unbind(): a virtual call of a destructor is best avoided, and would reach this class only anyway
    takeShortcutAway();

    // Removed on the D-Bus thread, so no dispatch is in progress.
    dbusThread()->enqueue([state = std::exchange(mBus, nullptr)] { state->filter.reset(); });
}

void AGlobalShortcutsPortal::unbind() { takeShortcutAway(); }

void AGlobalShortcutsPortal::takeShortcutAway() {
    // counted here, not by the task below: a bind() started after this call has the new value, whenever the task runs
    ++mBus->epoch;
    dbusThread()->enqueue([state = mBus] { state->releaseWhere([](const AString&) { return true; }); });
}

AFuture<std::uint32_t> AGlobalShortcutsPortal::portalVersion() {
    try {
        const auto version = co_await askBus<aui::dbus::Variant>(
            PROPERTIES_OF_PORTAL.named("Get"), AString(GLOBAL_SHORTCUTS), "version");
        if (const auto number = std::get_if<std::uint32_t>(&version)) {
            co_return *number;
        }
        throw AException("The portal has reported its version as something but a number");
    } catch (const AException& e) {
        const auto refusal = visitRootCause(e, [](const AException& failure) -> AOptional<AString> {
            if (const auto refused = dynamic_cast<const Refused*>(&failure)) {
                return refused->name();
            }
            return std::nullopt;
        });
        if (!refusal) {
            throw;
        }
        // with no cause: a missing portal is a state, not a failure of a call
        throw AGlobalShortcut::Unavailable("This desktop has no GlobalShortcuts portal ({})"_format(*refusal), nullptr);
    }
}

AFuture<> AGlobalShortcutsPortal::checkAvailability() { co_await portalVersion(); }

AString AGlobalShortcutsPortal::triggerOf(const Response& response, const AString& shortcutId) {
    if (!response.shortcuts) {
        throw AException("The portal has reported no shortcuts");
    }
    for (const auto& shortcut : *response.shortcuts) {
        if (shortcut.id != shortcutId) {
            continue;
        }
        if (!shortcut.triggerDescription) {
            throw AException("The portal has reported no trigger for the shortcut");
        }
        return *shortcut.triggerDescription;
    }
    throw Declined("The shortcut was not approved");
}

AFuture<AGlobalShortcutsPortal::Response> AGlobalShortcutsPortal::createSession(_<Bus> state, Attempt attempt) {
    try {
        co_return co_await answered(
            Bus::call(state, attempt, "CreateSession", Bus::options({ { "session_handle_token", attempt.by } })));
    } catch (const AException& e) {
        const auto answer = visitRootCause(e, [](const AException& failure) -> AOptional<AString> {
            const auto refusal = dynamic_cast<const Refused*>(&failure);
            if (refusal && refusal->name() == ERROR_NOT_ALLOWED) {
                return refusal->answer();
            }
            return std::nullopt;
        });
        if (!answer) {
            throw;
        }
        // with no cause: the desktop has told how it is, not failed
        throw AGlobalShortcut::Unavailable(
            "The desktop keeps global shortcuts for applications it has started itself; start this one from its "
            "desktop entry (\"{}\")"_format(*answer),
            nullptr);
    }
}

/**
 * @return the Response of a request.
 * @throws Declined the request has been taken away before the portal has answered.
 */
AFuture<AGlobalShortcutsPortal::Response> AGlobalShortcutsPortal::answered(AFuture<Response> response) {
    try {
        co_return co_await std::move(response);
    } catch (const AInvocationTargetException& e) {
        if (e.causedBy() != nullptr) {
            throw;   // the portal has failed
        }
    }
    // outside the handler: an exception made inside one reports the caught one as its cause
    throw Declined("The shortcut was cancelled");
}

AFuture<AString> AGlobalShortcutsPortal::bind(Request request) {
    unbind();   // replaces the previous shortcut, a request in progress included
    const auto state = mBus;
    const Attempt attempt { .by = Bus::newToken(), .epoch = state->epoch.load() };

    // whoever has asked for the shortcut is gone: the user is not asked about it any longer, and the coroutine
    // waiting for the portal is let out
    auto ask = [state, attempt, request = std::move(request)](AFuture<AString>::Resolver result) mutable {
        result.onCancel([state, attempt] { Bus::releaseOf(state, attempt.by); });
        result.supplyFrom(bindSteps(state, attempt, std::move(request)));
    };
    return AFuture<AString>::create(std::move(ask));
}

AFuture<AString> AGlobalShortcutsPortal::bindSteps(_<Bus> state, Attempt attempt, Request request) {
    dbusThread()->enqueue([state, by = attempt.by] { state->startSession(by); });
    bool bound = false;
    AUI_DEFER {
        // cancelled, failed or declined: the session is not needed
        if (!bound) {
            Bus::releaseOf(state, attempt.by);
        }
    };

    // Starts the portal if it is not running yet.
    co_await portalVersion();

    // The portal signs its signals with its unique name.
    const auto owner = co_await askBus<std::string>(DAEMON_OF_BUS.named("GetNameOwner"), AString(PORTAL));
    dbusThread()->enqueue([state, owner] { state->portalOwner = owner; });

    const auto created = co_await answered(createSession(state, attempt));
    if (created.status != 0) {
        throw AException("The portal has failed to create a shortcut session (status {})"_format(created.status));
    }
    const auto session = requireString(created.values, "session_handle");

    // the portal that has answered is the one to report the shortcut from, and the one whose end takes it away
    dbusThread()->enqueue([state, by = attempt.by, session, owner = created.sender] {
        if (state->sessionBy == by) {
            state->sessionPath = session;
            state->sessionOwner = owner;
        }
    });

    const AVector<Shortcut> shortcuts { Shortcut {
      .id = request.id,
      .description = std::move(request.description),
      .preferredTrigger = std::move(request.preferredTrigger) } };
    const auto response = co_await answered(Bus::call(
        state, attempt, "BindShortcuts", {}, aui::dbus::ObjectPath(session.c_str()), shortcuts, request.parentWindow));
    if (response.status != 0) {
        if (response.status == 1) {
            throw Declined("The shortcut was cancelled");
        }
        throw AException("The portal has failed to set the shortcut up (status {})"_format(response.status));
    }

    bound = true;
    co_return triggerOf(response, request.id);
}
