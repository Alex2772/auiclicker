#include <gtest/gtest.h>

#include <AUI/IO/AFileOutputStream.h>
#include <AUI/IO/APath.h>
#include <AUI/Thread/AEventLoop.h>
#include <AUI/Thread/AThread.h>
#include <AUI/Util/ARandom.h>
#include <AUI/Util/kAUI.h>

#include "AAutoclicker.h"
#include "WaitFor.h"

using namespace std::chrono_literals;

namespace {
constexpr auto TRIGGER = "Ctrl+F6";

/**
 * @brief A global shortcut that approves every request; the test presses it.
 */
class AFakeShortcut : public AGlobalShortcut {
public:
    AFuture<> checkAvailability() override { return AFuture<>::fromValue(); }

    AFuture<AString> bind(Request request) override {
        requests << std::move(request);
        return AFuture<AString>::fromValue(AString(TRIGGER));
    }

    void unbind() override { ++mUnbinds; }

    /**
     * @brief The user has pressed the shortcut.
     */
    void press() { emit activated("toggle"); }

    /**
     * @brief The user has released the shortcut.
     */
    void release() { emit deactivated("toggle"); }

    /**
     * @brief The platform has taken the shortcut away.
     */
    void revoke() { emit revoked; }

    AVector<Request> requests;
    int mUnbinds = 0;
};

/**
 * @brief A global shortcut that fails every request the way the test says.
 */
class AFailingShortcut : public AGlobalShortcut {
public:
    AFuture<> checkAvailability() override {
        return mMissing ? AFuture<>::fromException(mMissing) : AFuture<>::fromValue();
    }

    AFuture<AString> bind(Request) override {
        ++mRequests;
        return AFuture<AString>::fromException(mFailure);
    }

    void unbind() override {}

    /**
     * @brief What the platform answers to a request: the user has dismissed the dialog, unless the test says otherwise.
     */
    std::exception_ptr mFailure = std::make_exception_ptr(AGlobalShortcut::Declined("The dialog is dismissed"));

    /**
     * @brief What checkAvailability() fails with; empty when the platform provides global shortcuts.
     */
    std::exception_ptr mMissing;

    int mRequests = 0;
};

/**
 * @brief A device that remembers the clicks instead of sending them to the system.
 */
class AFakeInjector : public AObject, public AInputInjector {
public:
    static _<AFakeInjector> make() { return _new<AFakeInjector>(); }

    struct Event {
        MouseButton button;

        /**
         * @brief When the event has happened, relative to the creation of the device.
         */
        std::chrono::steady_clock::duration at;
        bool pressed;
    };

    void press(MouseButton button) override {
        mHeld[button] += 1;
        record(button, true);
    }

    void release(MouseButton button) override {
        mHeld[button] -= 1;
        record(button, false);
    }

    /**
     * @brief Whether the button is pressed at the moment.
     */
    bool isPressed(MouseButton button) const {
        const auto holds = mHeld.find(button);
        return holds != mHeld.end() && holds->second > 0;
    }

    const AVector<Event>& events() const noexcept { return mEvents; }

private:
    AMap<MouseButton, int> mHeld;
    std::chrono::steady_clock::time_point mCreatedAt = std::chrono::steady_clock::now();
    AVector<Event> mEvents;

    void record(MouseButton button, bool pressed) {
        mEvents << Event { .button = button, .at = std::chrono::steady_clock::now() - mCreatedAt, .pressed = pressed };
    }
};

std::chrono::milliseconds between(const AFakeInjector::Event& from, const AFakeInjector::Event& to) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(to.at - from.at);
}
}   // namespace

/**
 * @brief A clicker on a device that records the clicks.
 */
class AutoclickerTest : public testing::Test {
protected:
    _<AFakeShortcut> mShortcut = _new<AFakeShortcut>();
    _<AFakeInjector> mInjector = AFakeInjector::make();
    _<AAutoclicker> mClicker;

    /**
     * @brief The settings file of this test alone: there is none when the test begins, and whatever the test saves is
     * not left for the next one.
     */
    APath mSettingsFile;

    void SetUp() override {
        mSettingsFile = APath::processTemporaryDir() / "auiclicker-test-{}.json"_format(ARandom().nextUuid());
        mClicker = _new<AAutoclicker>(mShortcut, mSettingsFile);
        mClicker->adoptInjector(mInjector);
        mClicker->settings.intervalMs = 20;
        mClicker->settings.holdMs = 5;
    }

