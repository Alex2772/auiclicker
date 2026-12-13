#pragma once

#include <AUI/Common/AObject.h>
#include <AUI/Thread/AFuture.h>
#include <variant>

#include "ClickSettings.h"

/**
 * @brief Injects mouse button presses into the input of the system.
 * @details
 * `release` balances `press`; a press and the release of the same button may be nested, the button is released when
 * the last press is balanced.
 */
class AInputInjector {
public:
    virtual ~AInputInjector() = default;

    virtual void press(MouseButton button) = 0;
    virtual void release(MouseButton button) = 0;
};

namespace injector {
/**
 * @brief There is no injector; `reason` is shown to the user.
 * @details
 * `canElevate` is true if administrator rights could make the injector available, see InjectorAccess.
 */
struct Unavailable {
    AString reason;
    bool canElevate = false;
};

/**
 * @brief The user is asked for the rights the injector needs.
 */
struct RequestingAccess {};

/**
 * @brief The injector works.
 */
struct Ready {};
}   // namespace injector

/**
 * @brief Availability of the input injector.
 */
using InjectorStatus = std::variant<injector::Unavailable, injector::RequestingAccess, injector::Ready>;

/**
 * @brief Whether opening the injector may ask for administrator rights.
 */
enum class InjectorAccess {
    /**
     * @brief Never shows a prompt; if rights are missing, the result is Unavailable with canElevate.
     */
    DIRECT_ONLY,

    /**
     * @brief Shows the prompt of the system if rights are missing.
     */
    ELEVATE_IF_NEEDED,
};

/**
 * @brief The injector, or the reason why it can't be used.
 */
using InjectorOpenResult = std::variant<_<AInputInjector>, injector::Unavailable>;

/**
 * @brief Opens the input injector of the platform.
 * @details
 * The result is supplied on the thread openInputInjector was called from.
 */
AFuture<InjectorOpenResult> openInputInjector(InjectorAccess access);

/**
 * @brief How long a freshly created device may be ignored by the compositor.
 * @details
 * It takes the compositor a moment to notice a new device, so the first clicks are delayed by this value.
 */
inline constexpr auto INJECTOR_WARM_UP = std::chrono::milliseconds(300);
