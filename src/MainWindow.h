#pragma once

#include <AUI/Platform/AWindow.h>
#include <AUI/View/AButton.h>
#include <AUI/View/AViewContainer.h>

#include "AAutoclicker.h"
#include "platform/Platform.h"

/**
 * @brief The only window of the application: the state of the clicker, its settings, and the buttons that start and
 * stop it.
 * @details
 * The window is of a fixed size: it is as large as its contents.
 */
class MainWindow : public AWindow {
public:
    explicit MainWindow(const _<AAutoclicker>& clicker);

    /**
     * @return Identifier of the window for the native dialogs of the platform.
     */
    AString portalWindow() const { return platformWindowIdentifier(nativeHandle()); }

private:
    _<AAutoclicker> mClicker;

    /**
     * @brief The state of the input device, with a button to fix it if it can be fixed.
     */
    _<AView> injectorRow();

    /**
     * @brief The state of the global shortcut, with a button to set it up or to change it.
     */
    _<AView> hotkeyRow();

    _<AView> injectorAction();
    _<AView> hotkeyAction();

    /**
     * @brief The settings, two-way bound to the clicker: the interval on a slider, the rest on a form.
     */
    _<AViewContainer> settingsForm();

    /**
     * @brief Starts the clicking; enabled when the clicks can be made and are not made yet.
     */
    _<AButton> startButton();

    /**
     * @brief Stops the clicking; enabled while the clicking goes.
     * @details
     * A button of its own, not a state of the start button. The clicker clicks where the pointer is, and the pointer
     * is over the button that has just been pressed: a click there must not stop the clicker, and on a disabled
     * button it does nothing.
     */
    _<AButton> stopButton();
};
