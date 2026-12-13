#if defined(AUICLICKER_FAKE_PORTAL)

#include <gtest/gtest.h>

#include <dbus/dbus.h>

#include <cstdlib>
#include <memory>
#include <semaphore>
#include <thread>

#include <AUI/Platform/linux/ADBus.h>
#include <AUI/Platform/unix/UnixIoThread.h>
#include <AUI/Thread/AThread.h>
#include <AUI/Util/ARaiiHelper.h>

#include "../tools/fake-portal/FakeGlobalShortcutsPortal.h"
#include "../src/RootCause.h"
#include "../tools/fake-portal/PrivateSessionBus.h"
#include "WaitFor.h"
#include "platform/linux/GlobalShortcutsPortal.h"

using namespace std::chrono_literals;

namespace {
constexpr auto PORTAL_PATH = "/org/freedesktop/portal/desktop";
constexpr auto GLOBAL_SHORTCUTS = "org.freedesktop.portal.GlobalShortcuts";

/**
 * @return whether the failure has started with an exception of the Exception class, whatever futures it has travelled
 * through.
 */
template <typename Exception>
bool hasStartedWith(const AException& e) {
    return visitRootCause(e, [](const AException& failure) {
        return dynamic_cast<const Exception*>(&failure) != nullptr;
    });
}
}   // namespace

/**
 * @brief The shortcut of the application talks to a portal that is played by the test, on a message bus of its own.
 * @details
 * The portal reports the outcome either after or before the method returns: both are legitimate, and real portals
 * differ, so every test runs in both worlds.
 */
class GlobalShortcutsPortalTest : public testing::TestWithParam<bool> {
protected:
    static void SetUpTestSuite() {
        try {
            static_cast<void>(bus());
        } catch (const AException& e) {
            GTEST_SKIP() << "no message bus of its own: " << e.getMessage().toStdString();
        }
        // before the session bus is opened for the first time in this process; the bus of the desktop is never touched
        setenv("DBUS_SESSION_BUS_ADDRESS", AString(bus().address()).toStdString().c_str(), 1);
    }

    void SetUp() override {
        portal = std::make_unique<AFakeGlobalShortcutsPortal>(AFakeGlobalShortcutsPortal::Options {
          .responseBeforeReturn = GetParam() });
        portal->start(bus().address());
        shortcut = AGlobalShortcutsPortal::make();
    }

    void TearDown() override {
        shortcut = nullptr;   // stops listening before the portal is gone
        portal.reset();
        // The bus takes the name of the portal back and reports that as soon as it sees the connection gone. AUI ends
        // its D-Bus thread at exit without waiting for the message the thread is processing, so the report is waited
        // for here, where the thread has all the time it needs.
        while (!portalIsGone()) {
            AThread::sleep(1ms);
        }
    }

    /**
     * @return whether the bus has taken the name of the portal back.
     * @details
     * Asked by a call whose answer comes after everything the bus has said to the application before. It fails while
     * the portal owns the name still, and that is the answer too.
     */
    static bool portalIsGone() {
        auto owner = ADBus::session().callWithResult<std::string>(
            AString("org.freedesktop.DBus"), AString("/org/freedesktop/DBus"), AString("org.freedesktop.DBus"),
            "GetNameOwner", AString("org.freedesktop.portal.Desktop"));
        try {
            static_cast<void>(*owner);
        } catch (const AException&) {
            return true;   // there is nobody to name
        }
        return false;
    }

    /**
     * @brief Sets the shortcut up with the keys the application asks for.
     */
    AFuture<AString> bind() {
        return shortcut->bind(
            { .id = "toggle",
              .description = "Start or stop clicking",
              .preferredTrigger = "CTRL+F6",
              .parentWindow = "x11:2a" });
    }

    /**
     * @brief Waits until the shortcut is set up, and requires it to succeed.
     */
    AString bound() {
        auto binding = bind();
        if (!waitFor([&] { return binding.hasResult(); })) {
            ADD_FAILURE() << "the portal has not answered";
            return {};
        }
        if (!binding.hasValue()) {
            ADD_FAILURE() << "the shortcut was not set up: " << rootMessage(binding);
            return {};
        }
        return *binding;
    }