    void TearDown() override {
        mClicker = nullptr;   // with its save timer
        if (mSettingsFile.isRegularFileExists()) {
            mSettingsFile.removeFile();
        }
    }

    /**
     * @brief Waits until the clicker has made `clicks` clicks.
     */
    bool made(std::uint64_t clicks) {
        const auto ok = waitFor([&] { return *mClicker->clicksMade >= clicks; });
        EXPECT_TRUE(ok)
            << "made " << *mClicker->clicksMade << " clicks, running=" << *mClicker->running << ", device made "
            << mInjector->events().size() << " events";
        return ok;
    }
};

TEST_F(AutoclickerTest, StartRequiresDevice) {
    auto deviceless = _new<AAutoclicker>(mShortcut, mSettingsFile);
    deviceless->start();
    EXPECT_FALSE(*deviceless->running);
    EXPECT_FALSE(*deviceless->canClick);
}

TEST_F(AutoclickerTest, KeptDeviceIsNotReplaced) {
    // a clicker driven by somebody else than the user of the desktop: the device it has is the only one it ever
    // uses, whatever asks for another one
    mClicker->keepCurrentInjector();

    mClicker->requestInjector(InjectorAccess::ELEVATE_IF_NEEDED);
    mClicker->requestInjector(InjectorAccess::DIRECT_ONLY);

    EXPECT_TRUE(std::holds_alternative<injector::Ready>(*mClicker->injector));
    mClicker->start();
    EXPECT_TRUE(made(2)) << "it is the device of the test that clicks";
}

TEST_F(AutoclickerTest, ClicksUntilStopped) {
    mClicker->start();
    EXPECT_TRUE(*mClicker->running);

    ASSERT_TRUE(made(4)) << "clicks are made while the clicker runs";
    mClicker->stop();
    EXPECT_FALSE(*mClicker->running);

    const auto madeBefore = *mClicker->clicksMade;
    EXPECT_FALSE(waitFor([&] { return *mClicker->clicksMade > madeBefore; }, 150ms)) << "clicks go on after stop";
    EXPECT_FALSE(mInjector->isPressed(MouseButton::LEFT));
}

TEST_F(AutoclickerTest, StartTwiceDoesNotRestart) {
    mClicker->start();
    ASSERT_TRUE(made(2));

    mClicker->start();

    EXPECT_GE(*mClicker->clicksMade, 2u) << "the counter is reset by a second start";
    EXPECT_TRUE(made(4));
}

TEST_F(AutoclickerTest, StopReleasesTheButtonAtOnce) {
    mClicker->settings.intervalMs = 100;
    mClicker->settings.holdMs = 40;   // the loop sleeps in its press for 40ms
    mClicker->start();
    ASSERT_TRUE(waitFor([&] { return mInjector->isPressed(MouseButton::LEFT); }));

    mClicker->stop();
    EXPECT_FALSE(mInjector->isPressed(MouseButton::LEFT)) << "the loop is asleep, the button can't wait for it";
}

TEST_F(AutoclickerTest, StopsByItselfAfterTheRequestedCount) {
    mClicker->settings.repeatForever = false;
    mClicker->settings.repeatCount = 5;

    mClicker->start();

    ASSERT_TRUE(waitFor([&] { return !*mClicker->running; })) << "the clicker has to stop by itself";
    EXPECT_EQ(*mClicker->clicksMade, 5u);
    EXPECT_EQ(mInjector->events().size(), 10u) << "every click is a press and a release";
}

TEST_F(AutoclickerTest, DoubleClickMakesPairs) {
    mClicker->settings.intervalMs = 100;
    mClicker->settings.repeatForever = false;
    mClicker->settings.repeatCount = 4;
    mClicker->settings.type = ClickType::DOUBLE;

    mClicker->start();
    ASSERT_TRUE(waitFor([&] { return !*mClicker->running; }));

    const auto& events = mInjector->events();
    ASSERT_EQ(events.size(), 8u);
    for (size_t i = 0; i < events.size(); ++i) {
        EXPECT_EQ(events[i].pressed, i % 2 == 0) << "presses and releases alternate";
    }
    const auto insidePair = between(events[0], events[2]);
    const auto betweenPairs = between(events[2], events[4]);
    EXPECT_LT(insidePair, betweenPairs) << "the two clicks of a pair are closer to each other than to the next pair";
}

TEST_F(AutoclickerTest, ClicksWithTheChosenButton) {
    mClicker->settings.button = MouseButton::RIGHT;
    mClicker->settings.repeatForever = false;
    mClicker->settings.repeatCount = 1;

    mClicker->start();
    ASSERT_TRUE(waitFor([&] { return !*mClicker->running; }));

    ASSERT_EQ(mInjector->events().size(), 2u);
    EXPECT_EQ(mInjector->events()[0].button, MouseButton::RIGHT);
}

