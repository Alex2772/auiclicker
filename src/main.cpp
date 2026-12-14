#include <AUI/Platform/Entry.h>

#if AUI_DEBUG && __has_include(<AUI/Remote/ARemoteDebug.h>)
#include <AUI/Remote/ARemoteDebug.h>
#define APP_REMOTE_DEBUG 1
#endif

#include <AUI/Platform/AApplication.h>

#include "AAutoclicker.h"
#include "DebugHooks.h"
#include "MainWindow.h"

AUI_ENTRY {
#if APP_REMOTE_DEBUG
    // development builds only: lets aui-remote inspect and drive the application
    const auto remote = ARemoteDebug::Options::fromEnvironment();
    ARemoteDebug::start(remote);
#endif
    if (!AApplication::inst().requestSingleInstanceLock()) {
        return 0;
    }

    auto clicker = _new<AAutoclicker>(createGlobalShortcut(), AApplication::inst().dataDir() / "settings.json");
#if APP_REMOTE_DEBUG
    if (!remote.key.empty()) {
        // launched by a client of the remote debugging: whoever drives the application instead of the user of the
        // desktop, the clicks must not reach the system. The real device is never opened then.
        debug::install(clicker);
    } else
#endif
    {
        clicker->requestInjector(InjectorAccess::DIRECT_ONLY);
    }

    auto window = _new<MainWindow>(clicker);
    // launching the application again brings the window back instead of starting a second clicker
    AObject::connect(AApplication::inst().activated, window, [&window = *window](const AActivation& activation) {
        window.activate(activation.activationToken);
    });
    window->show();

    clicker->prepareHotkey(window->portalWindow());
    return 0;
}