    std::unique_ptr<AFakeGlobalShortcutsPortal> portal;
    _<AGlobalShortcutsPortal> shortcut;

    /**
     * @return the message bus of the tests; it is never stopped.
     * @details
     * The connection ADBus keeps to it lives until the process is gone, and takes it badly when the bus goes first
     * (the session bus of a desktop never does). The supervisor of the bus takes everything away when the process is
     * gone.
     */
    static APrivateSessionBus& bus() {
        static auto* bus = new APrivateSessionBus;
        return *bus;
    }

    static AString rootMessage(const AFuture<AString>& binding) {
        try {
            static_cast<void>(*binding);
        } catch (const AException& e) {
            return e.getMessage();
        }
        return "unknown failure";
    }
};

INSTANTIATE_TEST_SUITE_P(
    Response, GlobalShortcutsPortalTest, testing::Values(false, true),
    [](const testing::TestParamInfo<bool>& info) { return info.param ? "BeforeReturn" : "AfterReturn"; });

TEST_P(GlobalShortcutsPortalTest, ChecksAvailability) {
    auto checked = shortcut->checkAvailability();

    ASSERT_TRUE(waitFor([&] { return checked.hasResult(); }));
    EXPECT_FALSE(checked.hasException());
}

TEST_P(GlobalShortcutsPortalTest, BindsWithTheRequestedKeys) {
    const auto trigger = bound();

    EXPECT_EQ(trigger, "CTRL+F6");
    EXPECT_TRUE(portal->sessionPath().startsWith("/org/freedesktop/portal/desktop/session/"))
        << "the session is at " << portal->sessionPath();
    EXPECT_EQ(portal->parentWindow(), "x11:2a");
    const auto bindings = portal->bindings();
    ASSERT_EQ(bindings.size(), 1u);
    EXPECT_EQ(bindings.first().id, "toggle");
    EXPECT_EQ(bindings.first().description, "Start or stop clicking");
    EXPECT_EQ(bindings.first().preferredTrigger, AString("CTRL+F6"));
}

TEST_P(GlobalShortcutsPortalTest, DeclinedBindFailsAndClosesTheSession) {
    portal->decline(true);

    auto binding = bind();

    ASSERT_TRUE(waitFor([&] { return binding.hasResult(); }));
    ASSERT_TRUE(binding.hasException());
    try {
        static_cast<void>(*binding);
        FAIL() << "the shortcut is reported as bound";
    } catch (const AException& e) {
        EXPECT_TRUE(hasStartedWith<AGlobalShortcut::Declined>(e)) << "the failure is: " << e.getMessage();
    }

    // the session of a failed request is of no use: the portal must not keep it
    EXPECT_TRUE(waitFor([&] { return portal->closedSessions() == 1; })) << "the session is left open";
}

TEST_P(GlobalShortcutsPortalTest, RefusedSessionIsNotSomethingToAskAgain) {
    // as the real portal answers an application the desktop has not started from its desktop entry
    portal->refuseSessions(true);

    auto binding = bind();

    ASSERT_TRUE(waitFor([&] { return binding.hasResult(); }));
    ASSERT_TRUE(binding.hasException());
    try {
        static_cast<void>(*binding);
        FAIL() << "the shortcut is reported as bound";
    } catch (const AException& e) {
        // asking again can't change it, so it is not a failure of this request alone
        EXPECT_TRUE(hasStartedWith<AGlobalShortcut::Unavailable>(e)) << "the failure is: " << e.getMessage();
        EXPECT_TRUE(rootCauseMessage(e).contains("An app id is required")) << "the failure is: " << e.getMessage();
        EXPECT_TRUE(rootCauseMessage(e).contains("desktop entry")) << "the failure is: " << e.getMessage();
    }
    EXPECT_TRUE(portal->sessionPath().empty()) << "there is no session to keep";

    // served again, the application can have the shortcut
    portal->refuseSessions(false);
    EXPECT_EQ(bound(), "CTRL+F6");
}