TEST_F(AutoclickerTest, HotkeyToggles) {
    mClicker->settings.hotkeyMode = HotkeyMode::TOGGLE;

    mShortcut->press();
    EXPECT_TRUE(*mClicker->running);
    mShortcut->release();
    EXPECT_TRUE(*mClicker->running) << "a releasing of the key means nothing in the toggle mode";
    ASSERT_TRUE(made(2));

    mShortcut->press();
    EXPECT_FALSE(*mClicker->running);
}

TEST_F(AutoclickerTest, HotkeyHolds) {
    mClicker->settings.hotkeyMode = HotkeyMode::HOLD;

    mShortcut->press();
    EXPECT_TRUE(*mClicker->running);
    ASSERT_TRUE(made(2));

    mShortcut->release();
    EXPECT_FALSE(*mClicker->running);
    EXPECT_FALSE(mInjector->isPressed(MouseButton::LEFT));
}

TEST_F(AutoclickerTest, BindingReportsTheTrigger) {
    EXPECT_TRUE(std::holds_alternative<hotkey::Unbound>(*mClicker->hotkey));

    mClicker->bindHotkey("x11:1234");

    ASSERT_TRUE(waitFor([&] { return std::holds_alternative<hotkey::Bound>(*mClicker->hotkey); }));
    EXPECT_EQ(std::get<hotkey::Bound>(*mClicker->hotkey).trigger, AString(TRIGGER));
    ASSERT_EQ(mShortcut->requests.size(), 1u);
    EXPECT_EQ(mShortcut->requests.first().id, "toggle");
    EXPECT_EQ(mShortcut->requests.first().preferredTrigger, "CTRL+F6");
    EXPECT_EQ(mShortcut->requests.first().parentWindow, "x11:1234");
}

TEST_F(AutoclickerTest, DismissedHotkeyCanBeSetUpAgain) {
    const auto shortcut = _new<AFailingShortcut>();
    const auto clicker = _new<AAutoclicker>(shortcut, mSettingsFile);

    clicker->bindHotkey("");

    ASSERT_TRUE(waitFor([&] { return std::holds_alternative<hotkey::Unbound>(*clicker->hotkey); }));
    EXPECT_EQ(std::get<hotkey::Unbound>(*clicker->hotkey).reason, "The dialog is dismissed");
    clicker->bindHotkey("");
    EXPECT_EQ(shortcut->mRequests, 2) << "the user may make another choice in the dialog";
}

TEST_F(AutoclickerTest, RefusedHotkeyIsNotAskedForAgain) {
    const auto shortcut = _new<AFailingShortcut>();
    shortcut->mFailure =
        std::make_exception_ptr(AGlobalShortcut::Unavailable("Start the application from its desktop entry"));
    const auto clicker = _new<AAutoclicker>(shortcut, mSettingsFile);

    clicker->bindHotkey("");

    // the platform does not serve the application: there is no shortcut to set up
    ASSERT_TRUE(waitFor([&] { return std::holds_alternative<hotkey::Unavailable>(*clicker->hotkey); }));
    EXPECT_EQ(std::get<hotkey::Unavailable>(*clicker->hotkey).reason, "Start the application from its desktop entry");
    clicker->bindHotkey("");
    EXPECT_EQ(shortcut->mRequests, 1) << "to ask again is to be refused again";
}

TEST_F(AutoclickerTest, MissingShortcutsAreNotAskedFor) {
    const auto shortcut = _new<AFailingShortcut>();
    shortcut->mMissing = std::make_exception_ptr(AGlobalShortcut::Unavailable("There is no portal"));
    const auto clicker = _new<AAutoclicker>(shortcut, mSettingsFile);

    clicker->prepareHotkey("");

    ASSERT_TRUE(waitFor([&] { return std::holds_alternative<hotkey::Unavailable>(*clicker->hotkey); }));
    EXPECT_EQ(std::get<hotkey::Unavailable>(*clicker->hotkey).reason, "There is no portal");
    EXPECT_EQ(shortcut->mRequests, 0) << "the user is asked about a shortcut the platform can't provide";
}

TEST_F(AutoclickerTest, RevokedHotkeyIsReported) {
    mClicker->bindHotkey("");
    ASSERT_TRUE(waitFor([&] { return std::holds_alternative<hotkey::Bound>(*mClicker->hotkey); }));

    mShortcut->revoke();
    EXPECT_TRUE(std::holds_alternative<hotkey::Unbound>(*mClicker->hotkey));
}

