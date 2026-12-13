#include "AAutoclicker.h"

#include "RootCause.h"

#include <AUI/IO/AFileInputStream.h>
#include <AUI/IO/AFileOutputStream.h>
#include <AUI/Logging/ALogger.h>
#include <AUI/Thread/AThread.h>
#include <AUI/Util/kAUI.h>

#include <algorithm>
#include <cmath>

using namespace std::chrono_literals;

namespace {
constexpr auto LOG_TAG = "clicker";
constexpr std::string_view HOTKEY_ID = "toggle";
constexpr std::string_view PREFERRED_TRIGGER = "CTRL+F6";
}   // namespace

AAutoclicker::AAutoclicker(_<AGlobalShortcut> shortcut, APath settingsFile)
  : mHotkey(std::move(shortcut)), mSettingsFile(std::move(settingsFile)), mSaveTimer(_new<ATimer>(500ms)) {
    setSlotsCallsOnlyOnMyThread(true);
    keepSettingsInRange();
    loadSettings();

    // AUI reports a failed future as unhandled unless told otherwise, be it handled by the window or not
    mRequests.setOnException([this](const AException& e) { ALogger::warn(LOG_TAG) << rootCauseMessage(e); });

    connect(mHotkey->activated, this, [this] { onHotkey(true); });
    connect(mHotkey->deactivated, this, [this] { onHotkey(false); });
    connect(mHotkey->triggerChanged, this, [this](const AString& trigger) {
        hotkey = hotkey::Bound { .trigger = trigger };
    });
    connect(mHotkey->revoked, this, [this] {
        hotkey = hotkey::Unbound { .reason = "The system has taken the shortcut away" };
    });
    connect(mTiming.changed, this, [this] {
        // the loop is asleep for the old interval; a new loop applies the new one right away
        if (*running) {
            stop();
            start();
        }
    });
    connect(mSettingsSnapshot.changed, this, [this] { mSaveTimer->restart(); });
    connect(mSaveTimer->fired, this, [this] {
        mSaveTimer->stop();
        saveSettings();
    });

    // A precomputed property watches the settings it is made of after its first evaluation only
    static_cast<void>(mTiming.value());
    static_cast<void>(mSettingsSnapshot.value());
}

AAutoclicker::~AAutoclicker() {
    stop();
    mHotkey->unbind();
}

void AAutoclicker::keepSettingsInRange() {
    const auto keep = [this](AProperty<int>& property, const SettingRange& range) {
        connect(property.changed, this, [this, &property, range](int value) {
            if (value >= range.min && value <= range.max) {
                return;
            }
            // AUI does not let a signal report a value assigned by its own slot: the value is corrected right after,
            // as it is by then (other values may have come in the meantime). Taken here, not where the slot is made:
            // the clicker is not owned by anybody yet at that point.
            AThread::current()->enqueue([owner = aui::ptr::weak_from_this(this), &property, range] {
                if (const auto alive = owner.lock()) {
                    property = std::clamp(*property, range.min, range.max);
                }
            });
        });
    };
    keep(settings.intervalMs, INTERVAL_MS_RANGE);
    keep(settings.jitterMs, JITTER_MS_RANGE);
    keep(settings.holdMs, HOLD_MS_RANGE);
    keep(settings.repeatCount, REPEAT_COUNT_RANGE);
}

void AAutoclicker::loadSettings() {
    if (!mSettingsFile.isRegularFileExists()) {
        return;
    }
    try {
        aui::from_json(AJson::fromStream(_new<AFileInputStream>(mSettingsFile)), settings);
        clampToRanges(settings);
    } catch (const AException& e) {
        ALogger::warn(LOG_TAG) << "Can't load the settings, the defaults are used instead: " << e;
    }
}

void AAutoclicker::saveSettings() {
    try {
        const auto text = AJson::toString(*mSettingsSnapshot);
        const auto complete = APath(AString(mSettingsFile) + ".tmp");
        {
            AFileOutputStream file(complete);
            file.write(text.toStdString().data(), text.length());
        }   // closed: the previous settings are replaced by a file that is written to the end
        APath::move(complete, mSettingsFile);
    } catch (const AException& e) {
        ALogger::err(LOG_TAG) << "Can't save the settings: " << e;
    }
}

void AAutoclicker::requestInjector(InjectorAccess access) {
    if (mInjectorIsKept || std::holds_alternative<injector::RequestingAccess>(*injector)) {
        return;
    }
    injector = injector::RequestingAccess {};
    mRequests
        << openInputInjector(access)
               .onValue([this](const InjectorOpenResult& result) {
                   if (const auto opened = std::get_if<_<AInputInjector>>(&result)) {
                       adoptInjector(*opened);
                   } else {
                       injector = std::get<injector::Unavailable>(result);
                   }
               })
               .onException([this](const AException& e) {
                   injector = injector::Unavailable { .reason = rootCauseMessage(e) };
               });
}

void AAutoclicker::adoptInjector(_<AInputInjector> device) {
    mInjector = std::move(device);
    mInjectorReadyAt = std::chrono::steady_clock::now() + INJECTOR_WARM_UP;
    injector = injector::Ready {};
}

