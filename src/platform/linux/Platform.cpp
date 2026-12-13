#include "../Platform.h"

#include <AUI/Platform/linux/IPlatformAbstraction.h>
#include <AUI/Platform/linux/x11/PlatformAbstractionX11.h>

#include "../AGlobalShortcut.h"
#include "GlobalShortcutsPortal.h"

AString platformWindowIdentifier(std::uintptr_t nativeHandle) {
    if (nativeHandle == 0 || dynamic_cast<const PlatformAbstractionX11*>(&IPlatformAbstraction::current()) == nullptr) {
        // the GTK backend exposes the window to the portal by the xdg_foreign protocol only, which AUI does not wrap
        return {};
    }
    return "x11:{:x}"_format(nativeHandle);
}

_<AGlobalShortcut> createGlobalShortcut() {
    try {
        return AGlobalShortcutsPortal::make();
    } catch (const ADBus::Exception& e) {
        return makeAbsentGlobalShortcut("No D-Bus session bus for the portal: {}"_format(e.getMessage()));
    }
}