TEST_F(AutoclickerTest, ChangedIntervalAppliesWhileClicking) {
    mClicker->settings.intervalMs = 150;
    mClicker->start();
    ASSERT_TRUE(made(2));

    mClicker->settings.intervalMs = 20;
    const auto startedAt = std::chrono::steady_clock::now();
    ASSERT_TRUE(made(5));
    // 3 clicks at 20ms; at the old interval they would have taken at least 300ms
    EXPECT_LT(std::chrono::steady_clock::now() - startedAt, 250ms);
}

/**
 * @return whether the property holds `value` already.
 */
bool settlesTo(const AProperty<int>& property, int value) {
    return waitFor([&] { return *property == value; });
}

TEST_F(AutoclickerTest, SettingsStayWithinTheirRanges) {
    // typed by hand: the nearest value the clicker works with is used, and reported like any other change
    mClicker->settings.intervalMs = 0;
    EXPECT_TRUE(settlesTo(mClicker->settings.intervalMs, INTERVAL_MS_RANGE.min))
        << "interval " << *mClicker->settings.intervalMs;

    mClicker->settings.intervalMs = 99'999'999;
    EXPECT_TRUE(settlesTo(mClicker->settings.intervalMs, INTERVAL_MS_RANGE.max))
        << "interval " << *mClicker->settings.intervalMs;

    mClicker->settings.holdMs = -1;
    EXPECT_TRUE(settlesTo(mClicker->settings.holdMs, HOLD_MS_RANGE.min))
        << "press duration " << *mClicker->settings.holdMs;

    mClicker->settings.repeatCount = -5;
    EXPECT_TRUE(settlesTo(mClicker->settings.repeatCount, REPEAT_COUNT_RANGE.min))
        << "repeat count " << *mClicker->settings.repeatCount;

    // an invalid value followed by a valid one right away: the valid one stays
    mClicker->settings.intervalMs = 0;
    mClicker->settings.intervalMs = 123;
    AThread::processMessages();
    EXPECT_EQ(*mClicker->settings.intervalMs, 123);
    EXPECT_FLOAT_EQ(*mClicker->clicksPerSecond, 1'000.0f / 123.0f);
}

TEST_F(AutoclickerTest, SettingsOutOfRangeOnDiskAreBroughtBack) {
    const auto file = APath::processTemporaryDir() / "auiclicker-broken-settings.json";
    {
        const auto text = R"({"intervalMs":-50,"jitterMs":999999,"holdMs":999999,"repeatCount":0})"_as;
        AFileOutputStream out(file);
        out.write(text.data(), text.length());
    }
    const auto clicker = _new<AAutoclicker>(mShortcut, file);

    EXPECT_EQ(*clicker->settings.intervalMs, INTERVAL_MS_RANGE.min);
    EXPECT_EQ(*clicker->settings.jitterMs, JITTER_MS_RANGE.max);
    EXPECT_EQ(*clicker->settings.holdMs, HOLD_MS_RANGE.max);
    EXPECT_EQ(*clicker->settings.repeatCount, REPEAT_COUNT_RANGE.min);
    file.removeFile();
}

TEST_F(AutoclickerTest, SettingsAreSavedAndRestored) {
    const auto file = APath::processTemporaryDir() / "auiclicker-settings.json";
    {
        const auto clicker = _new<AAutoclicker>(mShortcut, file);
        clicker->settings.intervalMs = 333;
        clicker->settings.button = MouseButton::RIGHT;
        clicker->settings.type = ClickType::DOUBLE;
        clicker->settings.repeatForever = false;
        clicker->settings.repeatCount = 7;
        clicker->settings.hotkeyMode = HotkeyMode::HOLD;

        // the save follows the last change by a moment
        EXPECT_TRUE(waitFor([&] { return file.isRegularFileExists(); })) << "the settings are not saved";
    }
    const auto restored = _new<AAutoclicker>(mShortcut, file);
    file.removeFile();

    EXPECT_EQ(*restored->settings.intervalMs, 333);
    EXPECT_EQ(*restored->settings.button, MouseButton::RIGHT);
    EXPECT_EQ(*restored->settings.type, ClickType::DOUBLE);
    EXPECT_FALSE(*restored->settings.repeatForever);
    EXPECT_EQ(*restored->settings.repeatCount, 7);
    EXPECT_EQ(*restored->settings.hotkeyMode, HotkeyMode::HOLD);
}