TEST_P(GlobalShortcutsPortalTest, PressReachesTheShortcutOnTheMainThread) {
    bound();
    const auto testThread = std::this_thread::get_id();
    AVector<AString> pressed;
    AVector<std::thread::id> threads;
    AObject::connect(shortcut->activated, shortcut, [&](const AString& id) {
        pressed << id;
        threads << std::this_thread::get_id();
    });
    AVector<AString> released;
    AObject::connect(shortcut->deactivated, shortcut, [&](const AString& id) { released << id; });

    portal->activate();

    ASSERT_TRUE(waitFor([&] { return !pressed.empty(); }));
    EXPECT_EQ(pressed.first(), "toggle");
    ASSERT_EQ(threads.size(), 1u);
    EXPECT_EQ(threads.first(), testThread) << "the signals are reported on the thread the shortcut has been made on";

    portal->deactivate();
    ASSERT_TRUE(waitFor([&] { return !released.empty(); }));
    EXPECT_EQ(released.first(), "toggle");
}

TEST_P(GlobalShortcutsPortalTest, ChosenKeysAreReported) {
    bound();
    AVector<AString> triggers;
    AObject::connect(shortcut->triggerChanged, shortcut, [&](const AString& trigger) { triggers << trigger; });

    portal->chooseTrigger("Ctrl+Shift+F7");

    ASSERT_TRUE(waitFor([&] { return !triggers.empty(); }));
    EXPECT_EQ(triggers.first(), "Ctrl+Shift+F7");
}

TEST_P(GlobalShortcutsPortalTest, CancelledBindClosesTheDialogAndTheSession) {
    portal->leaveDialogOpen(true);
    int pressed = 0;
    AObject::connect(shortcut->activated, shortcut, [&] { ++pressed; });

    {
        auto binding = bind();
        ASSERT_TRUE(waitFor([&] { return !portal->pendingRequest().empty(); })) << "the dialog has not opened";
    }   // whoever has asked for the shortcut is gone, as it is when its window is closed

    // the user is not asked about a shortcut nobody waits for any longer
    EXPECT_TRUE(waitFor([&] { return portal->closedRequests() == 1; })) << "the dialog is left open";
    EXPECT_TRUE(waitFor([&] { return portal->closedSessions() == 1; })) << "the session is left open";
    EXPECT_EQ(pressed, 0);

    // what is left of the cancelled request does not stand in the way of the next one
    portal->leaveDialogOpen(false);
    EXPECT_EQ(bound(), "CTRL+F6");
}

TEST_P(GlobalShortcutsPortalTest, UnbindClosesTheDialogOfABindInProgress) {
    portal->leaveDialogOpen(true);
    auto binding = bind();
    ASSERT_TRUE(waitFor([&] { return !portal->pendingRequest().empty(); })) << "the dialog has not opened";

    shortcut->unbind();

    // whoever waits for the shortcut is told that there is nothing to wait for
    ASSERT_TRUE(waitFor([&] { return binding.hasResult(); }));
    ASSERT_TRUE(binding.hasException());
    try {
        static_cast<void>(*binding);
        FAIL() << "the shortcut is reported as bound";
    } catch (const AException& e) {
        EXPECT_TRUE(hasStartedWith<AGlobalShortcut::Declined>(e)) << "the failure is: " << e.getMessage();
    }
    EXPECT_TRUE(waitFor([&] { return portal->closedRequests() == 1; })) << "the dialog is left open";
    EXPECT_TRUE(waitFor([&] { return portal->closedSessions() == 1; })) << "the session is left open";

    // the shortcut can be set up again
    portal->leaveDialogOpen(false);
    EXPECT_EQ(bound(), "CTRL+F6");
}

TEST_P(GlobalShortcutsPortalTest, UnbindClosesTheSession) {
    bound();

    shortcut->unbind();

    EXPECT_TRUE(waitFor([&] { return portal->closedSessions() == 1; })) << "the session is left open on the portal";
    EXPECT_TRUE(portal->sessionPath().empty());
}

TEST_P(GlobalShortcutsPortalTest, RestartedPortalTakesTheShortcutAway) {
    bound();
    int revoked = 0;
    AObject::connect(shortcut->revoked, shortcut, [&] { ++revoked; });

    portal->restart();

    ASSERT_TRUE(waitFor([&] { return revoked > 0; }));

    // the shortcut has to be set up again, and it can be
    EXPECT_EQ(bound(), "CTRL+F6");
}

