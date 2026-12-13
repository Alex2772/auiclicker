#pragma once

#include <AUI/Common/APropertyPrecomputed.h>
#include <AUI/Common/ATimer.h>
#include <AUI/IO/APath.h>
#include <AUI/Json/AJson.h>
#include <AUI/Thread/AAsyncHolder.h>
#include <AUI/Util/ARandom.h>

#include "ClickSettings.h"
#include "platform/AGlobalShortcut.h"
#include "platform/InputInjector.h"

/**
 * @brief The clicker: its settings, the state of what it depends on, and the clicking itself.
 * @details
 * Lives on the main thread; the properties are exposed for the views to bind to.
 */
class AAutoclicker : public AObject {
public:
    /**
     * @param hotkey global shortcut of the platform.
     * @param settingsFile where the settings are stored between runs.
     */
    AAutoclicker(_<AGlobalShortcut> hotkey, APath settingsFile);

    ~AAutoclicker() override;

    ClickSettings settings;

    /**
     * @brief Whether the clicks are being made.
     */
    AProperty<bool> running = false;

    /**
     * @brief Clicks made since the last start.
     */
    AProperty<std::uint64_t> clicksMade = 0;

    /**
     * @brief Availability of the input injector.
     */
    AProperty<InjectorStatus> injector = injector::Unavailable { .reason = "The input device is not opened yet" };

    /**
     * @brief Availability of the global shortcut.
     */
    AProperty<HotkeyStatus> hotkey = hotkey::Unbound { .reason = "The shortcut is not checked yet" };

    /**
     * @brief Whether clicks can be made, i.e. the input device works.
     */
    APropertyPrecomputed<bool> canClick = [this] { return std::holds_alternative<injector::Ready>(*injector); };

    /**
     * @brief Clicks per second at the current interval.
     */
    APropertyPrecomputed<float> clicksPerSecond = [this] {
        return 1'000.0f / static_cast<float>(*settings.intervalMs);
    };

    /**
     * @brief Opens the input device; the outcome is reported by the injector property.
     */
    void requestInjector(InjectorAccess access);

    /**
     * @brief Makes the clicker use a device that is ready already, i.e. one made by a test.
     */
    void adoptInjector(_<AInputInjector> device);

    /**
     * @brief Makes requestInjector() do nothing: the device the clicker has is the only one it ever uses.
     * @details
     * For a clicker driven by somebody else than the user of the desktop: its clicks must not reach the system,
     * whatever buttons are pressed.
     */
    void keepCurrentInjector() { mInjectorIsKept = true; }

    /**
     * @brief Checks that the platform provides global shortcuts and, if it does, sets the shortcut up.
     * @param parentWindow window the platform should attach its dialog to; empty for none.
     */
    void prepareHotkey(AString parentWindow);

    /**
     * @brief Lets the user choose the keys of the shortcut.
     * @param parentWindow window the platform should attach its dialog to; empty for none.
     */
    void bindHotkey(AString parentWindow);

    void start();
    void stop();
    void toggle();

private:
    /**
     * @brief Values the click loop reads between two clicks.
     */
    struct Timing {
        int intervalMs;
        int jitterMs;
        int holdMs;
        ClickType type;

        bool operator==(const Timing&) const noexcept = default;
    };

    /**
     * @brief A press of a mouse button that is not released yet.
     * @details
     * Shared by the click loop and stop(): the loop may be suspended in a sleep when stop() comes, and the button
     * can't wait until it wakes up. The press owns the device while it exists, so the click loop can release it even
     * after the clicker is destroyed.
     */
    struct Press {
        _<AInputInjector> injector;
        MouseButton button;
        bool released = false;

        /**
         * @brief Releases the press unless it is released already.
         */
        void release();
    };

    _<AGlobalShortcut> mHotkey;
    _<AInputInjector> mInjector;
    bool mInjectorIsKept = false;
    _<Press> mHeld;

    /**
     * @brief Keeps the requests to the platform alive while they are in progress.
     */
    AAsyncHolder mRequests;

    /**
     * @brief The click loop while it runs.
     */
    AFuture<> mLoop = nullptr;

    /**
     * @brief When the compositor is expected to have noticed the freshly created device.
     */
    std::chrono::steady_clock::time_point mInjectorReadyAt {};

    ARandom mRandom;
    APath mSettingsFile;

    /**
     * @brief The settings as they are stored; a change of it is saved.
     */
    APropertyPrecomputed<AJson> mSettingsSnapshot = [this] { return aui::to_json(settings); };

    /**
     * @brief A change of it while clicking restarts the clicking, so that it applies right away.
     */
    APropertyPrecomputed<Timing> mTiming = [this] {
        return Timing {
            .intervalMs = *settings.intervalMs,
            .jitterMs = *settings.jitterMs,
            .holdMs = *settings.holdMs,
            .type = *settings.type
        };
    };

    /**
     * @brief Coalesces the saves: a single one shortly after the last change.
     */
    _<ATimer> mSaveTimer;

    void loadSettings();
    void saveSettings();

    /**
     * @brief Keeps every number of the settings within its range as the value changes, whether it is typed by hand or
     * read from disk.
     */
    void keepSettingsInRange();

    void onHotkey(bool pressed);

    /**
     * @brief Sets the shortcut up; the hotkey property reports the outcome.
     */
    AFuture<> bindHotkeyAsync(AString parentWindow);

    /**
     * @brief Clicks until stopped or until the requested number of clicks is made.
     */
    AFuture<> clickLoop();

    std::chrono::milliseconds holdTime() const;

    /**
     * @brief How long to wait after the beginning of the current group of clicks.
     */
    std::chrono::milliseconds timeLeftAfter(std::chrono::steady_clock::time_point groupStartedAt);
};
