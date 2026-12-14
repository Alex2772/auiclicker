#pragma once

#include <AUI/IO/AIOException.h>
#include <AUI/Platform/ErrorToException.h>

/**
 * @brief Throws the error of the last system call.
 */
[[noreturn]]
inline void failWithLastError(AStringView what) {
    const auto error = aui::impl::unix_based::formatSystemError();   // reads errno, so it goes first
    throw AIOException("{}: {}"_format(what, error.description));
}