TEST_P(GlobalShortcutsPortalTest, SignalOfAStrangerIsIgnored) {
    bound();
    int pressed = 0;
    AObject::connect(shortcut->activated, shortcut, [&] { ++pressed; });

    // looks exactly like the signal of the portal, but comes from another connection: this one
    auto signal = aui::ptr::manage_shared(
        dbus_message_new_signal(PORTAL_PATH, GLOBAL_SHORTCUTS, "Activated"), dbus_message_unref);
    DBusMessageIter arguments;
    dbus_message_iter_init_append(signal.get(), &arguments);
    aui::dbus::iter_append(&arguments, aui::dbus::ObjectPath(portal->sessionPath().c_str()));
    aui::dbus::iter_append(&arguments, AString("toggle"));
    const std::uint64_t timestamp = 0;
    dbus_message_iter_append_basic(&arguments, DBUS_TYPE_UINT64, &timestamp);
    aui::dbus::iter_append(&arguments, AMap<AString, aui::dbus::Variant> {});
    UnixIoThread::inst().thread()->enqueue([connection = ADBus::session().handle(), signal] {
        dbus_connection_send(connection, signal.get(), nullptr);
    });

    AThread::sleep(300ms);
    AThread::processMessages();
    EXPECT_EQ(pressed, 0) << "anybody on the bus can send a signal; only the portal's ones count";

    portal->activate();
    ASSERT_TRUE(waitFor([&] { return pressed > 0; })) << "the real signal is ignored too";
    EXPECT_EQ(pressed, 1);
}

/**
 * @brief The portal is not running when the application asks for a shortcut: the bus starts it by that first call,
 * the way it starts the real one.
 */
class StartedPortalTest : public GlobalShortcutsPortalTest {
protected:
    void SetUp() override {
        portal = std::make_unique<AFakeGlobalShortcutsPortal>(AFakeGlobalShortcutsPortal::Options {
          .responseBeforeReturn = GetParam() });
        shortcut = AGlobalShortcutsPortal::make();   // there is no portal to talk to yet
    }
};

INSTANTIATE_TEST_SUITE_P(
    Start, StartedPortalTest, testing::Values(false, true),
    [](const testing::TestParamInfo<bool>& info) { return info.param ? "BeforeReturn" : "AfterReturn"; });

TEST_P(StartedPortalTest, TakingTheNameIsNotMistakenForARestart) {
    // The bus is not read by the application until the portal owns its name, so the report about that comes when the
    // session is asked for already.
    std::counting_semaphore held { 0 };
    UnixIoThread::inst().thread()->enqueue([&held] { held.try_acquire_for(3s); });

    auto binding = bind();
    portal->start(bus().address());
    held.release();

    ASSERT_TRUE(waitFor([&] { return binding.hasResult(); })) << "the portal has not answered";
    ASSERT_TRUE(binding.hasValue()) << "the shortcut was not set up: " << rootMessage(binding);
    int revoked = 0;
    AObject::connect(shortcut->revoked, shortcut, [&] { ++revoked; });
    int pressed = 0;
    AObject::connect(shortcut->activated, shortcut, [&] { ++pressed; });

    portal->activate();
    ASSERT_TRUE(waitFor([&] { return pressed > 0; })) << "the session is forgotten: the presses do not reach it";
    EXPECT_EQ(revoked, 0) << "the portal that has made the session is reported as gone";

    shortcut->unbind();

    EXPECT_TRUE(waitFor([&] { return portal->closedSessions() == 1; })) << "the session is left open on the portal";
}

TEST_P(StartedPortalTest, MissingPortalIsNotSomethingToAskAgain) {
    auto checked = shortcut->checkAvailability();

    ASSERT_TRUE(waitFor([&] { return checked.hasResult(); }));
    ASSERT_TRUE(checked.hasException());
    try {
        static_cast<void>(*checked);
        FAIL() << "the shortcut is reported as available";
    } catch (const AException& e) {
        // nothing starts a portal on the private bus: the desktop has none, and asking again can't change it
        EXPECT_TRUE(hasStartedWith<AGlobalShortcut::Unavailable>(e)) << "the failure is: " << e.getMessage();
        EXPECT_TRUE(rootCauseMessage(e).contains("no GlobalShortcuts portal")) << "the failure is: " << e.getMessage();
    }
}

#endif
