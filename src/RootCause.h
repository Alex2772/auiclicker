#pragma once

#include <AUI/Common/AException.h>
#include <AUI/Traits/concepts.h>

#include <exception>
#include <utility>

/**
 * @brief Lets the visitor see the failure itself: e, or the failure e carries as its cause, and so on.
 * @details
 * An exception that has travelled through an AFuture is wrapped into an AInvocationTargetException; the visitor is
 * called with the deepest failure there is, so that its class can be told. It is called while that failure is being
 * handled: the visitor takes from it what it needs, not the failure itself.
 * @return what the visitor has.
 */
template <aui::invocable<const AException&> Visitor>
decltype(auto) visitRootCause(const AException& e, Visitor&& visitor) {
    if (!e.causedBy()) {
        return visitor(e);
    }
    try {
        std::rethrow_exception(e.causedBy());
    } catch (const AException& cause) {
        return visitRootCause(cause, std::forward<Visitor>(visitor));
    } catch (...) {
        // the cause is of no class of AUI: the exception that carries it tells it in its message
        return visitor(e);
    }
}

/**
 * @brief Message of the failure itself, without the futures it has travelled through.
 */
inline AString rootCauseMessage(const AException& e) {
    return visitRootCause(e, [](const AException& failure) { return failure.getMessage(); });
}