void AAutoclicker::prepareHotkey(AString parentWindow) {
    if (std::holds_alternative<hotkey::Binding>(*hotkey)) {
        return;
    }
    mRequests
        << mHotkey->checkAvailability()
               .then([this, parentWindow = std::move(parentWindow)]() mutable {
                   return bindHotkeyAsync(std::move(parentWindow));
               })
               .onException([this](const AException& e) {
                   hotkey = hotkey::Unavailable { .reason = rootCauseMessage(e) };
               });
}

void AAutoclicker::bindHotkey(AString parentWindow) {
    if (std::holds_alternative<hotkey::Binding>(*hotkey) || std::holds_alternative<hotkey::Unavailable>(*hotkey)) {
        return;
    }
    mRequests << bindHotkeyAsync(std::move(parentWindow));
}

AFuture<> AAutoclicker::bindHotkeyAsync(AString parentWindow) {
    hotkey = hotkey::Binding {};
    try {
        const auto trigger = co_await mHotkey->bind(
            { .id = AString(HOTKEY_ID),
              .description = "Start or stop clicking",
              .preferredTrigger = AString(PREFERRED_TRIGGER),
              .parentWindow = parentWindow });
        hotkey = hotkey::Bound { .trigger = trigger };
    } catch (const AException& e) {
        // the desktop has told it serves no such application: to ask again is to be told so again
        const auto unavailable = visitRootCause(e, [](const AException& failure) {
            return dynamic_cast<const AGlobalShortcut::Unavailable*>(&failure) != nullptr;
        });
        if (unavailable) {
            hotkey = hotkey::Unavailable { .reason = rootCauseMessage(e) };
        } else {
            hotkey = hotkey::Unbound { .reason = rootCauseMessage(e) };
        }
    }
}

void AAutoclicker::onHotkey(bool pressed) {
    switch (*settings.hotkeyMode) {
        case HotkeyMode::TOGGLE:
            if (pressed) {
                toggle();
            }
            break;
        case HotkeyMode::HOLD:
            if (pressed) {
                start();
            } else {
                stop();
            }
            break;
    }
}

void AAutoclicker::start() {
    if (!*canClick || *running) {
        return;
    }
    clicksMade = 0;
    running = true;
    mLoop = clickLoop();
}

void AAutoclicker::stop() {
    running = false;
    if (mHeld) {
        mHeld->release();   // the loop may be asleep for a while before it unwinds
    }
    mLoop = nullptr;
}

void AAutoclicker::toggle() {
    if (*running) {
        stop();
    } else {
        start();
    }
}

void AAutoclicker::Press::release() {
    if (std::exchange(released, true)) {
        return;
    }
    try {
        injector->release(button);
    } catch (const AException& e) {
        ALogger::err(LOG_TAG) << "Can't release the mouse button: " << e;
    }
}

std::chrono::milliseconds AAutoclicker::holdTime() const {
    // a press can't take the whole interval: the next click needs a gap
    const auto longest = std::chrono::milliseconds(*settings.intervalMs) / 2;
    return std::max(std::chrono::milliseconds(1), std::min(std::chrono::milliseconds(*settings.holdMs), longest));
}

std::chrono::milliseconds AAutoclicker::timeLeftAfter(std::chrono::steady_clock::time_point groupStartedAt) {
    const auto jitter = *settings.jitterMs;
    int deviation = 0;
    if (jitter > 0) {
        // the click is as likely to come earlier than the interval as later
        const auto spread = static_cast<double>(jitter);
        deviation = static_cast<int>(std::llround(mRandom.nextDouble(-spread, spread)));
    }
    const auto interval = std::max(1, *settings.intervalMs + deviation);

    const auto passed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - groupStartedAt);
    return std::max(1ms, std::chrono::milliseconds(interval) - passed);
}

AFuture<> AAutoclicker::clickLoop() {
    try {
        // the compositor needs a moment to notice a freshly created device
        const auto warmUp = mInjectorReadyAt - std::chrono::steady_clock::now();
        if (warmUp > std::chrono::steady_clock::duration::zero()) {
            co_await AThread::asyncSleep(std::chrono::duration_cast<std::chrono::milliseconds>(warmUp));
        }

        AOptional<std::uint64_t> clicksLeft;
        if (!*settings.repeatForever) {
            clicksLeft = static_cast<std::uint64_t>(*settings.repeatCount);
        }
        while (!clicksLeft || *clicksLeft > 0) {
            const auto groupStartedAt = std::chrono::steady_clock::now();
            const auto clicksPerGroup = static_cast<int>(*settings.type) + 1;
            for (int click = 0; click < clicksPerGroup && (!clicksLeft || *clicksLeft > 0); ++click) {
                const auto press = _new<Press>(Press { .injector = mInjector, .button = *settings.button });
                press->injector->press(press->button);
                mHeld = press;
                AUI_DEFER { press->release(); };   // whatever stops the loop, the button is released
                co_await AThread::asyncSleep(holdTime());
                press->release();

                clicksMade = *clicksMade + 1;
                if (clicksLeft) {
                    --*clicksLeft;
                }
            }
            co_await AThread::asyncSleep(timeLeftAfter(groupStartedAt));
        }
    } catch (const AException& e) {
        // AThread::Interrupted of a stopped loop is not an AException: it leaves this coroutine untouched
        ALogger::err(LOG_TAG) << "Clicking has stopped: " << e;
        mHeld = nullptr;
        mInjector = nullptr;
        injector = injector::Unavailable { .reason = "The input device has failed: {}"_format(rootCauseMessage(e)) };
    }
    running = false;
}
