#include "InputInjector.h"

#if !AUI_PLATFORM_LINUX
AFuture<InjectorOpenResult> openInputInjector(InjectorAccess) {
    const injector::Unavailable unavailable { .reason = "Clicking is not implemented on this platform yet" };
    return AFuture<InjectorOpenResult>::fromValue(unavailable);
}
#endif
