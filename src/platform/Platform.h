#pragma once

#include <AUI/Common/AString.h>
#include <cstdint>

/**
 * @brief Identifies a window to the native dialogs of the platform.
 * @param nativeHandle AWindow::nativeHandle of the window.
 * @return The identifier in the form the platform expects, i.e. "x11:3c00004"; empty if the dialogs can't be
 *         attached to the window.
 */
AString platformWindowIdentifier(std::uintptr_t nativeHandle);
