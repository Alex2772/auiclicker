#pragma once

#include "AAutoclicker.h"

#if AUI_DEBUG && __has_include(<AUI/Remote/ARemoteDebug.h>)
#define AUICLICKER_REMOTE_DEBUG 1
#else
#define AUICLICKER_REMOTE_DEBUG 0
#endif

namespace debug {
/**
 * @brief Functions for aui-remote (`fn.call`) that reach the states the UI can't reach on its own.
 * @details
 * Development builds only. The clicker is switched to a device that only records the clicks, so that nothing is
 * sent to the system while the application is driven by an agent.
 */
void install(_<AAutoclicker> clicker);
}   // namespace debug
