#include "Platform.h"

#if !AUI_PLATFORM_LINUX
AString platformWindowIdentifier(std::uintptr_t) { return {}; }
#endif
